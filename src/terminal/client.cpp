#include <stdio.h>
#include <iostream>
#include <unistd.h>
#include <cerrno>
#include <cstdlib>
#include <vector>
#include <cstring>
#include <cstdint>
#include <set>
#include <map>
#include <optional>

#include <string>

#include <termios.h>

#include <poll.h>

#include "net.hpp"
#include "crypto.hpp"
#include "util.hpp"
#include "contacts.hpp"
#include "chatcore.hpp"
#include "startup.hpp"

using namespace std;

string inputBuffer;
termios origTerminal{};

string promptTarget;

void redrawPrompt()
{
    cout << "\r\033[K\033[92myou\033[0m";
    if (!promptTarget.empty())
    {
        cout << " -> \033[94m" << promptTarget << "\033[0m";
    }
    cout << " > " << inputBuffer << flush;
}

void restoreTerminal()
{
    tcsetattr(STDIN_FILENO, TCSANOW, &origTerminal);
}

void showEvent(const UiEvent& event)
{
    switch (event.kind)
    {
        case UiEventKind::MESSAGE:
            cout << "\033[94m" << event.name << "\033[0m : " << event.text << endl;
            break;
        case UiEventKind::CONNECTED:
            cout << "Verified secure connection with " << event.name << endl;
            cout << "Session fingerprint: " << event.fingerprint << endl;
            break;
        case UiEventKind::NOTICE:
            cerr << event.text << endl;
            break;
        case UiEventKind::WARNING:
            cerr << event.text << endl;
            break;
        case UiEventKind::INFO:
            cout << event.text << endl;
            break;
        case UiEventKind::SENT:
            cout << "\033[92myou\033[0m : " << event.text << endl;
            break;
        case UiEventKind::CHAT_CHANGED:
            promptTarget = event.name;
            break;
    }
}

bool applyEffects(int clientSocket, const Effects& e)
{
    for (const auto& frame : e.frames)
    {
        sendFrame(clientSocket, frame.type, frame.body);    // failed send == connections gone; receive loop will notice
    }

    cout << "\r\033[K";

    for (const auto& event : e.events)
    {
        showEvent(event);
    }

    redrawPrompt();
    return !e.fatal;
}

bool handleServer(int sock, ChatCore& core)
{
    MsgType type{};
    string body{};
    if(!receiveFrame(sock, type, body))
    {
        cout << "\r\033[K";
        cerr << "Disconnected from server." << endl;
        return false;
    }

    return applyEffects(sock, core.onFrame(type, body));
}

bool handleKeyboard(int sock, ChatCore& core)
{
    char buf[256];

    ssize_t n = read(STDIN_FILENO, buf, sizeof(buf));

    if (n <= 0)
    {
        return false;   // keyboard closed, so exit
    }

    for (ssize_t i = 0; i < n; ++i)
    {
        const char ch = buf[i];
        // enter or ctrl+c
        if (ch == '\n' || ch == '\r' || ch == 3)
        {
            if (inputBuffer == "q()" || ch == 3)
            {
                cout << "\r\033[2K";
                cout << "Exiting program..." << endl;
                return false;
            }
            string line(inputBuffer.begin(), inputBuffer.end());
            inputBuffer.clear();
            applyEffects(sock, core.onInput(line));
            continue;
        }

        // backspace
        if (ch == 127 || ch == '\b')
        {
            if (!inputBuffer.empty())
            { 
                inputBuffer.pop_back();
            }
        }
        // char
        else if (ch >= 32 && ch <= 126)
        {
            inputBuffer += ch;
        }
    }
    redrawPrompt();
    return true;
}

void runLoop(int sock, ChatCore& core)
{
    redrawPrompt();

    const int numFds = 2;
    struct pollfd fds[numFds];
    
    fds[0] = {STDIN_FILENO, POLLIN, 0};
    fds[1] = {sock, POLLIN, 0};

    while (true)
    {
        int ready = poll(fds, numFds, -1);
        if (ready < 0)
        {
            if (errno == EINTR)
            {
                continue; // interrupted by signal, retry
            }
            cerr << "Poll error: " << strerror(errno) << endl;
            break;
        }

        if (fds[0].revents & (POLLIN | POLLHUP))
        {
            if (!handleKeyboard(sock, core))
            {
                break;
            }
        }

        if (fds[1].revents & (POLLIN | POLLHUP | POLLERR))
        {
            if (!handleServer(sock, core))
            {
                break;
            }
        }
    }
}

int main(int argc, char* argv[])
{
    ClientSetup setup;
    if (!startClient(argc, argv, setup))
    {
        return 1;
    }

    cout << "Type /users to see who's online..." << endl;

    // set terminal to raw mode
    tcgetattr(STDIN_FILENO, &origTerminal);
    atexit(restoreTerminal);
    termios modTerminal = origTerminal;
    modTerminal.c_lflag &= ~(ICANON | ECHO | ISIG);
    modTerminal.c_cc[VMIN] = 1;

    tcsetattr(STDIN_FILENO, TCSANOW, &modTerminal);

    map<PeerId, Session> sessions;
    set<PeerId> userIds;
    ChatCore core(setup.id, sessions, setup.contacts, userIds, setup.chatName, setup.contactsPath);

    runLoop(setup.sock, core);    

    // restore terminal settings
    restoreTerminal();
    cout << "\nTerminal settings restored" << endl;
    
    if (!closeClient(setup))
    {
		perror("Failed to close client socket");
		return 1;
    }

    cout << "Client socket closed" << endl;
    return 0;
}
