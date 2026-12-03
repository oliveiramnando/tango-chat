#include <cerrno>
#include <cstring>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>
#include <optional>

#include <poll.h>
#include <unistd.h>

#include "net.hpp"
#include "util.hpp"
#include "chatcore.hpp"
#include "startup.hpp"
#include "uistate.hpp"
#include "inputstate.hpp"
#include "screen.hpp"
#include "view.hpp"

using namespace std;


namespace
{

enum class Stop
{
    QUIT,
    DISCONNECTED,
    FATAL,
    POLL_ERROR,
};

struct App
{
    int sock;
    ChatCore& core;
    UiState& ui;
    Screen& screen;
    InputState input;
    int pollError = 0;   // errno from a failed poll(), kept for the exit message
    std::optional<PeerId> lastShown{};
};

bool applyEffects(App& app, const Effects& e)
{
    for (const OutgoingFrame& frame : e.frames)
    {
        sendFrame(app.sock, frame.type, frame.body);  // a failed send shows up as a closed socket in poll()
    }
    for (const UiEvent& event : e.events)
    {
        app.ui.apply(event);
    }
    return !e.fatal;
}

void redraw(App& app)
{
    Screen& s = app.screen;
    if (s.tooSmall)
    {
        return;
    }

    if (app.ui.shownPeer() != app.lastShown)
    {
        app.input.scrollToBottom();
        app.lastShown = app.ui.shownPeer();
    }

    werase(s.sidebar);
    werase(s.header);
    werase(s.messages);
    werase(s.input);

    drawSidebar(s.sidebar, app.core, app.ui, app.input);
    drawHeader(s.header, app.core, app.ui);
    const int used = drawMessages(s.messages, app.ui, app.input.getScroll());
    app.input.clampScroll(used);
    drawInput(s.input, app.input, app.core);

    wnoutrefresh(s.sidebar);
    wnoutrefresh(s.header);
    wnoutrefresh(s.messages);
    wnoutrefresh(s.input);
    doupdate();
}

bool handleServer(App& app, Stop& why)
{
    MsgType type{};
    string body;
    if (!receiveFrame(app.sock, type, body))
    {
        why = Stop::DISCONNECTED;
        return false;
    }
    if (!applyEffects(app, app.core.onFrame(type, body)))
    {
        why = Stop::FATAL;
        return false;
    }
    return true;
}

bool handleKeys(App& app, Stop& why)
{
    int ch;
    while ((ch = wgetch(app.screen.input)) != ERR)
    {
        if (ch == KEY_RESIZE)
        {
            layoutScreen(app.screen);
            continue;
        }

        std::vector<PeerId> order;
        for (const ContactStatus& c : app.core.contactList())
        {
            order.push_back(c.id);
        }

        const int pageRows = app.screen.messages ? getmaxy(app.screen.messages) : 1;
        const Action action = app.input.handle(toKey(ch), order, pageRows);
        switch (action.kind)
        {
            case ActionKind::NONE:
                break;
            case ActionKind::QUIT:
                why = Stop::QUIT;
                return false;
            case ActionKind::SUBMIT:
                if (action.line == "q()")
                {
                    why = Stop::QUIT;
                    return false;
                }
                applyEffects(app, app.core.onInput(action.line));
                break;
            case ActionKind::OPEN_CHAT:
                for (const ContactStatus& c : app.core.contactList())
                {
                    if (c.id == action.peer)
                    {
                        applyEffects(app, app.core.onInput("/chat " + c.name));
                        break;
                    }
                }
                break;
        }
    }
    return true;
}

Stop runLoop(App& app)
{
    redraw(app);

    pollfd fds[2] = {
        {STDIN_FILENO, POLLIN, 0},
        {app.sock, POLLIN, 0},
    };

    Stop why = Stop::QUIT;
    while (true)
    {
        if (poll(fds, 2, -1) < 0)
        {
            if (errno == EINTR)
            {
                if (!handleKeys(app, why))
                {
                    return why;
                }
                redraw(app);
                continue;
            }
            app.pollError = errno;
            return Stop::POLL_ERROR;
        }

        if (fds[1].revents & (POLLIN | POLLHUP | POLLERR))
        {
            if (!handleServer(app, why))
            {
                return why;
            }
        }
        if (fds[0].revents & (POLLIN | POLLHUP))
        {
            if (!handleKeys(app, why))
            {
                return why;
            }
        }
        redraw(app);
    }
}

UiEvent infoLine(const string& text)
{
    UiEvent e{};
    e.kind = UiEventKind::INFO;
    e.text = text;
    return e;
}

}

int main(int argc, char* argv[])
{
    ClientSetup setup;
    if (!startClient(argc, argv, setup))
    {
        return 1;
    }

    map<PeerId, Session> sessions;
    set<PeerId> userIds;
    ChatCore core(setup.id, sessions, setup.contacts, userIds, setup.chatName, setup.contactsPath);
    UiState ui;

    Screen screen;
    if (!startScreen(screen))
    {
        cerr << "Could not start the full-screen interface: this system doesn't know your terminal type (TERM)." << endl;
        cerr << "Try: TERM=xterm-256color ./tango" << endl;
        closeClient(setup);
        return 1;
    }

    ui.apply(infoLine("Let's Tango. j/k to pick a contact, Enter to open, i to type, Esc to stop, : for commands (:q to quit)."));
    ui.apply(infoLine("Your fingerprint: " + idFingerPrint(setup.id.pk)));

    if (!screen.fallbackTerm.empty())
    {
        UiEvent e{};
        e.kind = UiEventKind::NOTICE;
        e.text = "This system doesn't know your terminal type (" + sanitizeForTerminal(screen.unknownTerm) + "), so Tango is using " + screen.fallbackTerm + ". Some keys or colours may be off.";
        ui.apply(e);
    }

    App app{setup.sock, core, ui, screen, {}};
    const Stop why = runLoop(app);

    endScreen(screen);  // the terminal is back to normal

    switch (why)
    {
        case Stop::QUIT:
            cout << "Bye." << endl;
            break;
        case Stop::DISCONNECTED:
            cerr << "Disconnected from server." << endl;
            break;
        case Stop::FATAL:
            cerr << "The server sent something unexpected. Disconnected." << endl;
            break;
        case Stop::POLL_ERROR:
            cerr << "Poll error: " << strerror(app.pollError) << endl;
            break;
    }

    if (!closeClient(setup))
    {
        perror("Failed to close client socket");
        return 1;
    }
    return why == Stop::QUIT ? 0 : 1;
}

