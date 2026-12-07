// Load generator: drives the chat server with many headless bot clients and reports
// correctness, throughput, latency and fairness.
//
// GROUPS (the measured traffic). Each group is one receiver and K senders (--fanin K):
//   - each sender thread sends M probes to the receiver, either as fast as it can or at a
//     fixed rate (--rate), never waiting for delivery
//   - one receiver thread reads them all and records when each one was sent and arrived
//   With K > 1 the server has several threads writing to the receiver's socket at once.
//
// CHURN (optional, --churn C). C extra pairs whose receiver keeps disconnecting and logging
// back in while its sender keeps sending, so connections (and their socket numbers) are
// constantly closed and reused under traffic. Churn traffic is checked for correctness only:
// every login must see the right frames, and nobody may receive someone else's messages.
//
// STALLED (optional, --stalled S). S receivers that log in and then never read again, while
// their sender floods them, so the server's socket buffers towards them fill up. Any send to
// them then blocks. A server must not let one such client hold up everyone else.
//
// SLOW (optional, --slow W). W receivers that read one frame every SLOW_READ_GAP_MS while
// their sender floods them. Unlike a stalled one, a slow receiver never stops reading for long,
// so it is never dropped for being stuck; the server's sends to it are just always waiting.
//
// PRESENCE (always). WATCHERS bots stay online and only read. During the run a visitor logs in
// and out VISITS times, with a fresh identity each time, and each watcher notes when it hears
// about it. For every login and logout, the report gives the time until the LAST watcher heard:
// how long an announcement takes to reach everyone. This is what slow receivers hold up.
//
// Each message's plaintext is a "probe":
//   [8-byte send time (ns)][8-byte sequence number][padding up to the message size]
//
// Usage: ./loadgen [--host H] [--port N] [--pairs N] [--fanin K] [--messages N]
//                  [--size N] [--rate N] [--churn C] [--stalled S] [--slow W]
//        ./loadgen --help

#include <sodium.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <iostream>
#include <latch>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "botclient.hpp"

using namespace std;
using Clock = chrono::steady_clock;   // steady: never jumps when the system clock is adjusted

// The first WARMUP_FRACTION of each sender's messages are delivered and checked like any
// other, but left out of the performance numbers: the start of a run is never typical.
constexpr double WARMUP_FRACTION = 0.10;

// A sender counts as "behind" when a message goes out more than this long after its slot.
constexpr uint64_t LATE_NS = 1'000'000;   // 1 ms

// Churn: each churn receiver stays online for a random time in this range, then reconnects.
// Short holds and busy churn senders keep many messages in flight to connections that are
// closing, which is what it takes to hit the (tiny) socket-reuse race in the server.
constexpr int CHURN_HOLD_MIN_MS = 2;
constexpr int CHURN_HOLD_MAX_MS = 10;
constexpr int CHURN_SEND_GAP_US = 20;     // pause between a churn sender's messages

// Stalled: each stalled receiver's sender sends this many large messages, then stops.
// 1,000 x 8,000 bytes = 8 MB, more than the socket buffers between server and receiver hold.
constexpr int STALL_MESSAGES = 1000;
constexpr size_t STALL_SIZE = 8000;

// Slow: each slow receiver reads one frame, then waits this long; its sender sends large
// messages as fast as the server takes them, so the server always has more for it than it reads.
constexpr int SLOW_READ_GAP_MS = 50;
constexpr size_t SLOW_SIZE = 8000;

// Presence: how many watchers, how many visits, and how long the visitor stays on and off.
// The visitor starts after PRESENCE_START_MS, so slow receivers' buffers are already full.
// An announcement no watcher has heard after PRESENCE_GIVE_UP_MS counts as never arrived.
constexpr int WATCHERS = 4;
constexpr int VISITS = 10;
constexpr int VISIT_HOLD_MS = 100;
constexpr int PRESENCE_START_MS = 500;
constexpr int PRESENCE_GIVE_UP_MS = 3000;

// ---------- probes ----------

constexpr size_t PROBE_HEADER = 16;   // 8 bytes time + 8 bytes sequence number

// Nanoseconds on the steady clock. Only meaningful inside this process:
// every sender and receiver lives in this program, so they all read the same clock.
uint64_t nowNs()
{
    return chrono::duration_cast<chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
}

// Builds [send time][seq][padding]. `size` is the total plaintext length (at least 16).
// `sentNs` is the time the message counts as sent from (see runSender).
string makeProbe(uint64_t seq, uint64_t sentNs, size_t size)
{
    string probe(size, 'x');               // padding first; the header overwrites the start
    memcpy(probe.data(), &sentNs, 8);
    memcpy(probe.data() + 8, &seq, 8);
    return probe;
}

// Reads the header back. False if the message is too short to be a probe.
bool readProbe(const string& probe, uint64_t& seq, uint64_t& sentNs)
{
    if (probe.size() < PROBE_HEADER)
    {
        return false;
    }
    memcpy(&sentNs, probe.data(), 8);
    memcpy(&seq, probe.data() + 8, 8);
    return true;
}

// ---------- configuration ----------

struct Config
{
    string host = "127.0.0.1";
    int port = 9000;
    int groups = 10;        // --pairs: number of receivers
    int fanin = 1;          // senders per receiver
    int messages = 10000;   // per sender
    size_t size = 64;       // plaintext bytes per message
    double rate = 0;        // messages per second per sender; 0 = as fast as possible
    int churn = 0;          // extra pairs whose receiver keeps reconnecting
    int stalled = 0;        // extra receivers that never read
    int slow = 0;           // extra receivers that read one frame every SLOW_READ_GAP_MS

    int warmupMessages() const { return static_cast<int>(messages * WARMUP_FRACTION); }
    bool paced() const { return rate > 0; }
    int senders() const { return groups * fanin; }
};

// ---------- reading what nobody asked for ----------

// Senders never wait for incoming frames, but the server still sends them things (presence
// updates, "user not found" errors). Reading them now and then keeps the socket's receive
// buffer from filling up, which would block the server, the way a real client never would.
// A MESSAGE here is a bug: senders are never sent messages, so it was meant for someone else.
// Returns the number of misdelivered messages found.
int drainIncoming(const bot::Bot& b)
{
    int misdelivered = 0;
    MsgType type{};
    string body;
    while (bot::nextFrame(b.sock, type, body, 0))   // timeout 0: only what's already there
    {
        if (type == MsgType::MESSAGE)
        {
            ++misdelivered;
        }
    }
    return misdelivered;
}

// ---------- groups ----------

// One delivered message.
struct Sample
{
    uint32_t sender;   // index of the sender within its group
    uint64_t seq;
    uint64_t sentNs;
    uint64_t arrivedNs;
};

// One sender. Its thread is the only one that writes these fields during the run.
struct Sender
{
    bot::Bot bot;
    Session session;

    int sent = 0;
    int sendErrors = 0;
    string sendError;          // first failure reason, for the report
    int late = 0;              // paced runs: messages sent more than LATE_NS after their slot
    uint64_t maxLagNs = 0;     // paced runs: the furthest behind schedule it got
    int misdelivered = 0;      // MESSAGE frames this sender received (should be 0)
};

// One receiver and its senders. During the run, each Sender is written only by its own
// thread, and everything else here only by the receiver thread, so no mutex is needed.
struct Group
{
    bot::Bot receiver;
    vector<unique_ptr<Sender>> senders;
    map<PeerId, Session> sessions;   // the receiver's session with each sender
    map<PeerId, uint32_t> indexOf;   // sender ID -> index in `senders`

    // written by the receiver thread
    vector<Sample> samples;          // one per delivered message, in arrival order
    int receiveErrors = 0;
    int lost = 0;                    // sequence numbers that were skipped
    int outOfOrder = 0;              // older than one already seen (duplicate or reordered)
    string receiveError;             // first failure reason, for the report
};

// Unpaced: send as fast as possible; each message counts as sent when it is built.
//
// Paced (--rate R): message i has a fixed slot at start + i/R. The sender sleeps until the
// slot, then sends. If it is already late, it sends straight away to catch up.
//
// In a paced run each message counts as sent at its SLOT, not when it actually went out.
// Otherwise a stall hides itself: while the sender is stuck, no message "experiences" the
// stall. Measuring from the slot charges the delay to every message that should have been
// sent during it. (Getting this wrong is known as "coordinated omission".)
void runSender(Sender& s, const PeerId& to, const Config& cfg, latch& go)
{
    go.wait();   // every thread starts at the same moment
    const uint64_t startNs = nowNs();
    const double slotNs = cfg.paced() ? 1e9 / cfg.rate : 0;

    for (int i = 0; i < cfg.messages; ++i)
    {
        if (i % 64 == 0)
        {
            s.misdelivered += drainIncoming(s.bot);
        }

        uint64_t sentNs = 0;
        if (cfg.paced())
        {
            const uint64_t slot = startNs + static_cast<uint64_t>(i * slotNs);
            uint64_t now = nowNs();
            if (now < slot)
            {
                this_thread::sleep_for(chrono::nanoseconds(slot - now));
                now = nowNs();
            }
            const uint64_t lag = now > slot ? now - slot : 0;
            s.maxLagNs = max(s.maxLagNs, lag);
            if (lag > LATE_NS)
            {
                ++s.late;
            }
            sentNs = slot;
        }
        else
        {
            sentNs = nowNs();   // stamped as late as possible, right before sending
        }

        if (!bot::sendMessage(s.bot, to, s.session, makeProbe(i, sentNs, cfg.size)))
        {
            ++s.sendErrors;
            s.sendError = bot::lastError();
            return;   // the connection is probably gone; no point continuing
        }
        ++s.sent;
    }
    s.misdelivered += drainIncoming(s.bot);
}

// True if the failure means nothing more will arrive on this socket.
bool isFatal(const string& error)
{
    return error.starts_with("timed out") || error.starts_with("connection closed");
}

void runReceiver(Group& g, const Config& cfg, latch& go)
{
    const int expected = cfg.fanin * cfg.messages;
    g.samples.reserve(expected);
    vector<uint64_t> expectedSeq(g.senders.size(), 0);   // per sender: the next seq due
    go.wait();

    // Stops after all expected probes, or when nothing has arrived for 2 s.
    while (static_cast<int>(g.samples.size()) + g.receiveErrors < expected)
    {
        PeerId from{};
        optional<string> got = bot::receiveMessageFromAny(g.receiver, g.sessions, from);
        const uint64_t arrivedNs = nowNs();   // read the clock first, before any other work

        uint64_t seq = 0;
        uint64_t sentNs = 0;
        if (!got || !readProbe(*got, seq, sentNs))
        {
            const string why = got ? "not a probe" : bot::lastError();
            if (g.receiveError.empty())
            {
                g.receiveError = why;
            }
            if (isFatal(why))
            {
                break;   // timeouts and closed connections are reported as "missing"
            }
            ++g.receiveErrors;
            continue;
        }
        const uint32_t sender = g.indexOf.at(from);   // receiveMessageFromAny checked it's known
        g.samples.push_back({sender, seq, sentNs, arrivedNs});

        // Order is per sender: messages from different senders may interleave freely,
        // but each sender's own messages must arrive in the order it sent them.
        uint64_t& next = expectedSeq[sender];
        if (seq > next)
        {
            g.lost += static_cast<int>(seq - next);   // the ones in between never came
            next = seq + 1;
        }
        else if (seq < next)
        {
            ++g.outOfOrder;   // already past this one
        }
        else
        {
            ++next;
        }
    }
}

// ---------- churn ----------

// A sender that keeps sending to a receiver that keeps reconnecting.
// alice: written only by the churn sender thread. bob: only by the churn receiver thread.
struct Churner
{
    bot::Bot alice;
    bot::Bot bob;
    Session aliceSession;
    Session bobSession;

    // churn sender thread
    int sent = 0;
    int misdelivered = 0;            // MESSAGE frames alice received (should be 0)
    int sendFailures = 0;            // 1 if alice's send failed (the server stopped reading her)
    string sendError;

    // churn receiver thread
    int received = 0;
    int reconnects = 0;
    int rejected = 0;                // "already logged in": the server hadn't noticed bob left yet
    int loginFailures = 0;           // any other login failure (e.g. a stray frame first)
    int receiveFailures = 0;         // wrong sender, decrypt failure, garbled frame...
    vector<string> reasons;          // first few failure reasons

    void note(const string& why)
    {
        if (reasons.size() < 3)
        {
            reasons.push_back(why);
        }
    }
    int failures() const { return misdelivered + sendFailures + loginFailures + receiveFailures; }
};

void runChurnSender(Churner& c, const atomic<bool>& stop, latch& go)
{
    go.wait();
    uint64_t seq = 0;
    while (!stop)
    {
        // While bob is offline the server answers with "user not found" errors; read them.
        c.misdelivered += drainIncoming(c.alice);
        if (!bot::sendMessage(c.alice, c.bob.pid, c.aliceSession, makeProbe(seq++, nowNs(), 64)))
        {
            c.sendError = bot::lastError();
            ++c.sendFailures;   // blocked for 5 s: the server stopped reading from alice
            return;
        }
        ++c.sent;
        this_thread::sleep_for(chrono::microseconds(CHURN_SEND_GAP_US));
    }
}

void runChurnReceiver(Churner& c, const Config& cfg, const atomic<bool>& stop, latch& go,
                      unsigned seed)
{
    mt19937 rng(seed);
    uniform_int_distribution<int> holdMs(CHURN_HOLD_MIN_MS, CHURN_HOLD_MAX_MS);
    go.wait();

    while (!stop)
    {
        // 1. Stay online for a while, reading whatever arrives.
        const auto until = Clock::now() + chrono::milliseconds(holdMs(rng));
        while (!stop && Clock::now() < until)
        {
            const int leftMs = static_cast<int>(
                chrono::duration_cast<chrono::milliseconds>(until - Clock::now()).count());
            optional<string> got =
                bot::receiveMessage(c.bob, c.alice.pid, c.bobSession, max(leftMs, 1));
            if (got)
            {
                ++c.received;
                continue;
            }
            const string why = bot::lastError();
            if (why.starts_with("timed out"))
            {
                break;   // nothing arrived in the rest of the window
            }
            ++c.receiveFailures;   // e.g. someone else's message, or a garbled frame
            c.note("receive: " + why);
            if (why.starts_with("connection closed"))
            {
                break;
            }
        }

        // 2. Leave, and log straight back in with the same identity.
        //    The server frees bob's socket; a new connection may get the same socket number.
        c.bob.disconnect();
        while (!stop)
        {
            if (bot::login(c.bob, cfg.host, cfg.port))
            {
                c.bob.ignorePresence = true;
                ++c.reconnects;
                break;
            }
            const string why = bot::lastError();
            c.bob.disconnect();
            if (why.starts_with("server rejected login"))
            {
                ++c.rejected;   // expected now and then: the server hadn't noticed we left
            }
            else
            {
                ++c.loginFailures;   // e.g. a stray frame arrived before the CHALLENGE
                c.note("login: " + why);
            }
            this_thread::sleep_for(chrono::milliseconds(5));
        }
    }
}

// ---------- stalled receivers ----------

// A receiver that never reads after login, and a sender that floods it.
// Their own results don't count: what matters is whether everyone ELSE keeps working.
struct Staller
{
    bot::Bot alice;
    bot::Bot bob;              // never read from during the run
    Session aliceSession;
    Session bobSession;
};

void runStaller(Staller& st, latch& go)
{
    go.wait();
    for (int i = 0; i < STALL_MESSAGES; ++i)
    {
        drainIncoming(st.alice);
        if (!bot::sendMessage(st.alice, st.bob.pid, st.aliceSession,
                              makeProbe(i, nowNs(), STALL_SIZE)))
        {
            return;   // expected: the server stops reading alice while bob is stuck
        }
    }
}

// ---------- slow receivers ----------

// A sender that floods a receiver that reads, but slowly.
// alice: written only by the slow sender thread. bob: only by the slow reader thread.
struct SlowPair
{
    bot::Bot alice;
    bot::Bot bob;
    Session aliceSession;
    Session bobSession;

    atomic<bool> senderDone{false};  // the reader keeps reading until alice has stopped
    bool dropped = false;            // the server closed bob's connection
};

void runSlowSender(SlowPair& p, const atomic<bool>& stop, latch& go)
{
    go.wait();
    uint64_t seq = 0;
    while (!stop)
    {
        drainIncoming(p.alice);
        if (!bot::sendMessage(p.alice, p.bob.pid, p.aliceSession, makeProbe(seq++, nowNs(), SLOW_SIZE)))
        {
            break;   // the server stopped reading alice for too long; nothing to measure here
        }
    }
    p.senderDone = true;
}

// Reads one frame, then waits. Keeps going until the sender has stopped, so a send it is
// blocked in can always finish, and the run never waits for alice's send timeout.
void runSlowReader(SlowPair& p, latch& go)
{
    go.wait();
    while (!p.senderDone)
    {
        MsgType type{};
        string body;
        if (!bot::nextFrame(p.bob.sock, type, body, SLOW_READ_GAP_MS) &&
            bot::lastError().starts_with("connection closed"))
        {
            p.dropped = true;
            while (!p.senderDone)
            {
                this_thread::sleep_for(chrono::milliseconds(SLOW_READ_GAP_MS));
            }
            return;
        }
        this_thread::sleep_for(chrono::milliseconds(SLOW_READ_GAP_MS));
    }
}

// ---------- presence ----------

// A bot that only reads, and notes when it hears each visitor come online and go offline.
// Written only by its own thread during the run.
struct Watcher
{
    bot::Bot bot;
    map<PeerId, uint64_t> online;    // visitor -> when its USER_ONLINE arrived
    map<PeerId, uint64_t> offline;   // visitor -> when its USER_OFFLINE arrived
    int misdelivered = 0;            // MESSAGE frames received (should be 0)
    string error;                    // set if its connection closed
};

// One login and logout of the visitor.
struct Visit
{
    uint64_t onlineNs = 0;           // when the login started
    uint64_t offlineNs = 0;          // when the visitor disconnected
    bool loggedIn = false;
    string error;                    // why the login failed
};

struct Presence
{
    vector<unique_ptr<Watcher>> watchers;
    vector<unique_ptr<bot::Bot>> visitors;   // a fresh identity per visit, so no announcement is ambiguous
    set<PeerId> visitorIds;                  // the same IDs; only read during the run
    vector<Visit> visits;                    // written only by the visitor thread
    atomic<int> heard{0};                    // announcements heard, over all watchers
};

void runWatcher(Watcher& w, Presence& p, const atomic<bool>& stop, latch& go)
{
    go.wait();
    while (!stop)
    {
        MsgType type{};
        string body;
        if (!bot::nextFrame(w.bot.sock, type, body, 50))
        {
            if (bot::lastError().starts_with("connection closed"))
            {
                w.error = bot::lastError();
                return;
            }
            continue;   // nothing for 50 ms: check `stop` again
        }
        const uint64_t arrivedNs = nowNs();

        if (type == MsgType::MESSAGE)
        {
            ++w.misdelivered;   // watchers are never sent messages
            continue;
        }
        if ((type != MsgType::USER_ONLINE && type != MsgType::USER_OFFLINE) || body.size() != PeerId{}.size())
        {
            continue;
        }
        PeerId id{};
        memcpy(id.data(), body.data(), id.size());
        if (!p.visitorIds.contains(id))
        {
            continue;   // another bot (churn, or a previous run) coming or going
        }
        map<PeerId, uint64_t>& seen = (type == MsgType::USER_ONLINE) ? w.online : w.offline;
        if (seen.emplace(id, arrivedNs).second)   // only the first time
        {
            ++p.heard;
        }
    }
}

void runVisitor(Presence& p, const Config& cfg, latch& go)
{
    go.wait();
    this_thread::sleep_for(chrono::milliseconds(PRESENCE_START_MS));
    for (size_t i = 0; i < p.visitors.size(); ++i)
    {
        bot::Bot& v = *p.visitors[i];
        Visit& visit = p.visits[i];

        visit.onlineNs = nowNs();
        if (!bot::login(v, cfg.host, cfg.port))
        {
            visit.error = bot::lastError();
            v.disconnect();
            this_thread::sleep_for(chrono::milliseconds(VISIT_HOLD_MS));
            continue;
        }
        visit.loggedIn = true;
        this_thread::sleep_for(chrono::milliseconds(VISIT_HOLD_MS));

        visit.offlineNs = nowNs();
        v.disconnect();
        this_thread::sleep_for(chrono::milliseconds(VISIT_HOLD_MS));
    }
}

// After the last visit: waits until every watcher has heard every announcement,
// or until PRESENCE_GIVE_UP_MS after the last one was made.
void waitForPresence(const Presence& p)
{
    int expected = 0;
    uint64_t lastNs = 0;
    for (const Visit& v : p.visits)
    {
        if (v.loggedIn)
        {
            expected += 2 * static_cast<int>(p.watchers.size());   // its login and its logout
            lastNs = max(lastNs, v.offlineNs);
        }
    }
    const uint64_t giveUpNs = lastNs + static_cast<uint64_t>(PRESENCE_GIVE_UP_MS) * 1'000'000;
    while (p.heard < expected && nowNs() < giveUpNs)
    {
        this_thread::sleep_for(chrono::milliseconds(10));
    }
}

// ---------- setup ----------

// Logs every bot in, waits for the presence announcements, and handshakes everyone.
// Returns false (after printing why) if anything fails.
bool setUp(vector<unique_ptr<Group>>& groups, vector<unique_ptr<Churner>>& churners,
           vector<unique_ptr<Staller>>& stallers, vector<unique_ptr<SlowPair>>& slows,
           Presence& presence, const Config& cfg)
{
    // 1. Log everyone in, one after another.
    vector<bot::Bot*> loginOrder;
    for (auto& g : groups)
    {
        for (auto& s : g->senders)
        {
            loginOrder.push_back(&s->bot);
        }
        loginOrder.push_back(&g->receiver);
    }
    for (auto& c : churners)
    {
        loginOrder.push_back(&c->alice);
        loginOrder.push_back(&c->bob);
    }
    for (auto& st : stallers)
    {
        loginOrder.push_back(&st->alice);
        loginOrder.push_back(&st->bob);
    }
    for (auto& p : slows)
    {
        loginOrder.push_back(&p->alice);
        loginOrder.push_back(&p->bob);
    }
    for (auto& w : presence.watchers)
    {
        loginOrder.push_back(&w->bot);   // online before the run; the visitor logs in during it
    }
    for (size_t k = 0; k < loginOrder.size(); ++k)
    {
        if (!bot::login(*loginOrder[k], cfg.host, cfg.port))
        {
            cerr << "login " << k + 1 << " of " << loginOrder.size()
                 << " failed: " << bot::lastError() << "\n";
            return false;
        }
    }

    // 2. Every login told everyone already online "X is online". So the bot that logged in
    //    k-th (counting from 0) should get a USER_ONLINE for each bot after it. Wait for
    //    exactly those, which also checks the server announced every login.
    //    Other presence frames (e.g. bots from a previous run still going offline) are skipped.
    const size_t total = loginOrder.size();
    for (size_t k = 0; k < total; ++k)
    {
        set<PeerId> waitingFor;
        for (size_t later = k + 1; later < total; ++later)
        {
            waitingFor.insert(loginOrder[later]->pid);
        }

        while (!waitingFor.empty())
        {
            MsgType type{};
            string body;
            if (!bot::nextFrame(loginOrder[k]->sock, type, body))
            {
                cerr << "missing USER_ONLINE: " << bot::lastError() << "\n";
                return false;
            }
            if (type == MsgType::USER_ONLINE && body.size() == PeerId{}.size())
            {
                PeerId id{};
                memcpy(id.data(), body.data(), id.size());
                waitingFor.erase(id);   // no-op if it's someone else's bot
            }
            else if (type != MsgType::USER_OFFLINE)
            {
                cerr << "unexpected frame type " << static_cast<int>(type) << " during login\n";
                return false;
            }
        }
        loginOrder[k]->ignorePresence = true;   // from now on, presence frames are noise
    }

    // 3. Handshakes: every sender with its receiver, and every churn pair.
    for (auto& g : groups)
    {
        for (auto& s : g->senders)
        {
            Session& receiverSide = g->sessions[s->bot.pid];   // creates the entry
            if (!bot::handshake(s->bot, s->session, g->receiver, receiverSide))
            {
                cerr << "handshake failed: " << bot::lastError() << "\n";
                return false;
            }
        }
    }
    for (auto& c : churners)
    {
        if (!bot::handshake(c->alice, c->aliceSession, c->bob, c->bobSession))
        {
            cerr << "churn handshake failed: " << bot::lastError() << "\n";
            return false;
        }
    }
    for (auto& st : stallers)
    {
        if (!bot::handshake(st->alice, st->aliceSession, st->bob, st->bobSession))
        {
            cerr << "stalled handshake failed: " << bot::lastError() << "\n";
            return false;
        }
    }
    for (auto& p : slows)
    {
        if (!bot::handshake(p->alice, p->aliceSession, p->bob, p->bobSession))
        {
            cerr << "slow handshake failed: " << bot::lastError() << "\n";
            return false;
        }
    }
    return true;
}

// ---------- the run ----------

// Starts every thread, releases them together, and waits for the measured traffic and the
// visits to finish, then for the watchers to hear the last announcements. Churn and slow
// receivers keep going until then, so presence is measured with them running, and are
// stopped afterwards.
// Returns the steady-clock time (ns) at which the threads were released.
uint64_t runLoad(vector<unique_ptr<Group>>& groups, vector<unique_ptr<Churner>>& churners,
                 vector<unique_ptr<Staller>>& stallers, vector<unique_ptr<SlowPair>>& slows,
                 Presence& presence, const Config& cfg)
{
    // The latch holds every thread at the start line until the main thread counts it down,
    // so nobody gets a head start while the others are still being created.
    latch go(1);
    atomic<bool> stop{false};   // tells the churn threads when the measured traffic is done

    vector<thread> measured;
    for (auto& g : groups)
    {
        for (auto& s : g->senders)
        {
            measured.emplace_back(runSender, ref(*s), cref(g->receiver.pid), cref(cfg), ref(go));
        }
        measured.emplace_back(runReceiver, ref(*g), cref(cfg), ref(go));
    }
    vector<thread> churn;
    unsigned seed = 1;
    for (auto& c : churners)
    {
        churn.emplace_back(runChurnSender, ref(*c), cref(stop), ref(go));
        churn.emplace_back(runChurnReceiver, ref(*c), cref(cfg), cref(stop), ref(go), seed++);
    }
    for (auto& st : stallers)
    {
        churn.emplace_back(runStaller, ref(*st), ref(go));   // joined with the churn threads
    }
    for (auto& p : slows)
    {
        churn.emplace_back(runSlowSender, ref(*p), cref(stop), ref(go));
        churn.emplace_back(runSlowReader, ref(*p), ref(go));
    }
    atomic<bool> stopWatching{false};
    vector<thread> watching;
    for (auto& w : presence.watchers)
    {
        watching.emplace_back(runWatcher, ref(*w), ref(presence), cref(stopWatching), ref(go));
    }
    thread visitor(runVisitor, ref(presence), cref(cfg), ref(go));

    const uint64_t startNs = nowNs();
    go.count_down();
    for (thread& t : measured)
    {
        t.join();   // after this, no thread is writing to any Group any more
    }
    visitor.join();
    waitForPresence(presence);
    stopWatching = true;
    for (thread& t : watching)
    {
        t.join();
    }
    stop = true;
    for (thread& t : churn)
    {
        t.join();
    }
    return startNs;
}

// ---------- statistics ----------

// Nearest-rank percentile of an already sorted list: the smallest value that
// at least p% of the samples are less than or equal to.
template <typename T>
T percentile(const vector<T>& sorted, double p)
{
    if (sorted.empty())
    {
        return T{};
    }
    size_t rank = static_cast<size_t>(ceil(p / 100.0 * sorted.size()));
    return sorted[max<size_t>(rank, 1) - 1];
}

// Everything the report prints, computed once.
struct Summary
{
    // correctness of the measured traffic, over every message
    int sent = 0, delivered = 0, sendErrors = 0, receiveErrors = 0;
    int missing = 0, lost = 0, outOfOrder = 0, misdelivered = 0;
    vector<string> reasons;          // a few example failure reasons
    double totalSeconds = 0;         // release of the threads -> last message delivered

    // paced runs: did the senders keep to the schedule?
    int late = 0;                    // messages sent more than LATE_NS after their slot
    uint64_t maxLagNs = 0;

    // performance, over messages after warm-up only
    size_t measured = 0;
    double windowSeconds = 0;        // first to last measured arrival
    double throughput = 0;           // measured / windowSeconds
    vector<uint64_t> latencies;      // sorted, ns

    // fairness: one value per sender
    vector<double> senderThroughput; // msg/s, over the whole run
    vector<double> senderFinish;     // seconds from release to its last delivery
    vector<double> senderP50;        // its own median latency, us

    // churn (correctness only)
    int churnSent = 0, churnReceived = 0, reconnects = 0, rejected = 0;
    int churnLoginFailures = 0, churnReceiveFailures = 0, churnMisdelivered = 0;
    int churnSendFailures = 0;
    vector<string> churnReasons;

    // presence: time until the last watcher heard each login or logout, ms (sorted)
    vector<double> presenceMs;
    int announcements = 0;           // logins + logouts that should have been announced
    int neverHeard = 0;              // announcements some watcher hadn't heard after the give-up time
    int visitFailures = 0;           // visitor logins that failed
    vector<string> presenceReasons;

    // slow receivers
    int slowDropped = 0;             // slow receivers the server disconnected

    int churnFailures() const
    {
        return churnLoginFailures + churnReceiveFailures + churnMisdelivered + churnSendFailures;
    }
    bool clean() const
    {
        return sendErrors == 0 && receiveErrors == 0 && missing == 0 && lost == 0 &&
               outOfOrder == 0 && misdelivered == 0 && churnFailures() == 0;
    }
};

Summary summarize(const vector<unique_ptr<Group>>& groups,
                  const vector<unique_ptr<Churner>>& churners,
                  const vector<unique_ptr<SlowPair>>& slows, const Presence& presence,
                  const Config& cfg, uint64_t startNs)
{
    Summary s;
    const uint64_t warmup = static_cast<uint64_t>(cfg.warmupMessages());
    uint64_t firstMeasured = UINT64_MAX;
    uint64_t lastMeasured = 0;
    uint64_t lastArrival = startNs;

    auto addReason = [&s](const string& why)
    {
        if (!why.empty() && s.reasons.size() < 5)
        {
            s.reasons.push_back(why);
        }
    };

    // Receivers' reasons first: a receiver failing is usually the cause, and the senders'
    // errors that follow (they get stuck once it stops reading) are the consequence.
    for (const auto& g : groups)
    {
        addReason(g->receiveError);
    }

    for (const auto& g : groups)
    {
        for (const auto& snd : g->senders)
        {
            s.sent += snd->sent;
            s.sendErrors += snd->sendErrors;
            s.late += snd->late;
            s.maxLagNs = max(s.maxLagNs, snd->maxLagNs);
            s.misdelivered += snd->misdelivered;
            addReason(snd->sendError);
        }
        s.delivered += static_cast<int>(g->samples.size());
        s.receiveErrors += g->receiveErrors;
        s.lost += g->lost;
        s.outOfOrder += g->outOfOrder;

        // Split this group's samples by sender, for the overall and per-sender numbers.
        const size_t n = g->senders.size();
        vector<vector<uint64_t>> own(n);   // each sender's measured latencies
        vector<uint64_t> lastOf(n, 0);     // each sender's last arrival
        vector<int> countOf(n, 0);
        for (const Sample& m : g->samples)
        {
            lastArrival = max(lastArrival, m.arrivedNs);
            lastOf[m.sender] = max(lastOf[m.sender], m.arrivedNs);
            ++countOf[m.sender];
            if (m.seq < warmup)
            {
                continue;   // warm-up: checked above, not measured
            }
            const uint64_t latency = m.arrivedNs - m.sentNs;
            s.latencies.push_back(latency);
            own[m.sender].push_back(latency);
            firstMeasured = min(firstMeasured, m.arrivedNs);
            lastMeasured = max(lastMeasured, m.arrivedNs);
        }
        for (size_t i = 0; i < n; ++i)
        {
            if (countOf[i] > 0)
            {
                const double finish = (lastOf[i] - startNs) / 1e9;
                s.senderFinish.push_back(finish);
                s.senderThroughput.push_back(countOf[i] / finish);
            }
            if (!own[i].empty())
            {
                sort(own[i].begin(), own[i].end());
                s.senderP50.push_back(percentile(own[i], 50) / 1000.0);
            }
        }
    }

    for (const auto& c : churners)
    {
        s.churnSent += c->sent;
        s.churnReceived += c->received;
        s.reconnects += c->reconnects;
        s.rejected += c->rejected;
        s.churnLoginFailures += c->loginFailures;
        s.churnReceiveFailures += c->receiveFailures;
        s.churnMisdelivered += c->misdelivered;
        s.churnSendFailures += c->sendFailures;
        for (const string& why : c->reasons)
        {
            if (s.churnReasons.size() < 5)
            {
                s.churnReasons.push_back(why);
            }
        }
        if (!c->sendError.empty() && s.churnReasons.size() < 5)
        {
            s.churnReasons.push_back("send: " + c->sendError);
        }
    }

    // Presence: for each login and logout, how long until the LAST watcher heard about it.
    for (size_t i = 0; i < presence.visits.size(); ++i)
    {
        const Visit& v = presence.visits[i];
        if (!v.loggedIn)
        {
            ++s.visitFailures;
            if (s.presenceReasons.size() < 3)
            {
                s.presenceReasons.push_back("visitor login: " + v.error);
            }
            continue;
        }
        const PeerId& id = presence.visitors[i]->pid;
        for (bool online : {true, false})
        {
            const uint64_t madeNs = online ? v.onlineNs : v.offlineNs;
            uint64_t slowestNs = 0;
            bool heardByAll = true;
            for (const auto& w : presence.watchers)
            {
                const map<PeerId, uint64_t>& seen = online ? w->online : w->offline;
                auto it = seen.find(id);
                if (it == seen.end())
                {
                    heardByAll = false;
                    break;
                }
                slowestNs = max(slowestNs, it->second - madeNs);
            }
            ++s.announcements;
            if (heardByAll)
            {
                s.presenceMs.push_back(slowestNs / 1e6);
            }
            else
            {
                ++s.neverHeard;
            }
        }
    }
    for (const auto& w : presence.watchers)
    {
        s.misdelivered += w->misdelivered;
        if (!w->error.empty() && s.presenceReasons.size() < 3)
        {
            s.presenceReasons.push_back("watcher: " + w->error);
        }
    }
    sort(s.presenceMs.begin(), s.presenceMs.end());

    for (const auto& p : slows)
    {
        s.slowDropped += p->dropped ? 1 : 0;
    }

    s.missing = s.sent - s.delivered - s.receiveErrors;   // sent, but never arrived at all
    s.totalSeconds = (lastArrival - startNs) / 1e9;
    s.measured = s.latencies.size();
    if (s.measured > 1)
    {
        s.windowSeconds = (lastMeasured - firstMeasured) / 1e9;
        s.throughput = s.windowSeconds > 0 ? s.measured / s.windowSeconds : 0;
    }

    sort(s.latencies.begin(), s.latencies.end());
    sort(s.senderThroughput.begin(), s.senderThroughput.end());
    sort(s.senderFinish.begin(), s.senderFinish.end());
    sort(s.senderP50.begin(), s.senderP50.end());
    return s;
}

// ---------- report ----------

string localTime()
{
    time_t now = time(nullptr);
    char text[32];
    strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", localtime(&now));
    return text;
}

string hostName()
{
    char name[256] = {};
    gethostname(name, sizeof(name) - 1);
    return name;
}

double us(uint64_t ns)
{
    return ns / 1000.0;
}

void printReport(const Summary& s, const Config& cfg)
{
    // What was measured, where and when: a result without this is hard to compare later.
    printf("run         %s  on %s (%u CPUs)  -> %s:%d\n", localTime().c_str(),
           hostName().c_str(), thread::hardware_concurrency(), cfg.host.c_str(), cfg.port);
    printf("load        %d receivers x %d senders (%d bots), %d messages per sender, %zu bytes,"
           " first %d = warm-up\n",
           cfg.groups, cfg.fanin, cfg.groups * (cfg.fanin + 1), cfg.messages, cfg.size,
           cfg.warmupMessages());
    if (cfg.paced())
    {
        printf("rate        %.0f msg/s per sender = %.0f msg/s offered in total\n",
               cfg.rate, cfg.rate * cfg.senders());
    }
    else
    {
        printf("rate        unlimited (senders never wait: latency = time spent queued)\n");
    }
    if (cfg.churn > 0)
    {
        printf("churn       %d pairs, receiver reconnects every %d-%d ms\n",
               cfg.churn, CHURN_HOLD_MIN_MS, CHURN_HOLD_MAX_MS);
    }
    if (cfg.stalled > 0)
    {
        printf("stalled     %d receivers that never read, each flooded with %d x %zu bytes\n",
               cfg.stalled, STALL_MESSAGES, STALL_SIZE);
    }
    if (cfg.slow > 0)
    {
        printf("slow        %d receivers reading 1 frame every %d ms, each flooded with %zu-byte"
               " messages   %d dropped by the server\n",
               cfg.slow, SLOW_READ_GAP_MS, SLOW_SIZE, s.slowDropped);
    }

    // Correctness first: performance numbers mean nothing if messages went astray.
    printf("delivery    %d / %d delivered   errors: %d send, %d receive   "
           "missing %d, lost %d, out of order %d, misdelivered %d\n",
           s.delivered, s.sent, s.sendErrors, s.receiveErrors, s.missing, s.lost,
           s.outOfOrder, s.misdelivered);
    for (const string& why : s.reasons)
    {
        printf("              e.g. %s\n", why.c_str());
    }
    if (cfg.churn > 0)
    {
        printf("churn       %d reconnects (%d refused as still logged in), %d sent, %d received"
               "   failures: %d login, %d receive, %d misdelivered, %d senders stuck\n",
               s.reconnects, s.rejected, s.churnSent, s.churnReceived, s.churnLoginFailures,
               s.churnReceiveFailures, s.churnMisdelivered, s.churnSendFailures);
        for (const string& why : s.churnReasons)
        {
            printf("              e.g. %s\n", why.c_str());
        }
    }
    printf("verdict     %s\n", s.clean() ? "OK" : "FAILED");

    // A paced run only means something if the load was actually applied.
    if (cfg.paced())
    {
        const double latePct = s.sent > 0 ? 100.0 * s.late / s.sent : 0;
        printf("schedule    %d sent >1 ms late (%.1f%%), worst lag %.1f ms   -> %s\n",
               s.late, latePct, s.maxLagNs / 1e6,
               latePct < 1.0 ? "kept up" : "FELL BEHIND (couldn't keep to the schedule)");
    }

    printf("time        %.3f s total, %.3f s measured\n", s.totalSeconds, s.windowSeconds);
    printf("throughput  %.0f msg/s (after warm-up)\n", s.throughput);
    if (!s.latencies.empty())
    {
        printf("latency us  p50 %.1f   p90 %.1f   p99 %.1f   p99.9 %.1f   max %.1f\n",
               us(percentile(s.latencies, 50)), us(percentile(s.latencies, 90)),
               us(percentile(s.latencies, 99)), us(percentile(s.latencies, 99.9)),
               us(s.latencies.back()));
    }

    // Presence isn't part of the verdict: like message latency, it's how long, not whether.
    if (s.presenceMs.empty())
    {
        printf("presence    no announcement reached every watcher (%d made)\n", s.announcements);
    }
    else
    {
        printf("presence ms %d logins and logouts, time until all %d watchers heard:"
               "   p50 %.1f   p99 %.1f   max %.1f   never heard %d\n",
               s.announcements, WATCHERS, percentile(s.presenceMs, 50),
               percentile(s.presenceMs, 99), s.presenceMs.back(), s.neverHeard);
    }
    for (const string& why : s.presenceReasons)
    {
        printf("              e.g. %s\n", why.c_str());
    }

    // Fairness: compare the slowest sender with the median one; a big gap means some
    // senders were starved (or favoured).
    if (!s.senderFinish.empty())
    {
        printf("per sender  msg/s   min %.0f  median %.0f  max %.0f\n",
               s.senderThroughput.front(), percentile(s.senderThroughput, 50),
               s.senderThroughput.back());
        printf("            done at min %.3f s  median %.3f s  max %.3f s\n",
               s.senderFinish.front(), percentile(s.senderFinish, 50), s.senderFinish.back());
    }
    if (!s.senderP50.empty())
    {
        printf("            p50 us  min %.1f  median %.1f  max %.1f\n",
               s.senderP50.front(), percentile(s.senderP50, 50), s.senderP50.back());
    }

    // One line with everything, for scripts: ./loadgen ... | grep '^summary'
    printf("summary pairs=%d fanin=%d messages=%d size=%zu rate=%.0f churn=%d stalled=%d ok=%d "
           "delivered=%d missing=%d lost=%d ooo=%d misdelivered=%d errors=%d churn_failures=%d "
           "late=%d throughput=%.0f p50_us=%.1f p99_us=%.1f max_us=%.1f "
           "slow=%d presence_p50_ms=%.1f presence_p99_ms=%.1f presence_max_ms=%.1f "
           "presence_never=%d\n",
           cfg.groups, cfg.fanin, cfg.messages, cfg.size, cfg.rate, cfg.churn, cfg.stalled,
           s.clean() ? 1 : 0, s.delivered, s.missing, s.lost, s.outOfOrder, s.misdelivered,
           s.sendErrors + s.receiveErrors, s.churnFailures(), s.late, s.throughput,
           us(percentile(s.latencies, 50)), us(percentile(s.latencies, 99)),
           s.latencies.empty() ? 0.0 : us(s.latencies.back()), cfg.slow,
           percentile(s.presenceMs, 50), percentile(s.presenceMs, 99),
           s.presenceMs.empty() ? 0.0 : s.presenceMs.back(), s.neverHeard);
}

// ---------- options ----------

void printUsage(const char* program)
{
    const Config d;   // the defaults
    printf("usage: %s [options]\n"
           "  --host H        server address                          (default %s)\n"
           "  --port N        server port                             (default %d)\n"
           "  --pairs N       receivers                               (default %d)\n"
           "  --fanin K       senders per receiver                    (default %d)\n"
           "  --messages N    messages per sender                     (default %d)\n"
           "  --size N        bytes per message, >= %zu                (default %zu)\n"
           "  --rate N        msg/s per sender, 0 = as fast as possible (default 0)\n"
           "  --churn C       extra pairs whose receiver keeps reconnecting (default 0)\n"
           "  --stalled S     extra receivers that never read           (default 0)\n"
           "  --slow W        extra receivers that read 1 frame per %d ms (default 0)\n"
           "  --help          show this\n",
           program, d.host.c_str(), d.port, d.groups, d.fanin, d.messages, PROBE_HEADER,
           d.size, SLOW_READ_GAP_MS);
}

// Fills `cfg` from --name value pairs. Returns false (after printing why) on a bad option.
bool parseOptions(int argc, char* argv[], Config& cfg)
{
    for (int i = 1; i < argc; ++i)
    {
        const string name = argv[i];
        if (name == "--help" || name == "-h")
        {
            printUsage(argv[0]);
            exit(0);
        }
        if (i + 1 >= argc)
        {
            cerr << name << " needs a value (see --help)\n";
            return false;
        }
        const string value = argv[++i];   // consume the value too

        // stoi/stod throw on text that isn't a number; turn that into a clear message.
        try
        {
            size_t used = 0;
            if (name == "--host")          { cfg.host = value; used = value.size(); }
            else if (name == "--port")     { cfg.port = stoi(value, &used); }
            else if (name == "--pairs")    { cfg.groups = stoi(value, &used); }
            else if (name == "--fanin")    { cfg.fanin = stoi(value, &used); }
            else if (name == "--messages") { cfg.messages = stoi(value, &used); }
            else if (name == "--size")     { cfg.size = stoul(value, &used); }
            else if (name == "--rate")     { cfg.rate = stod(value, &used); }
            else if (name == "--churn")    { cfg.churn = stoi(value, &used); }
            else if (name == "--stalled")  { cfg.stalled = stoi(value, &used); }
            else if (name == "--slow")     { cfg.slow = stoi(value, &used); }
            else
            {
                cerr << "unknown option " << name << " (see --help)\n";
                return false;
            }
            if (used != value.size())   // e.g. "10x": stoi reads the 10 and stops
            {
                throw invalid_argument("trailing characters");
            }
        }
        catch (const exception&)
        {
            cerr << "invalid value for " << name << ": " << value << "\n";
            return false;
        }
    }

    if (cfg.groups < 1 || cfg.fanin < 1 || cfg.messages < 1 || cfg.size < PROBE_HEADER ||
        cfg.rate < 0 || cfg.churn < 0 || cfg.stalled < 0 || cfg.slow < 0)
    {
        cerr << "need pairs >= 1, fanin >= 1, messages >= 1, size >= " << PROBE_HEADER
             << ", rate >= 0, churn >= 0, stalled >= 0, slow >= 0\n";
        return false;
    }
    return true;
}

// ---------- main ----------

int main(int argc, char* argv[])
{
    Config cfg;
    if (!parseOptions(argc, argv, cfg))
    {
        return 1;
    }
    if (sodium_init() < 0)
    {
        cerr << "sodium_init failed\n";
        return 1;
    }
    // Writing to a socket the server has closed raises SIGPIPE, which kills the process by
    // default. Ignore it, so the write just fails and gets counted like any other error.
    signal(SIGPIPE, SIG_IGN);

    // unique_ptr because Groups, Senders and Churners hold Bots, which can't be copied or
    // moved, and a vector needs to move its elements when it grows.
    vector<unique_ptr<Group>> groups;
    for (int i = 0; i < cfg.groups; ++i)
    {
        auto g = make_unique<Group>();
        for (int k = 0; k < cfg.fanin; ++k)
        {
            g->senders.push_back(make_unique<Sender>());
            g->indexOf[g->senders.back()->bot.pid] = static_cast<uint32_t>(k);
        }
        groups.push_back(move(g));
    }
    vector<unique_ptr<Churner>> churners;
    for (int i = 0; i < cfg.churn; ++i)
    {
        churners.push_back(make_unique<Churner>());
    }
    vector<unique_ptr<Staller>> stallers;
    for (int i = 0; i < cfg.stalled; ++i)
    {
        stallers.push_back(make_unique<Staller>());
    }
    vector<unique_ptr<SlowPair>> slows;
    for (int i = 0; i < cfg.slow; ++i)
    {
        slows.push_back(make_unique<SlowPair>());
    }
    Presence presence;   // holds an atomic, so it stays where it is and is passed by reference
    for (int i = 0; i < WATCHERS; ++i)
    {
        presence.watchers.push_back(make_unique<Watcher>());
    }
    for (int i = 0; i < VISITS; ++i)
    {
        presence.visitors.push_back(make_unique<bot::Bot>());
        presence.visitorIds.insert(presence.visitors.back()->pid);
    }
    presence.visits.resize(VISITS);

    if (!setUp(groups, churners, stallers, slows, presence, cfg))
    {
        return 1;
    }
    const uint64_t startNs = runLoad(groups, churners, stallers, slows, presence, cfg);
    const Summary summary = summarize(groups, churners, slows, presence, cfg, startNs);
    printReport(summary, cfg);

    return summary.clean() ? 0 : 1;
}
