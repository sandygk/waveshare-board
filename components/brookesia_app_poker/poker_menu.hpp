#pragma once

#include <cstdio>
#include "poker_rules.hpp"
#include "poker_view.hpp"
#include "poker_wins.hpp"

// The menu (Sandy, 2026-12-06; it replaces the Continue / New match choice): First and Last pressed together
// during a match dim the table and show the wins in a panel (poker_wins.hpp), with "Close" over First and
// "Clear" over Last (no Middle tab), the Clear tab red. Clear works the way Fold does when checking is free: the first
// press arms it (the tab says "Clear?", the panel's title says to press again), a second Last press clears both
// counts to 0, saves them and closes the menu, First closes it, and Middle only takes the question back. Like Fold,
// it has no timeout. Close goes back to
// the match exactly as it was. Poker opens straight into the saved match (or a new one), with no question.
namespace poker {

enum class MenuAct : uint8_t { NONE, CLOSE, ARM, DISARM, CLEAR };

constexpr uint8_t MENU_DIM_OPA = 89;     // black at 35 % over the table
constexpr uint32_t MENU_FADE_MS = 200;

struct Menu {
    bool up = false;
    bool armed = false;
};

// Whether a saved match should be played on: one that ended opens as a new match.
inline bool keep_saved(bool loaded, const Game &g)
{
    return loaded && (g.phase != Phase::IDLE) && !g.match_over;
}

// Whether the chord may open the menu now: during a match, not over the menu itself.
inline bool chord_opens_menu(const Game &g, const Menu &m)
{
    return !m.up && (g.phase != Phase::IDLE);
}

inline void menu_open(Menu &m)
{
    m.up = true;
    m.armed = false;
}

// A key while the menu shows. Only short presses count (a long Middle press powers the board off; long First and
// Last presses do nothing here). Clearing sets w to 0 and 0 and closes the menu; Close (First) closes it armed or not; Middle takes the question back.
inline MenuAct menu_press(Menu &m, Wins &w, Key key, bool long_press)
{
    if (!m.up || long_press) {
        return MenuAct::NONE;
    }
    if (m.armed) {
        m.armed = false;
        if (key == Key::LAST) {
            w = Wins();
            m.up = false;
            return MenuAct::CLEAR;
        }
        if (key == Key::FIRST) {
            m.up = false;
            return MenuAct::CLOSE;
        }
        return MenuAct::DISARM;
    }
    if (key == Key::FIRST) {
        m.up = false;
        return MenuAct::CLOSE;
    }
    if (key == Key::LAST) {
        m.armed = true;
        return MenuAct::ARM;
    }
    return MenuAct::NONE;
}

inline void menu_tabs(const Menu &m, TabView tabs[3])
{
    tabs[0] = TabView();
    snprintf(tabs[0].text, sizeof(tabs[0].text), "Close");
    tabs[0].style = TabStyle::CALL;
    tabs[1] = TabView();
    tabs[1].empty = true;
    tabs[2] = TabView();
    snprintf(tabs[2].text, sizeof(tabs[2].text), "%s", m.armed ? "Clear?" : "Clear");
    tabs[2].style = TabStyle::FOLD;
}

} // namespace poker
