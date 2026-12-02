#include "inputstate.hpp"

#include <algorithm>
#include <climits>

bool LineEditor::edit(const Key& key)
{
    switch (key.code)
    {
        case KeyCode::CHAR:
            text.insert(cursor, 1, key.ch);
            ++cursor;
            return true;

        case KeyCode::NONE:
        case KeyCode::ESC:
        case KeyCode::CTRL_C:
        case KeyCode::CTRL_D:
        case KeyCode::ENTER:
            return false;

        case KeyCode::BACKSPACE:
            if (cursor > 0)
            {
                text.erase(cursor - 1, 1);
                --cursor;
            }
            return true;

        case KeyCode::DELETE:
            if (cursor < text.size())
            {
                text.erase(cursor, 1);
            }
            return true;

        case KeyCode::LEFT:
            if (cursor > 0)
            {
                --cursor;
            }
            return true;

        case KeyCode::RIGHT:
            if (cursor < text.size())
            {
                ++cursor;
            }
            return true;

        case KeyCode::HOME:
        case KeyCode::CTRL_A:
            cursor = 0;
            return true;

        case KeyCode::END:
        case KeyCode::CTRL_E:
            cursor = text.size();
            return true;

        case KeyCode::CTRL_U:
            text.clear();
            cursor = 0;
            return true;
    }
    return false;
}

void LineEditor::clear()
{
    text.clear();
    cursor = 0;
}

Action InputState::handle(const Key& key, const std::vector<PeerId>& contacts, int pageRows)
{
    switch (getMode())
    {
        case Mode::NORMAL:
            return handleNormal(key, contacts, pageRows);
        case Mode::INSERT:
            return handleInsert(key);
        case Mode::COMMAND:
            return handleCommand(key);
    }
    return Action{};
}

Mode InputState::getMode() const
{
    return mode;
}

const std::string& InputState::getText() const
{
    return message.text;
}

size_t InputState::getCursor() const
{
    return message.cursor;
}

Focus InputState::getFocus() const
{
    return focus;
}

std::optional<PeerId> InputState::getSelected() const
{
    return selected;
}

const LineEditor& InputState::getMessage() const
{
    return message;
}

const LineEditor& InputState::getCommand() const
{
    return command;
}

int InputState::getScroll() const
{
    return scroll;
}

void InputState::clampScroll(int max)
{
    if (scroll > max)
    {
        scroll = max;
    }
}

void InputState::scrollToBottom()
{
    scroll = 0;
}


Action InputState::handleNormal(const Key& key,  const std::vector<PeerId>& contacts, int pageRows)
{
    Action act{};

    const int half = pageRows / 2 > 0 ? pageRows / 2 : 1;
    const bool afterG = pendingG;
    pendingG = false;
    switch (key.code)
    {
        case KeyCode::CHAR:
            switch (key.ch)
            {
                case 'i':
                    mode = Mode::INSERT;
                    break;
                case ':':
                    mode = Mode::COMMAND;
                    command.clear();
                    break;
                case 'h':
                    focus = Focus::SIDEBAR;
                    break;
                case 'l':
                    focus = Focus::CHAT;
                    break;
                case 'j':
                    if (focus == Focus::SIDEBAR)
                    {
                        moveSelection(+1, contacts);
                    }
                    else
                    {
                        scrollDown(1);
                    }
                    break;
                case 'k':
                    if (focus == Focus::SIDEBAR)
                    {
                        moveSelection(-1, contacts);
                    }
                    else
                    {
                        scrollUp(1);
                    }
                    break;
                case 'g':
                    if (!afterG)
                    {
                        pendingG = true; 
                    }
                    else if (focus == Focus::SIDEBAR)
                    {
                        moveSelection(-1000000, contacts); 
                    }
                    else
                    {
                        scrollUp(INT_MAX);
                    }
                    break;
                case 'G':
                    if (focus == Focus::SIDEBAR)
                    {
                        moveSelection(+1000000, contacts);
                    }
                    else
                    {
                        scrollToBottom();
                    }
                    break;
                default:
                    break;
            }
            return act;
        case KeyCode::ENTER:
        {
            if (focus == Focus::SIDEBAR && selected && (std::find(contacts.begin(), contacts.end(), *selected)) != contacts.end())
            {
                focus = Focus::CHAT;
                return Action{ActionKind::OPEN_CHAT, "", *selected};
            }
            return act;
        }
        case KeyCode::CTRL_C:
            act.kind = ActionKind::QUIT;
            return act;
        case KeyCode::CTRL_D:
            if (focus == Focus::CHAT)
            {
                scrollDown(half);
            }
            return act;
        case KeyCode::CTRL_U:
            if (focus == Focus::CHAT)
            {
                scrollUp(half);
            }
            return act;
        default:
            return act;
    }
}

Action InputState::handleInsert(const Key& key)
{
    Action act{};
    switch (key.code)
    {
        case KeyCode::ESC:
            mode = Mode::NORMAL;
            return act;

        case KeyCode::CTRL_C:
            act.kind = ActionKind::QUIT;
            return act;

        case KeyCode::ENTER:
            act.kind = ActionKind::SUBMIT;
            act.line = message.text;
            message.clear();
            scroll = 0;
            return act;
        default:
            message.edit(key);
    }
    return act;
}

Action InputState::handleCommand(const Key& key)
{
    Action act{};

    switch (key.code)
    {
        case KeyCode::ESC:
        case KeyCode::CTRL_C:
            command.clear();
            mode = Mode::NORMAL;
            return act;
        
        case KeyCode::BACKSPACE:
            if (command.text.empty())
            {
                command.clear();
                mode = Mode::NORMAL;
                return act;
            }
            command.edit(key);
            return act;
        case KeyCode::ENTER:
        {
            std::string line = command.text;
            command.clear();
            mode = Mode::NORMAL;

            // trim spaces
            const size_t first = line.find_first_not_of(' ');
            if (first == std::string::npos)
            {
                return act; // empty or only spaces: do nothing
            }
            const size_t last = line.find_last_not_of(' ');
            line = line.substr(first, last - first + 1);

            if (line == "q" || line == "quit")
            {
                act.kind = ActionKind::QUIT;
                return act;
            }
            act.kind =  ActionKind::SUBMIT;
            act.line = "/" + line;
            return act;
        }
        default:
            command.edit(key);
            return act;
    }
}

void InputState::moveSelection(int step, const std::vector<PeerId>& contacts)
{
    if (contacts.empty())
    {
        selected.reset();
        return;
    }

    auto it = selected ? std::find(contacts.begin(), contacts.end(), *selected) : contacts.end();
    if (it == contacts.end())
    {
        selected = contacts.front();
        return;
    }

    long index = it - contacts.begin();
    index += step;

    const long last = static_cast<long>(contacts.size()) - 1;
    if (index < 0)
    {
        index = 0;
    }
    if (index > last)
    {
        index = last;
    }

    selected = contacts[static_cast<size_t>(index)];
}

void InputState::scrollUp(int rows)
{
    if (scroll > INT_MAX - rows)
    {
        scroll = INT_MAX;
    }
    else
    {
        scroll += rows;
    }
}

void InputState::scrollDown(int rows)
{
    scroll -= rows;
    if (scroll < 0)
    {
        scroll = 0;
    }
}


