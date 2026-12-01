#include "view.hpp"

void drawSidebar(WINDOW* win, const ChatCore& core, const UiState& ui)
{
    int h, w;
    getmaxyx(win, h, w);
    const int width = w - 1; // the last column is the border

    // border on the right
    wattrset(win, COLOR_PAIR(PAIR_BORDER));
    mvwvline(win, 0, w - 1, ACS_VLINE, h);
    wattrset(win, A_NORMAL);

    // title
    wattrset(win, A_BOLD);
    mvwaddnstr(win, 0, 1, "Contacts", width - 1);
    wattrset(win, A_NORMAL);

    const std::vector<ContactStatus> list = core.contactList(); // sorted by name
    if (list.empty())
    {
        wattrset(win, A_DIM);
        mvwaddnstr(win, 2, 1, "No contacts yet.", width - 1);
        mvwaddnstr(win, 3, 1, "/users, /add n name", width - 1);
        wattrset(win, A_NORMAL);
        return;
    }

    for (size_t i = 0; i < list.size(); ++i)
    {
        const int row = 2 + static_cast<int>(i);
        if (row >= h)
        {
            break;  // no room for more
        }

        const ContactStatus& c = list[i];

        // what goes after the name
        std::string suffix;
        if (ui.isUnread(c.id))
        {
            suffix = " new";
        }
        else if (c.state == SessionState::OFFERED)
        {
            suffix = " ...";
        }

        // "* name suffix", cut to fit and padded to the full width, so a highlight covers the whole row
        std::string text = c.online ? "* " : "  ";
        const int roomForName = width - 2 - static_cast<int>(suffix.size());
        text += c.name.substr(0, roomForName > 0 ? roomForName : 0);
        text += suffix;
        text.resize(width, ' ');

        attr_t a = A_NORMAL;
        if (!c.online)
        {
            a |= A_DIM;
        }
        if (c.state == SessionState::READY)
        {
            a |= COLOR_PAIR(PAIR_SECURE);
        }
        if (ui.isUnread(c.id))
        {
            a |= A_BOLD;
        }
        if (ui.shownPeer() == c.id)
        {
            a |= A_REVERSE;
        }

        wattrset(win, a);
        mvwaddnstr(win, row, 0, text.c_str(), width);
        wattrset(win, A_NORMAL);
    }
}

void drawHeader(WINDOW* win, [[maybe_unused]] const ChatCore& core, [[maybe_unused]] const UiState& ui)
{
    mvwaddstr(win, 0, 0, "header (part 4)");
}

void drawMessages(WINDOW* win, [[maybe_unused]] const UiState& ui)
{
    mvwaddstr(win, 0, 0, "messages (part 4)");
}

KeyResult handleKey(int ch, [[maybe_unused]] InputLine& input)
{
    if (ch == 3)
    {
        return KeyResult::QUIT;
    }
    return KeyResult::NONE;
}

void drawInput(WINDOW* win, [[maybe_unused]] const InputLine& input, [[maybe_unused]] const ChatCore& core)
{
    mvwaddstr(win, 0, 0, "input (part 5), Ctrl+C quits");
}