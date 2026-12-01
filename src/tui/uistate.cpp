#include "uistate.hpp"

const std::vector<Line>& UiState::getPane() const
{
    if (shown)
    {
        auto it = chatHistory.find(*shown);
        if (it != chatHistory.end())
        {
            return it->second;
        }
        return noLines;
    }
    return console;
}

std::optional<PeerId> UiState::shownPeer() const
{
    return shown;
}

bool UiState::isUnread(const PeerId& peer) const
{
    return unread.contains(peer);
}

std::string UiState::fingerprintOf(const PeerId& peer) const
{
    auto it = fingerprints.find(peer);
    if (it != fingerprints.end())
    {
        return it->second;
    }
    return "";
}

void UiState::apply(const UiEvent& e)
{
    Line line{e.kind, "", e.text};
    switch (e.kind)
    {
        case UiEventKind::MESSAGE:
            line.who = e.name;
            if (!e.peerId)
            {
                addLine(pane(shown), line);
                break;
            }
            addConversationLine(*e.peerId, line);
            break;
        case UiEventKind::SENT:
            line.who = "you";
            if (!e.peerId)
            {
                addLine(pane(shown), line);
                break;
            }
            addConversationLine(*e.peerId, line);
            break;
        case UiEventKind::CONNECTED:
            line.who = e.name;
            line.text = "Verified secure connection. Fingerprint: " + e.fingerprint;
            if (!e.peerId)
            {
                addLine(pane(shown), line);
                break;
            }
            fingerprints[*e.peerId] = e.fingerprint;
            addConversationLine(*e.peerId, line);
            break;
        case UiEventKind::NOTICE:
        case UiEventKind::WARNING:
            addLine(pane(shown), line);
            if (e.peerId && (shown != e.peerId))
            {
                addConversationLine(*e.peerId, line);
            }
            break;
        case UiEventKind::INFO:
            addLine(pane(shown), line);
            break;
        case UiEventKind::CHAT_CHANGED:
            shown = e.peerId;
            if (shown)
            {
                unread.erase(*shown);
            }
            break;
    }
}


std::vector<Line>& UiState::pane(const std::optional<PeerId>& who)
{
    if (who)
    {
        return chatHistory[*who];
    }
    return console;
}

void UiState::addLine(std::vector<Line>& to, const Line& line)
{
    to.push_back(line);
    if (to.size() > MAX_LINES)
    {
        to.erase(to.begin());
    }
}

void UiState::addConversationLine(const PeerId& peer, const Line& line)
{   
    addLine(chatHistory[peer], line);
    if (!shown || *shown != peer)
    {
        unread.insert(peer);
    }
}
