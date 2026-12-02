#include "inputstate.hpp"


Action InputState::handle(const Key& key)
{
    switch (getMode())
    {
        case Mode::NORMAL:
            return handleNormal(key);
        case Mode::INSERT:
            return handleInsert(key);
    }
    return Action{};
}

Mode InputState::getMode() const
{
    return mode;
}

const std::string& InputState::getText() const
{
    return text;
}

size_t InputState::getCursor() const
{
    return cursor;
}


Action InputState::handleNormal(const Key& key)
{
    Action act{};

    switch (key.code)
    {
        case KeyCode::CHAR:
            if (key.ch == 'i')
            {
                mode = Mode::INSERT;
            }
            return act;
        case KeyCode::CTRL_C:
            act.kind = ActionKind::QUIT;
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
        case KeyCode::CHAR:
            text.insert(cursor, 1, key.ch);
            ++cursor;
            return act;

        case KeyCode::NONE:
            return act;

        case KeyCode::ESC:
            mode = Mode::NORMAL;
            return act;

        case KeyCode::CTRL_C:
            act.kind = ActionKind::QUIT;
            return act;

        case KeyCode::ENTER:
            act.kind = ActionKind::SUBMIT;
            act.line = text;
            text.clear();
            cursor = 0;
            return act;

        case KeyCode::BACKSPACE:
            if (cursor > 0)
            {
                text.erase(cursor - 1, 1);
                --cursor;
            }
            return act;

        case KeyCode::DELETE:
            if (cursor < text.size())
            {
                text.erase(cursor, 1);
            }
            return act;

        case KeyCode::LEFT:
            if (cursor > 0)
            {
                --cursor;
            }
            return act;

        case KeyCode::RIGHT:
            if (cursor < text.size())
            {
                ++cursor;
            }
            return act;

        case KeyCode::HOME:
        case KeyCode::CTRL_A:
            cursor = 0;
            return act;

        case KeyCode::END:
        case KeyCode::CTRL_E:
            cursor = text.size();
            return act;

        case KeyCode::CTRL_U:
            text.clear();
            cursor = 0;
            return act;
    }
    return act;
}
