#include "view.hpp"



void drawSidebar(WINDOW* win, [[maybe_unused]] const ChatCore& core, [[maybe_unused]] const UiState& ui)
{
    mvwaddstr(win, 0, 0, "contacts (part 4)");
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