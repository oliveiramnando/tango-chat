#ifndef INPUTSTATE_HPP
#define INPUTSTATE_HPP

#include "net.hpp"

#include <string>
#include <optional>
#include <vector>

enum class Mode
{
    NORMAL,
    INSERT,
    COMMAND,
};

enum class KeyCode
{
    CHAR, ENTER, ESC, BACKSPACE, DELETE,
    LEFT, RIGHT, HOME, END,
    CTRL_A, CTRL_C, CTRL_D, CTRL_E, CTRL_U,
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
    OPEN_CHAT,
};

struct Action
{
    ActionKind kind = ActionKind::NONE;
    std::string line;
    PeerId peer{};
};

enum class Focus
{
    SIDEBAR,
    CHAT,
};

struct LineEditor
{
    std::string text;
    size_t cursor = 0;

    bool edit(const Key& key);
    void clear();
};

class InputState
{

public:
    Action handle(const Key& key, const std::vector<PeerId>& contacts = {}, int pageRows = 1);
    
    Mode getMode() const;
    const std::string& getText() const;
    size_t getCursor() const;
    Focus getFocus() const;
    std::optional<PeerId> getSelected() const;
    int getScroll() const;

    void clampScroll(int max);
    void scrollToBottom();

    const LineEditor& getMessage() const;
    const LineEditor& getCommand() const;

private:
    Mode mode = Mode::NORMAL;
    LineEditor message;
    LineEditor command;
    Focus focus = Focus::SIDEBAR;
    std::optional<PeerId> selected;
    int scroll = 0;
    bool pendingG = false;

    Action handleNormal(const Key& key, const std::vector<PeerId>& contacts, int pageRows);
    Action handleInsert(const Key& key);
    Action handleCommand(const Key& key);

    void moveSelection(int step, const std::vector<PeerId>& contacts);
    void scrollUp(int rows);
    void scrollDown(int rows);
};

#endif