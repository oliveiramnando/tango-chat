#ifndef VIEW_HPP
#define VIEW_HPP

#include <string>

#include "chatcore.hpp"
#include "uistate.hpp"
#include "screen.hpp"


void drawSidebar(WINDOW* win, const ChatCore& core, const UiState& ui);
void drawHeader(WINDOW* win, const ChatCore& core, const UiState& ui);
void drawMessages(WINDOW* win, const UiState& ui);

struct InputLine
{
    std::string text;
    size_t cursor = 0; // where the next character goes: 0 = before the first
};

enum class KeyResult
{
    NONE,  // nothing to do beyond redrawing
    SUBMIT, // Enter: send input.text
    QUIT, // Ctrl+C
};

KeyResult handleKey(int ch, InputLine& input);
void drawInput(WINDOW* win, const InputLine& input, const ChatCore& core);

#endif