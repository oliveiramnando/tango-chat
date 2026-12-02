#ifndef INPUTSTATE_HPP
#define INPUTSTATE_HPP

#include <string>

enum class Mode
{
    NORMAL,
    INSERT,
};

enum class KeyCode
{
    CHAR, ENTER, ESC, BACKSPACE, DELETE,
    LEFT, RIGHT, HOME, END,
    CTRL_A, CTRL_C, CTRL_E, CTRL_U,
    NONE,
};

struct Key 
{
    KeyCode code = KeyCode::NONE;
    char ch = 0;
};

enum class ActionKind
{
    NONE,
    SUBMIT,
    QUIT,
};

struct Action
{
    ActionKind kind = ActionKind::NONE;
    std::string line;
};

class InputState
{

public:
    Action handle(const Key& key);

    Mode getMode() const;
    const std::string& getText() const;
    size_t getCursor() const;

private:
    Mode mode = Mode::NORMAL;
    std::string text;
    size_t cursor = 0;

    Action handleNormal(const Key& key);
    Action handleInsert(const Key& key);

};

#endif