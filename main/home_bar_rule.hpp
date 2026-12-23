#pragma once

#include <cstdint>

// Brookesia's home bar (its bottom gesture indicator, a 240 x 10 white bar 10 px above the bottom edge) sits on
// LVGL's system layer over every app. Every app hides it and shows it again while a finger is on the screen,
// then hides it HOME_BAR_SHOW_MS after the finger lifts (Sandy, 2026-12-03 for Poker, 2026-12-04 for every app).
// Show and hide are instant, with no fade. The home swipe works the same with the bar hidden; Brookesia also
// shows the bar as the swipe's feedback and springs it back after the finger lifts, so in an app the bar is never
// hidden while it springs back. The launcher and its open folders never show the bar (Sandy, 2026-12-06: no white
// bar on the main menu): Brookesia shows it again on every screen change, and the rule hides it at once there, even
// while it springs back from the swipe that came home (home_bar.cpp stops the spring first). Sandy, 2026-12-07: the
// bar stays in apps; only the launcher drops it. There is no recents screen (launcher_gesture.hpp). home_bar.cpp
// runs it for every app, so an app needs no code of its own for it. Host tested (test/host/test_home_bar.cpp).
constexpr uint32_t HOME_BAR_SHOW_MS = 3000;

enum class BarAct : uint8_t { NONE, SHOW, HIDE };

// update()'s app for the launcher and its folders (no app on screen).
constexpr int HOME_BAR_LAUNCHER = -1;

class HomeBarRule {
public:
    // Every tick and before every frame: what to do with the bar now. app is the id of the app on screen, or
    // HOME_BAR_LAUNCHER. A new app on screen starts with the bar hidden.
    BarAct update(uint32_t now_ms, int app, bool touch_down, bool bar_visible, bool springing_back)
    {
        if (app != _app) {
            _app = app;
            _touched = false;
            _last_touch_ms = 0;
        }
        if (app == HOME_BAR_LAUNCHER) {
            return bar_visible ? BarAct::HIDE : BarAct::NONE;
        }
        if (app < 0) {
            return BarAct::NONE;
        }
        if (touch_down) {
            _touched = true;
            _last_touch_ms = now_ms;
            return bar_visible ? BarAct::NONE : BarAct::SHOW;
        }
        if (!bar_visible || springing_back) {
            return BarAct::NONE;
        }
        if (_touched && ((int32_t)(now_ms - _last_touch_ms) < (int32_t)HOME_BAR_SHOW_MS)) {
            return BarAct::NONE;
        }
        return BarAct::HIDE;
    }

private:
    int _app = -1;
    bool _touched = false;
    uint32_t _last_touch_ms = 0;
};
