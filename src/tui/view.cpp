#include "view.hpp"

#include <algorithm>
#include <cwchar>
#include <vector>
#include <cstring>

namespace
{

// how many bytes the UTF-8 character starting with this byte takes
size_t utf8Length(unsigned char lead)
{
    if (lead < 0x80)           { return 1; }   // 0xxxxxxx: plain ASCII
    if ((lead >> 5) == 0b110)  { return 2; }   // 110xxxxx
    if ((lead >> 4) == 0b1110) { return 3; }   // 1110xxxx
    if ((lead >> 3) == 0b11110){ return 4; }   // 11110xxx
    return 1;                                  // not a lead byte: never happens after sanitizing
}

// how many columns the character at text[i] (len bytes) takes on screen: 1 for most, 2 for wide ones like emoji and CJK, 0 for combining accents
int charWidth(const std::string& text, size_t i, size_t len)
{
    if (len == 1)
    {
        return 1;
    }

    // decode the code point: the lead byte's payload, then 6 bits per continuation byte
    char32_t cp = static_cast<unsigned char>(text[i]) & (0xFF >> (len + 1));
    for (size_t k = 1; k < len; ++k)
    {
        cp = (cp << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3F);
    }

    const int w = wcwidth(static_cast<wchar_t>(cp));
    return w < 0 ? 1 : w;
}

// splits text into rows of at most `width` columns, never inside a character; breaks after the last space in the row when there is one, so words stay whole.
std::vector<std::string> wrap(const std::string& text, int width)
{
    std::vector<std::string> rows;
    std::string row;
    int cols = 0;

    size_t spaceAt = std::string::npos; // byte position of the last space in `row`
    int colsBeforeSpace = 0; // columns in `row` before that space

    size_t i = 0;
    while (i < text.size())
    {
        size_t len = utf8Length(static_cast<unsigned char>(text[i]));
        len = std::min(len, text.size() - i);  // a cut-off character at the very end
        const int cw = charWidth(text, i, len);

        if (cols + cw > width && !row.empty())
        {
            if (spaceAt != std::string::npos && spaceAt > 0)
            {
                // move the unfinished word down
                std::string word = row.substr(spaceAt + 1);
                row.resize(spaceAt);
                rows.push_back(row);
                row = word;
                cols = cols - colsBeforeSpace - 1;
            }
            else
            {
                // one word longer than the row: has to be cut
                rows.push_back(row);
                row.clear();
                cols = 0;
            }
            spaceAt = std::string::npos;
        }

        if (text[i] == ' ')
        {
            spaceAt = row.size();
            colsBeforeSpace = cols;
        }
        row.append(text, i, len);
        cols += cw;
        i += len;
    }
    rows.push_back(row); // an empty line is still one row
    return rows;
}

bool drawEditLine(WINDOW* win, const LineEditor& line)
{
    const int w = getmaxx(win);
    const int startCol = getcurx(win);
    const int room = w - startCol - 1;
    if (room <= 0)
    {
        return false;
    }

    size_t start = 0;
    if (line.cursor > static_cast<size_t>(room))
    {
        start = line.cursor - room;
    }
    const std::string visible = line.text.substr(start, room);
    waddstr(win, visible.c_str());

    wmove(win, 0, startCol + static_cast<int>(line.cursor - start));
    return true;
}

// one screen row of a pane line
struct Row
{
    const Line* line;
    std::string text;
    bool first;  // the line's first row where name is
};

}


void drawSidebar(WINDOW* win, const ChatCore& core, const UiState& ui, const InputState& input)
{
    int h, w;
    getmaxyx(win, h, w);
    const int width = w - 1; // the last column is the border

    const bool focused = input.getFocus() == Focus::SIDEBAR;

    // border on the right
    wattrset(win, COLOR_PAIR(PAIR_BORDER));
    mvwvline(win, 0, w - 1, ACS_VLINE, h);
    wattrset(win, A_NORMAL);

    // title
    wattrset(win, focused ? (A_BOLD | A_REVERSE) : A_BOLD);
    mvwaddnstr(win, 0, 1, " Contacts ", width - 1);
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

        // "> * name suffix": the pointer (only while focused), the online mark, then the name, cut to fit and padded to the full width, so a highlight covers the whole row
        const bool pointed = focused && input.getSelected() == c.id;
        std::string text = pointed ? ">" : " ";
        text += c.online ? "* " : "  ";
        const int roomForName = width - 3 - static_cast<int>(suffix.size());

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

void drawHeader(WINDOW* win, const ChatCore& core, const UiState& ui)
{
    const int w = getmaxx(win);

    // what to show on the left (who) and on the right (the connection)
    std::string title;
    std::string status;
    std::string shortStatus;
    attr_t statusAttr = A_NORMAL;

    const std::optional<PeerId> shown = ui.shownPeer();
    if (!shown)
    {
        title = " Console";
        status = "/chat name to start talking ";
    }
    else
    {
        // not a contact: fall back to the fingerprint of their ID
        title = " " + idFingerPrint(shown->data());
        status = "not connected ";

        for (const ContactStatus& c : core.contactList())
        {
            if (c.id != *shown)
            {
                continue;
            }
            title = " " + c.name;
            if (!c.online)
            {
                status = "offline ";
            }
            else if (c.state == SessionState::READY)
            {
                status = "secure  " + ui.fingerprintOf(c.id) + " ";
                shortStatus = "secure ";
                statusAttr = COLOR_PAIR(PAIR_SECURE);
            }
            else if (c.state == SessionState::OFFERED)
            {
                status = "connecting... ";
            }
            break;
        }
    }

    // reversed bar across the whole row
    wattrset(win, A_REVERSE);
    mvwhline(win, 0, 0, ' ', w);

    wattrset(win, A_REVERSE | A_BOLD);
    mvwaddnstr(win, 0, 0, title.c_str(), w);

    // status on the right only if it fits beside the title
    int col = w - static_cast<int>(status.size());
    if (col <= static_cast<int>(title.size()) + 1 && !shortStatus.empty())
    {
        status = shortStatus;
        col = w - static_cast<int>(status.size());
    }
    if (col > static_cast<int>(title.size()) + 1)
    {
        wattrset(win, A_REVERSE | statusAttr);
        mvwaddnstr(win, 0, col, status.c_str(), w - col);
    }
    wattrset(win, A_NORMAL);
}

int drawMessages(WINDOW* win, const UiState& ui, int scroll)
{
    int h, w;
    getmaxyx(win, h, w);

    // enough rows for the window plus the ones scrolled off below it
    const size_t wanted = static_cast<size_t>(h) + static_cast<size_t>(scroll);

    // the newest rows first
    std::vector<Row> rows;
    const std::vector<Line>& pane = ui.getPane();
    for (auto it = pane.rbegin(); it != pane.rend() && rows.size() < wanted; ++it)
    {
        std::string full = it->text;
        if (it->kind == UiEventKind::MESSAGE || it->kind == UiEventKind::SENT)
        {
            full = it->who + ": " + it->text;
        }
        else if (it->kind == UiEventKind::WARNING)
        {
            full = "! " + it->text;
        }

        const std::vector<std::string> pieces = wrap(full, w);
        for (size_t k = pieces.size(); k-- > 0 && rows.size() < wanted; )
        {
            rows.push_back({&*it, pieces[k], k == 0});
        }
    }

    // never scroll further up than the pane has rows
    const int total = static_cast<int>(rows.size());
    const int maxScroll = total > h ? total - h : 0;
    const int used = scroll < maxScroll ? scroll : maxScroll;

    const int shown = std::min(h, total - used);
    for (int r = 0; r < shown; ++r)
    {
        const Row& row = rows[used + r];
        const int y = shown - 1 - r;

        const bool chat = row.line->kind == UiEventKind::MESSAGE || row.line->kind == UiEventKind::SENT;
        const attr_t textAttr = chat ? A_NORMAL : attrFor(row.line->kind);

        if (chat && row.first)
        {
            // the name in its colour, then the text plain
            const size_t nameLen = std::min(row.line->who.size() + 1, row.text.size());   // "name:"
            wattrset(win, attrFor(row.line->kind));
            mvwaddnstr(win, y, 0, row.text.c_str(), static_cast<int>(nameLen));
            wattrset(win, textAttr);
            waddstr(win, row.text.c_str() + nameLen);
        }
        else
        {
            wattrset(win, textAttr);
            mvwaddstr(win, y, 0, row.text.c_str());
        }
    }

    if (used > 0)
    {
        const char* more = " more below: G ";
        const int len = static_cast<int>(std::strlen(more));
        if (len < w)
        {
            wattrset(win, A_REVERSE | A_BOLD);
            mvwaddstr(win, h - 1, w - len, more);
        }
    }

    wattrset(win, A_NORMAL);
    return used;
}

void drawInput(WINDOW* win, const InputState& input, const ChatCore& core)
{
    const Mode mode = input.getMode();

    // the mode badge: white NORMAL, green INSERT, yellow COMMAND
    attr_t badge = A_REVERSE | A_BOLD;
    const char* label = " NORMAL ";
    switch (mode)
    {
        case Mode::NORMAL:
            break;
        case Mode::INSERT:
            badge |= COLOR_PAIR(PAIR_YOU);
            label = " INSERT ";
            break;
        case Mode::COMMAND:
            badge |= COLOR_PAIR(PAIR_NOTICE);
            label = " COMMAND ";
            break;
    }
    wattrset(win, badge);
    mvwaddstr(win, 0, 0, label);
    wattrset(win, A_NORMAL);
    waddch(win, ' ');

    // COMMAND mode: ':' and the command being typed, instead of the prompt
    if (mode == Mode::COMMAND)
    {
        wattrset(win, A_BOLD);
        waddch(win, ':');
        wattrset(win, A_NORMAL);
        const bool fits = drawEditLine(win, input.getCommand());
        curs_set(fits ? 1 : 0);
        return;
    }

    // the prompt: "you > " or "you -> bob > "
    std::string target;
    const std::optional<PeerId> current = core.currentChat();
    if (current)
    {
        target = idFingerPrint(current->data());
        for (const ContactStatus& c : core.contactList())
        {
            if (c.id == *current)
            {
                target = c.name;
                break;
            }
        }
    }

    wattrset(win, COLOR_PAIR(PAIR_YOU) | A_BOLD);
    waddstr(win, "you");
    wattrset(win, A_NORMAL);
    if (!target.empty())
    {
        waddstr(win, " -> ");
        wattrset(win, COLOR_PAIR(PAIR_THEM) | A_BOLD);
        waddnstr(win, target.c_str(), getmaxx(win) / 3);   // a long name can't push the text off screen
        wattrset(win, A_NORMAL);
    }
    waddstr(win, " > ");

    // the message, with a cursor only while typing it
    const bool fits = drawEditLine(win, input.getMessage());
    curs_set(fits && mode == Mode::INSERT ? 1 : 0);
}

Key toKey(int ch)
{
    switch (ch)
    {
        case 3:
            return Key{KeyCode::CTRL_C};

        case '\n':
        case '\r':
        case KEY_ENTER:
            return Key{KeyCode::ENTER};

        case KEY_BACKSPACE:
        case 127:
        case '\b':
            return Key{KeyCode::BACKSPACE};

        case KEY_DC:
            return Key{KeyCode::DELETE};

        case KEY_LEFT:
            return Key{KeyCode::LEFT};

        case KEY_RIGHT:
            return Key{KeyCode::RIGHT};

        case KEY_HOME:
            return Key{KeyCode::HOME};
        case 1:
            return Key{KeyCode::CTRL_A};

        case KEY_END:
            return Key{KeyCode::END};

        case 4:
            return Key{KeyCode::CTRL_D};

        case 5:
            return Key{KeyCode::CTRL_E};

        case 21:
            return Key{KeyCode::CTRL_U};
        
        case 27:
            return Key{KeyCode::ESC};

        default:
            if (ch >= 32 && ch <= 126)
            {
                return Key{KeyCode::CHAR, static_cast<char>(ch)};
            }
            return Key{KeyCode::NONE};
    }
}
