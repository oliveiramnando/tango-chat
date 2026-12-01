#ifndef UISTATE_HPP
#define UISTATE_HPP

#include <string>
#include <map>
#include <vector>
#include <optional>
#include <set>

#include "chatcore.hpp"

struct Line
{
    UiEventKind kind;
    std::string who;
    std::string text;
};

class UiState
{
public:
    static constexpr size_t MAX_LINES = 1000;

    const std::vector<Line>& getPane() const;
    std::optional<PeerId> shownPeer() const;
    bool isUnread(const PeerId& peer) const;
    std::string fingerprintOf(const PeerId& peer) const;

    void apply(const UiEvent& e);
private:
    std::map<PeerId, std::vector<Line>> chatHistory; // each peer has a list of lines
    std::vector<Line> console;  // pane
    std::optional<PeerId> shown;    //which pane is on screen; empty means the console
    std::set<PeerId> unread;  // which peer have unread messages
    std::map<PeerId, std::string> fingerprints;

    std::vector<Line> noLines;  // no history yets

    std::vector<Line>& pane(const std::optional<PeerId>& who);
    void addLine(std::vector<Line>& to, const Line& line);
    void addConversationLine(const PeerId& peer, const Line& line);
};

#endif