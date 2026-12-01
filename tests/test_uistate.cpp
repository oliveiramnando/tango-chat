#include "doctest.h"
#include "uistate.hpp"

#include <string>
#include <vector>

using namespace std;

// ---------- helpers ----------

namespace
{
PeerId idOf(unsigned char fill)
{
    PeerId id{};
    id.fill(fill);
    return id;
}

const PeerId ALICE = idOf(0xA1);
const PeerId BOB = idOf(0xB0);

UiEvent event(UiEventKind kind, const string& text, optional<PeerId> peer = nullopt, const string& name = "")
{
    UiEvent e{};
    e.kind = kind;
    e.text = text;
    e.name = name;
    e.peerId = peer;
    return e;
}

UiEvent messageFrom(const PeerId& peer, const string& name, const string& text)
{
    return event(UiEventKind::MESSAGE, text, peer, name);
}

UiEvent openChat(optional<PeerId> peer)
{
    return event(UiEventKind::CHAT_CHANGED, "", peer);
}

// the texts in the pane on screen, in order
vector<string> shownTexts(const UiState& ui)
{
    vector<string> texts;
    for (const Line& line : ui.getPane())
    {
        texts.push_back(line.text);
    }
    return texts;
}

// the texts in `peer`'s pane, by switching to it (a copy, so `ui` is untouched)
vector<string> textsOf(UiState ui, optional<PeerId> peer)
{
    ui.apply(openChat(peer));
    return shownTexts(ui);
}
}

// ---------- starting point ----------

TEST_CASE("uistate: starts on an empty console with nothing unread")
{
    UiState ui;
    CHECK_FALSE(ui.shownPeer().has_value());
    CHECK(ui.getPane().empty());
    CHECK_FALSE(ui.isUnread(BOB));
    CHECK(ui.fingerprintOf(BOB).empty());
}

// ---------- conversation lines: MESSAGE, SENT, CONNECTED ----------

TEST_CASE("uistate: a message waits in the sender's pane, marked unread")
{
    UiState ui;   // on the console
    ui.apply(messageFrom(BOB, "bob", "hi"));

    CHECK(ui.getPane().empty());   // not shown on the console
    CHECK(ui.isUnread(BOB));
    CHECK(textsOf(ui, BOB) == vector<string>{"hi"});
}

TEST_CASE("uistate: a message from someone else doesn't appear in the open chat")
{
    UiState ui;
    ui.apply(openChat(ALICE));
    ui.apply(messageFrom(BOB, "bob", "from bob"));

    CHECK(ui.getPane().empty());
    CHECK(ui.isUnread(BOB));
    CHECK_FALSE(ui.isUnread(ALICE));
}

TEST_CASE("uistate: a message in the open chat is shown and not unread")
{
    UiState ui;
    ui.apply(openChat(BOB));
    ui.apply(messageFrom(BOB, "bob", "hello"));

    REQUIRE(ui.getPane().size() == 1);
    CHECK(ui.getPane()[0].who == "bob");
    CHECK(ui.getPane()[0].text == "hello");
    CHECK(ui.getPane()[0].kind == UiEventKind::MESSAGE);
    CHECK_FALSE(ui.isUnread(BOB));
}

TEST_CASE("uistate: opening a chat shows its lines and clears unread")
{
    UiState ui;
    ui.apply(messageFrom(BOB, "bob", "one"));
    ui.apply(messageFrom(BOB, "bob", "two"));
    REQUIRE(ui.isUnread(BOB));

    ui.apply(openChat(BOB));
    CHECK(ui.shownPeer() == BOB);
    CHECK(shownTexts(ui) == vector<string>{"one", "two"});
    CHECK_FALSE(ui.isUnread(BOB));
}

TEST_CASE("uistate: what you send goes to that person's pane, as \"you\"")
{
    UiState ui;
    ui.apply(openChat(BOB));
    ui.apply(event(UiEventKind::SENT, "hey bob", BOB));

    REQUIRE(ui.getPane().size() == 1);
    CHECK(ui.getPane()[0].who == "you");
    CHECK(ui.getPane()[0].text == "hey bob");
    CHECK(textsOf(ui, nullopt).empty());   // not in the console
}

TEST_CASE("uistate: a connection shows its fingerprint and remembers it")
{
    UiState ui;
    ui.apply(openChat(BOB));
    CHECK(ui.fingerprintOf(BOB).empty());

    UiEvent connected = event(UiEventKind::CONNECTED, "", BOB, "bob");
    connected.fingerprint = "ab12-cd34";
    ui.apply(connected);

    REQUIRE(ui.getPane().size() == 1);
    CHECK(ui.getPane()[0].text.find("ab12-cd34") != string::npos);   // never a blank line
    CHECK(ui.fingerprintOf(BOB) == "ab12-cd34");
    CHECK(ui.fingerprintOf(ALICE).empty());
}

TEST_CASE("uistate: a conversation line with no peer is shown where you are, never dropped")
{
    for (UiEventKind kind : {UiEventKind::MESSAGE, UiEventKind::SENT, UiEventKind::CONNECTED})
    {
        CAPTURE(int(kind));
        UiState ui;
        ui.apply(openChat(ALICE));
        ui.apply(event(kind, "lost?"));
        CHECK(ui.getPane().size() == 1);
    }
}

// ---------- warnings and notices: always seen ----------

TEST_CASE("uistate: a warning about someone else is shown where you are and kept in their pane")
{
    UiState ui;
    ui.apply(openChat(ALICE));
    ui.apply(event(UiEventKind::WARNING, "Failed to decrypt message.", BOB));

    CHECK(shownTexts(ui) == vector<string>{"Failed to decrypt message."});   // you see it now
    CHECK(ui.isUnread(BOB));
    CHECK(textsOf(ui, BOB) == vector<string>{"Failed to decrypt message."});
}

TEST_CASE("uistate: a warning about someone, seen from the console, is kept in their pane too")
{
    UiState ui;   // on the console
    ui.apply(event(UiEventKind::WARNING, "Offer signature invalid. Rejected.", BOB));

    CHECK(shownTexts(ui) == vector<string>{"Offer signature invalid. Rejected."});
    CHECK(ui.isUnread(BOB));
    CHECK(textsOf(ui, BOB) == vector<string>{"Offer signature invalid. Rejected."});
}

TEST_CASE("uistate: a warning about the open chat appears once")
{
    UiState ui;
    ui.apply(openChat(BOB));
    ui.apply(event(UiEventKind::WARNING, "repeated message", BOB));

    CHECK(shownTexts(ui) == vector<string>{"repeated message"});   // not twice
    CHECK_FALSE(ui.isUnread(BOB));
}

TEST_CASE("uistate: a stranger's notice is seen even though they have no pane in the sidebar")
{
    UiState ui;
    ui.apply(openChat(ALICE));
    const PeerId stranger = idOf(0x55);
    ui.apply(event(UiEventKind::NOTICE, "Unknown [1234] wants to chat.", stranger));

    CHECK(shownTexts(ui) == vector<string>{"Unknown [1234] wants to chat."});
}

TEST_CASE("uistate: a warning about nobody goes where you are, and nowhere else")
{
    UiState ui;
    ui.apply(openChat(ALICE));
    ui.apply(event(UiEventKind::WARNING, "Server full."));

    CHECK(shownTexts(ui) == vector<string>{"Server full."});
    CHECK(textsOf(ui, nullopt).empty());
}

// ---------- INFO: the reply to your command ----------

TEST_CASE("uistate: command output goes where you typed it, even when it names someone")
{
    UiState ui;   // on the console
    ui.apply(event(UiEventKind::INFO, "1) bob"));
    ui.apply(event(UiEventKind::INFO, "Saved bob.", BOB));

    CHECK(shownTexts(ui) == vector<string>{"1) bob", "Saved bob."});
    CHECK_FALSE(ui.isUnread(BOB));
    CHECK(textsOf(ui, BOB).empty());
}

// ---------- switching ----------

TEST_CASE("uistate: /chat bob puts \"Now chatting\" where you were and the rest in bob's pane")
{
    // the events /chat bob produces, in the core's order
    UiState ui;
    ui.apply(event(UiEventKind::INFO, "Now chatting with bob", BOB));
    ui.apply(event(UiEventKind::CHAT_CHANGED, "", BOB, "bob"));
    ui.apply(event(UiEventKind::INFO, "Establishing secure connection...", BOB));

    CHECK(shownTexts(ui) == vector<string>{"Establishing secure connection..."});
    CHECK(textsOf(ui, nullopt) == vector<string>{"Now chatting with bob"});
}

TEST_CASE("uistate: closing a chat goes back to the console")
{
    UiState ui;
    ui.apply(event(UiEventKind::INFO, "on the console"));
    ui.apply(openChat(BOB));
    ui.apply(openChat(nullopt));

    CHECK_FALSE(ui.shownPeer().has_value());
    CHECK(shownTexts(ui) == vector<string>{"on the console"});
}

TEST_CASE("uistate: a chat with no lines yet shows an empty pane")
{
    UiState ui;
    ui.apply(event(UiEventKind::INFO, "console line"));
    ui.apply(openChat(BOB));
    CHECK(ui.getPane().empty());
}

TEST_CASE("uistate: panes keep their own lines in order")
{
    UiState ui;
    ui.apply(messageFrom(ALICE, "alice", "a1"));
    ui.apply(messageFrom(BOB, "bob", "b1"));
    ui.apply(messageFrom(ALICE, "alice", "a2"));
    ui.apply(event(UiEventKind::SENT, "to alice", ALICE));

    CHECK(textsOf(ui, ALICE) == vector<string>{"a1", "a2", "to alice"});
    CHECK(textsOf(ui, BOB) == vector<string>{"b1"});
}

// ---------- the cap ----------

TEST_CASE("uistate: each pane keeps only the newest MAX_LINES lines")
{
    UiState ui;
    ui.apply(openChat(BOB));
    const size_t total = UiState::MAX_LINES + 5;
    for (size_t i = 0; i < total; ++i)
    {
        ui.apply(messageFrom(BOB, "bob", to_string(i)));
    }

    const vector<Line>& pane = ui.getPane();
    REQUIRE(pane.size() == UiState::MAX_LINES);
    CHECK(pane.front().text == "5");                       // the 5 oldest were dropped
    CHECK(pane.back().text == to_string(total - 1));       // the newest is kept

    // the console has its own cap, unaffected
    CHECK(textsOf(ui, nullopt).empty());
}
