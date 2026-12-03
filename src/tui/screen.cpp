#include "screen.hpp"

#include <clocale>
#include <cstdlib>

namespace
{

void deleteWindows(Screen& screen)
{
    for (WINDOW** win : { &screen.sidebar, &screen.header, &screen.messages, &screen.input })
    {
        if (*win)
        {
            delwin(*win);
            *win = nullptr;
        }
    }
}

SCREEN* term = nullptr;
const char* const FALLBACK_TERMS[] = {"xterm-256color", "xterm", "vt100"};

}

bool startScreen(Screen& screen)
{
    setlocale(LC_ALL, "");

    term = newterm(nullptr, stdout, stdin);
    if (!term)
    {
        for (const char* fallback : FALLBACK_TERMS)
        {
            std::string type = fallback;    // macOS's newterm takes a char*
            term = newterm(type.data(), stdout, stdin);
            if (term)
            {
                const char* name = std::getenv("TERM");
                screen.unknownTerm = (name && *name) ? name : "not set";
                screen.fallbackTerm = fallback;
                break;
            }
        }
    }
    if (!term)
    {
        return false;
    }

    raw();
    noecho();
    set_escdelay(25);
    curs_set(1);

    if (has_colors())
    {
        start_color();
        use_default_colors();
        init_pair(PAIR_THEM, COLOR_BLUE, -1);
        init_pair(PAIR_YOU, COLOR_GREEN, -1);
        init_pair(PAIR_WARNING, COLOR_RED, -1);
        init_pair(PAIR_NOTICE, COLOR_YELLOW, -1);
        init_pair(PAIR_SECURE, COLOR_CYAN, -1);
        init_pair(PAIR_BORDER, COLOR_WHITE, -1);
    }

    layoutScreen(screen);
    return true;
}

void layoutScreen(Screen& screen)
{
    deleteWindows(screen);

    getmaxyx(stdscr, screen.rows, screen.cols);
    erase();
    refresh();

    screen.tooSmall = (screen.rows < MIN_ROWS || screen.cols < MIN_COLS);

    if (screen.tooSmall)
    {
        mvaddstr(0, 0, "Terminal is too small to Tango. Make it bigger.");
        refresh();

        screen.input = newwin(1, screen.cols, screen.rows - 1, 0);
        keypad(screen.input, TRUE);
        nodelay(screen.input, TRUE);
        return;
    }

    const int rightCols = screen.cols - SIDEBAR_WIDTH;
    const int bodyRows = screen.rows - 1;

    screen.sidebar = newwin(bodyRows, SIDEBAR_WIDTH, 0, 0);
    screen.header = newwin(1, rightCols, 0, SIDEBAR_WIDTH);
    screen.messages = newwin(bodyRows - 1, rightCols, 1, SIDEBAR_WIDTH);
    screen.input = newwin(1, screen.cols, screen.rows - 1, 0);

    keypad(screen.input, TRUE);
    nodelay(screen.input, TRUE);
}

void endScreen(Screen& screen)
{
    deleteWindows(screen);
    if (term)
    {
        endwin();
        delscreen(term);
        term = nullptr;
    }
}

attr_t attrFor(UiEventKind kind)
{
    switch (kind)
    {
        case UiEventKind::MESSAGE:
            return COLOR_PAIR(PAIR_THEM) | A_BOLD;
        case UiEventKind::SENT:
            return COLOR_PAIR(PAIR_YOU) | A_BOLD;
        case UiEventKind::CONNECTED:
            return COLOR_PAIR(PAIR_SECURE) | A_BOLD;
        case UiEventKind::WARNING:
            return COLOR_PAIR(PAIR_WARNING) | A_BOLD;
        case UiEventKind::NOTICE:
            return COLOR_PAIR(PAIR_NOTICE) | A_BOLD;
        case UiEventKind::INFO:
            return A_DIM;
        case UiEventKind::CHAT_CHANGED:
            return A_NORMAL;
    }
    return A_NORMAL;
}
