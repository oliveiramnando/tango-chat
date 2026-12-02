#include "doctest.h"
#include "inputstate.hpp"

#include <algorithm>
#include <random>
#include <string>
#include <vector>

using namespace std;

// ---------- helpers ----------

namespace
{
Key key(KeyCode code)
{
    return Key{code};
}

Key letter(char ch)
{
    return Key{KeyCode::CHAR, ch};
}

// presses each character as a CHAR key; returns the last action
Action typeText(InputState& in, const string& text)
{
    Action last{};
    for (char ch : text)
    {
        last = in.handle(letter(ch));
    }
    return last;
}

// a state already in INSERT mode with `text` typed
InputState inserting(const string& text = "")
{
    InputState in;
    in.handle(letter('i'));
    typeText(in, text);
    return in;
}
}

// ---------- starting point ----------

TEST_CASE("inputstate: starts in NORMAL mode with an empty line")
{
    InputState in;
    CHECK(in.getMode() == Mode::NORMAL);
    CHECK(in.getText().empty());
    CHECK(in.getCursor() == 0);
}

// ---------- NORMAL mode ----------

TEST_CASE("inputstate NORMAL: letters don't type anything")
{
    InputState in;
    const Action a = typeText(in, "hello world");   // no 'i' in it
    CHECK(a.kind == ActionKind::NONE);
    CHECK(in.getText().empty());
    CHECK(in.getMode() == Mode::NORMAL);
}

TEST_CASE("inputstate NORMAL: i switches to INSERT without typing an i")
{
    InputState in;
    const Action a = in.handle(letter('i'));
    CHECK(a.kind == ActionKind::NONE);
    CHECK(in.getMode() == Mode::INSERT);
    CHECK(in.getText().empty());
}

TEST_CASE("inputstate NORMAL: Ctrl+C quits")
{
    InputState in;
    CHECK(in.handle(key(KeyCode::CTRL_C)).kind == ActionKind::QUIT);
}

TEST_CASE("inputstate NORMAL: Enter, Esc and editing keys do nothing")
{
    InputState in = inserting("draft");
    in.handle(key(KeyCode::ESC));
    REQUIRE(in.getMode() == Mode::NORMAL);

    for (KeyCode code : {KeyCode::ENTER, KeyCode::ESC, KeyCode::BACKSPACE, KeyCode::DELETE,
                         KeyCode::LEFT, KeyCode::RIGHT, KeyCode::HOME, KeyCode::END,
                         KeyCode::CTRL_A, KeyCode::CTRL_E, KeyCode::CTRL_U, KeyCode::NONE})
    {
        CAPTURE(int(code));
        CHECK(in.handle(key(code)).kind == ActionKind::NONE);   // Enter doesn't send from NORMAL
        CHECK(in.getText() == "draft");
        CHECK(in.getCursor() == 5);
        CHECK(in.getMode() == Mode::NORMAL);
    }
}

// ---------- switching modes ----------

TEST_CASE("inputstate: Esc goes back to NORMAL and keeps what was typed")
{
    InputState in = inserting("half a mess");
    CHECK(in.handle(key(KeyCode::ESC)).kind == ActionKind::NONE);
    CHECK(in.getMode() == Mode::NORMAL);
    CHECK(in.getText() == "half a mess");
    CHECK(in.getCursor() == 11);

    // back in, carry on where you stopped
    in.handle(letter('i'));
    typeText(in, "age");
    CHECK(in.getText() == "half a message");
}

TEST_CASE("inputstate INSERT: i types an i")
{
    InputState in = inserting("h");
    in.handle(letter('i'));
    CHECK(in.getText() == "hi");
    CHECK(in.getMode() == Mode::INSERT);
}

TEST_CASE("inputstate INSERT: Ctrl+C quits here too")
{
    InputState in = inserting("unsent");
    CHECK(in.handle(key(KeyCode::CTRL_C)).kind == ActionKind::QUIT);
}

// ---------- sending ----------

TEST_CASE("inputstate INSERT: Enter submits the line and clears it, staying in INSERT")
{
    InputState in = inserting("hello bob");
    const Action a = in.handle(key(KeyCode::ENTER));
    CHECK(a.kind == ActionKind::SUBMIT);
    CHECK(a.line == "hello bob");
    CHECK(in.getText().empty());
    CHECK(in.getCursor() == 0);
    CHECK(in.getMode() == Mode::INSERT);        // ready for the next message
}

TEST_CASE("inputstate INSERT: Enter after editing submits the edited line")
{
    InputState in = inserting("helo");
    in.handle(key(KeyCode::LEFT));
    in.handle(letter('l'));
    CHECK(in.handle(key(KeyCode::ENTER)).line == "hello");
}

// ---------- editing ----------

TEST_CASE("inputstate INSERT: typing inserts at the cursor")
{
    InputState in = inserting("ac");
    in.handle(key(KeyCode::LEFT));
    in.handle(letter('b'));
    CHECK(in.getText() == "abc");
    CHECK(in.getCursor() == 2);
}

TEST_CASE("inputstate INSERT: Home, End, Ctrl+A and Ctrl+E jump to the ends")
{
    InputState in = inserting("middle");
    in.handle(key(KeyCode::HOME));
    CHECK(in.getCursor() == 0);
    in.handle(key(KeyCode::END));
    CHECK(in.getCursor() == 6);
    in.handle(key(KeyCode::CTRL_A));
    CHECK(in.getCursor() == 0);
    in.handle(key(KeyCode::CTRL_E));
    CHECK(in.getCursor() == 6);
}

TEST_CASE("inputstate INSERT: Backspace and Delete remove before and under the cursor")
{
    InputState in = inserting("abcd");
    in.handle(key(KeyCode::LEFT));
    in.handle(key(KeyCode::LEFT));          // ab|cd
    in.handle(key(KeyCode::BACKSPACE));     // a|cd
    CHECK(in.getText() == "acd");
    CHECK(in.getCursor() == 1);
    in.handle(key(KeyCode::DELETE));        // a|d
    CHECK(in.getText() == "ad");
    CHECK(in.getCursor() == 1);
}

TEST_CASE("inputstate INSERT: the cursor never leaves the line")
{
    InputState in = inserting("ab");
    for (int i = 0; i < 5; ++i)
    {
        in.handle(key(KeyCode::RIGHT));
    }
    CHECK(in.getCursor() == 2);
    in.handle(key(KeyCode::DELETE));        // nothing under the cursor at the end
    CHECK(in.getText() == "ab");

    for (int i = 0; i < 5; ++i)
    {
        in.handle(key(KeyCode::LEFT));
    }
    CHECK(in.getCursor() == 0);
    in.handle(key(KeyCode::BACKSPACE));     // nothing before the cursor at the start
    CHECK(in.getText() == "ab");
}

TEST_CASE("inputstate INSERT: Ctrl+U clears the line")
{
    InputState in = inserting("never mind");
    in.handle(key(KeyCode::CTRL_U));
    CHECK(in.getText().empty());
    CHECK(in.getCursor() == 0);
}

TEST_CASE("inputstate INSERT: an unknown key changes nothing")
{
    InputState in = inserting("same");
    CHECK(in.handle(key(KeyCode::NONE)).kind == ActionKind::NONE);
    CHECK(in.getText() == "same");
    CHECK(in.getCursor() == 4);
}

// ---------- any sequence of keys ----------

TEST_CASE("inputstate: random key presses never put the cursor past the text")
{
    // the property every editing rule depends on: 0 <= cursor <= text.size()
    const vector<Key> keys = {
        letter('a'), letter('i'), letter(' '), key(KeyCode::ENTER), key(KeyCode::ESC),
        key(KeyCode::BACKSPACE), key(KeyCode::DELETE), key(KeyCode::LEFT), key(KeyCode::RIGHT),
        key(KeyCode::HOME), key(KeyCode::END), key(KeyCode::CTRL_A), key(KeyCode::CTRL_E),
        key(KeyCode::CTRL_U), key(KeyCode::NONE),
    };
    mt19937 rng(12345);   // fixed seed: the same sequence every run
    uniform_int_distribution<size_t> pick(0, keys.size() - 1);

    InputState in;
    for (int i = 0; i < 20000; ++i)
    {
        const Action a = in.handle(keys[pick(rng)]);
        REQUIRE(in.getCursor() <= in.getText().size());
        REQUIRE(a.kind != ActionKind::QUIT);     // no Ctrl+C in the list
        if (a.kind == ActionKind::SUBMIT)
        {
            REQUIRE(in.getText().empty());
        }
    }
}

// =====================================================================
// focus and selection (step 2)
// =====================================================================

namespace
{
PeerId idOf(unsigned char fill)
{
    PeerId id{};
    id.fill(fill);
    return id;
}

const PeerId ALICE = idOf(0xA1);
const PeerId BOB = idOf(0xB0);
const PeerId CAROL = idOf(0xC0);
const PeerId DAVE = idOf(0xD0);
const vector<PeerId> THREE = {ALICE, BOB, CAROL};   // in sidebar order

Action press(InputState& in, char ch, const vector<PeerId>& contacts = THREE)
{
    return in.handle(letter(ch), contacts);
}
}

TEST_CASE("selection: starts with the sidebar focused and nothing selected")
{
    InputState in;
    CHECK(in.getFocus() == Focus::SIDEBAR);
    CHECK_FALSE(in.getSelected().has_value());
}

TEST_CASE("selection: the first j or k selects the first contact")
{
    InputState down;
    press(down, 'j');
    CHECK(down.getSelected() == ALICE);

    InputState up;
    press(up, 'k');
    CHECK(up.getSelected() == ALICE);
}

TEST_CASE("selection: j and k move one contact, and stop at both ends")
{
    InputState in;
    press(in, 'j');                          // alice
    press(in, 'j');
    CHECK(in.getSelected() == BOB);
    press(in, 'j');
    CHECK(in.getSelected() == CAROL);
    press(in, 'j');                          // already the last
    CHECK(in.getSelected() == CAROL);

    press(in, 'k');
    CHECK(in.getSelected() == BOB);
    press(in, 'k');
    press(in, 'k');                          // already the first
    CHECK(in.getSelected() == ALICE);
}

TEST_CASE("selection: it follows the person, not the row, when the list changes")
{
    InputState in;
    press(in, 'j');
    press(in, 'j');
    REQUIRE(in.getSelected() == BOB);

    // a new contact sorts in above bob: bob moves down a row, the selection stays on bob
    const vector<PeerId> withAaron = {idOf(0xAA), ALICE, BOB, CAROL};
    press(in, 'j', withAaron);
    CHECK(in.getSelected() == CAROL);        // one below bob, not one below row 1
}

TEST_CASE("selection: after the selected contact is removed, j starts again at the first")
{
    InputState in;
    press(in, 'j');
    press(in, 'j');
    REQUIRE(in.getSelected() == BOB);

    press(in, 'j', {ALICE, CAROL});          // bob was removed
    CHECK(in.getSelected() == ALICE);
}

TEST_CASE("selection: with no contacts, j clears the selection")
{
    InputState in;
    press(in, 'j');
    REQUIRE(in.getSelected().has_value());
    press(in, 'j', {});
    CHECK_FALSE(in.getSelected().has_value());
}

TEST_CASE("selection: h and l move focus; j and k only move the selection in the sidebar")
{
    InputState in;
    press(in, 'j');
    press(in, 'l');
    CHECK(in.getFocus() == Focus::CHAT);
    press(in, 'j');
    press(in, 'j');
    CHECK(in.getSelected() == ALICE);        // unchanged while the chat has focus

    press(in, 'h');
    CHECK(in.getFocus() == Focus::SIDEBAR);
    press(in, 'j');
    CHECK(in.getSelected() == BOB);          // remembered, and moves again
}

TEST_CASE("selection: Enter on a selected contact opens that chat and focuses it")
{
    InputState in;
    press(in, 'j');
    press(in, 'j');
    const Action a = in.handle(key(KeyCode::ENTER), THREE);
    CHECK(a.kind == ActionKind::OPEN_CHAT);
    CHECK(a.peer == BOB);
    CHECK(in.getFocus() == Focus::CHAT);
    CHECK(in.getMode() == Mode::NORMAL);     // i to start typing
}

TEST_CASE("selection: Enter opens nothing when it shouldn't")
{
    SUBCASE("nothing selected yet")
    {
        InputState in;
        CHECK(in.handle(key(KeyCode::ENTER), THREE).kind == ActionKind::NONE);
    }
    SUBCASE("the selected contact was removed")
    {
        InputState in;
        press(in, 'j');                      // alice
        CHECK(in.handle(key(KeyCode::ENTER), {BOB, CAROL}).kind == ActionKind::NONE);
        CHECK(in.getFocus() == Focus::SIDEBAR);
    }
    SUBCASE("the chat has focus")
    {
        InputState in;
        press(in, 'j');
        press(in, 'l');
        CHECK(in.handle(key(KeyCode::ENTER), THREE).kind == ActionKind::NONE);
    }
}

TEST_CASE("selection: in INSERT mode h j k l are just letters")
{
    InputState in;
    press(in, 'j');                          // alice
    press(in, 'i');
    for (char ch : string("hjkl"))
    {
        press(in, ch);
    }
    CHECK(in.getText() == "hjkl");
    CHECK(in.getSelected() == ALICE);
    CHECK(in.getFocus() == Focus::SIDEBAR);
}

TEST_CASE("selection: random keys never open a chat with someone outside the list")
{
    const vector<Key> keys = {letter('j'), letter('k'), letter('h'), letter('l'), letter('i'),
                              key(KeyCode::ESC), key(KeyCode::ENTER), letter('x')};
    const vector<vector<PeerId>> lists = {THREE, {ALICE}, {}, {BOB, DAVE}, {CAROL, ALICE, BOB}};
    mt19937 rng(777);
    uniform_int_distribution<size_t> pickKey(0, keys.size() - 1);
    uniform_int_distribution<size_t> pickList(0, lists.size() - 1);

    InputState in;
    vector<PeerId> current = THREE;
    for (int i = 0; i < 20000; ++i)
    {
        if (i % 50 == 0)
        {
            current = lists[pickList(rng)];  // the contact list changes now and then
        }
        const Action a = in.handle(keys[pickKey(rng)], current);
        if (a.kind == ActionKind::OPEN_CHAT)
        {
            REQUIRE(find(current.begin(), current.end(), a.peer) != current.end());
        }
    }
}

// =====================================================================
// the : command line (step 4)
// =====================================================================

namespace
{
// presses ':' then types `text` (no Enter)
void openCommand(InputState& in, const string& text = "")
{
    in.handle(letter(':'));
    typeText(in, text);
}

// a whole command, Enter included; returns what Enter produced
Action runCommand(InputState& in, const string& text)
{
    openCommand(in, text);
    return in.handle(key(KeyCode::ENTER));
}
}

TEST_CASE("command: ':' opens the command line, empty, without typing a ':'")
{
    InputState in;
    in.handle(letter(':'));
    CHECK(in.getMode() == Mode::COMMAND);
    CHECK(in.getCommand().text.empty());
    CHECK(in.getText().empty());
}

TEST_CASE("command: q and quit quit, with or without spaces around them")
{
    for (const string& text : {string("q"), string("quit"), string(" q"), string("quit  "), string("  q  ")})
    {
        CAPTURE(text);
        InputState in;
        CHECK(runCommand(in, text).kind == ActionKind::QUIT);
    }
}

TEST_CASE("command: anything else becomes the same line with a slash")
{
    InputState in;
    Action a = runCommand(in, "chat bob");
    CHECK(a.kind == ActionKind::SUBMIT);
    CHECK(a.line == "/chat bob");

    a = runCommand(in, "  add 2 carol ");        // trimmed at both ends, inner spaces kept
    CHECK(a.line == "/add 2 carol");

    a = runCommand(in, "users");
    CHECK(a.line == "/users");
}

TEST_CASE("command: q is only a whole word")
{
    InputState in;
    // these are not :q, so they go to the core, which decides what they mean
    for (const string& text : {string("qq"), string("quitnow"), string("q bob"), string("Q")})
    {
        CAPTURE(text);
        const Action a = runCommand(in, text);
        CHECK(a.kind == ActionKind::SUBMIT);
        CHECK(a.line == "/" + text);
    }
}

TEST_CASE("command: an empty or all-spaces command does nothing")
{
    for (const string& text : {string(""), string("   ")})
    {
        CAPTURE(text.size());
        InputState in;
        CHECK(runCommand(in, text).kind == ActionKind::NONE);
        CHECK(in.getMode() == Mode::NORMAL);
    }
}

TEST_CASE("command: Enter goes back to NORMAL and clears the command line")
{
    InputState in;
    runCommand(in, "users");
    CHECK(in.getMode() == Mode::NORMAL);
    CHECK(in.getCommand().text.empty());
    CHECK(in.getCommand().cursor == 0);

    in.handle(letter(':'));                      // the next ':' starts empty
    CHECK(in.getCommand().text.empty());
}

TEST_CASE("command: Esc and Ctrl+C cancel without running anything; Ctrl+C doesn't quit")
{
    for (KeyCode cancel : {KeyCode::ESC, KeyCode::CTRL_C})
    {
        CAPTURE(int(cancel));
        InputState in;
        openCommand(in, "q");
        const Action a = in.handle(key(cancel));
        CHECK(a.kind == ActionKind::NONE);
        CHECK(in.getMode() == Mode::NORMAL);

        in.handle(letter(':'));
        CHECK(in.getCommand().text.empty());     // the cancelled "q" is gone
    }
}

TEST_CASE("command: Backspace deletes, and on an empty line cancels")
{
    InputState in;
    openCommand(in, "ab");
    in.handle(key(KeyCode::BACKSPACE));
    CHECK(in.getCommand().text == "a");
    CHECK(in.getMode() == Mode::COMMAND);
    in.handle(key(KeyCode::BACKSPACE));
    CHECK(in.getCommand().text.empty());
    CHECK(in.getMode() == Mode::COMMAND);        // emptied, still open
    in.handle(key(KeyCode::BACKSPACE));
    CHECK(in.getMode() == Mode::NORMAL);         // Backspace on empty: cancel
}

TEST_CASE("command: the editing keys work on the command line")
{
    InputState in;
    openCommand(in, "chat bb");
    in.handle(key(KeyCode::LEFT));
    in.handle(letter('o'));                      // chat bob
    in.handle(key(KeyCode::HOME));
    in.handle(key(KeyCode::DELETE));             // hat bob
    in.handle(letter('c'));                      // chat bob
    CHECK(in.handle(key(KeyCode::ENTER)).line == "/chat bob");
}

TEST_CASE("command: typing a command never touches the half-typed message")
{
    InputState in;
    in.handle(letter('i'));
    typeText(in, "half a mess");
    in.handle(key(KeyCode::ESC));

    runCommand(in, "users");
    openCommand(in, "something");
    in.handle(key(KeyCode::ESC));

    CHECK(in.getText() == "half a mess");
    CHECK(in.getCursor() == 11);
    in.handle(letter('i'));
    typeText(in, "age");
    CHECK(in.handle(key(KeyCode::ENTER)).line == "half a message");
}

TEST_CASE("command: in INSERT mode ':' is just a character")
{
    InputState in = inserting("time 10");
    in.handle(letter(':'));
    typeText(in, "30");
    CHECK(in.getText() == "time 10:30");
    CHECK(in.getMode() == Mode::INSERT);
}

TEST_CASE("command: selection and focus are untouched by commands")
{
    InputState in;
    in.handle(letter('j'), THREE);
    in.handle(letter('j'), THREE);
    REQUIRE(in.getSelected() == BOB);
    runCommand(in, "users");
    CHECK(in.getSelected() == BOB);
    CHECK(in.getFocus() == Focus::SIDEBAR);
}
