#include "inputstate.hpp"

#include <algorithm>

Action InputState::handle(const Key& key, const std::vector<PeerId>& contacts)
{
    switch (getMode())
    {
        case Mode::NORMAL:
            return handleNormal(key, contacts);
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

Focus InputState::getFocus() const
{
    return focus;
}

std::optional<PeerId> InputState::getSelected() const
{
    return selected;
}


Action InputState::handleNormal(const Key& key,  const std::vector<PeerId>& contacts)
{
    Action act{};

    switch (key.code)
    {
        case KeyCode::CHAR:
            switch (key.ch)
            {
                case 'i':
                    mode = Mode::INSERT;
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
                    break;
                case 'k':
                    if (focus == Focus::SIDEBAR)
                    {
                        moveSelection(-1, contacts);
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

