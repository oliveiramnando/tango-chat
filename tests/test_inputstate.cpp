#include "doctest.h"
#include "inputstate.hpp"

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
