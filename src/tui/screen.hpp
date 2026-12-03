#ifndef SCREEN_HPP
#define SCREEN_HPP

#include "chatcore.hpp"

#include <ncurses.h>
#include <string>

struct Screen
{
    WINDOW* sidebar = nullptr;
    WINDOW* header = nullptr;
    WINDOW* messages = nullptr;
    WINDOW* input = nullptr;

    int rows = 0;
    int cols = 0;
    bool tooSmall = false; // terminal is too small to display the UI

    std::string unknownTerm;
    std::string fallbackTerm;
};

constexpr int SIDEBAR_WIDTH = 22;
constexpr int MIN_ROWS = 8;
constexpr int MIN_COLS = 50;

enum ColorPair : short
{
    PAIR_THEM = 1, // contact name
    PAIR_YOU, // your name
    PAIR_WARNING, // warning message
    PAIR_NOTICE, // notice message
    PAIR_SECURE, // verified connections
    PAIR_BORDER,
};

bool startScreen(Screen& screen);
void layoutScreen(Screen& screen);
void endScreen(Screen& screen);
attr_t attrFor(UiEventKind kind);

#endif