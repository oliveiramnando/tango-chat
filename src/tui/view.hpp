#ifndef VIEW_HPP
#define VIEW_HPP

#include <string>

#include "chatcore.hpp"
#include "uistate.hpp"
#include "inputstate.hpp"
#include "screen.hpp"

void drawSidebar(WINDOW* win, const ChatCore& core, const UiState& ui, const InputState& input);
void drawHeader(WINDOW* win, const ChatCore& core, const UiState& ui);
void drawMessages(WINDOW* win, const UiState& ui);
void drawInput(WINDOW* win, const InputState& input, const ChatCore& core);

Key toKey(int ch);  // convert ncurses key code to our key

#endif