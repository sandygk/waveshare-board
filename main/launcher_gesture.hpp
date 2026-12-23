#pragma once

#include <cstdint>

// What the board does with Brookesia's gestures (launcher_folders.cpp runs it first, before Brookesia's own handlers).
// There is no recents screen (Sandy, 2026-12-06: apps close on their own, so nothing is left to switch to).
// - On the launcher and in an open folder a gesture that starts in the bottom edge area never reaches Brookesia: it
//   does nothing, and no home bar grows. A folder closes by the keys (past either end) or a tap outside its panel, not
//   by a swipe. A swipe left or right in an open folder still turns its pages.
// - In an app the swipe up from the bottom edge reaches Brookesia whole, so its home bar grows under the finger and
//   its mask keeps the app from acting on the swipe, as before (Sandy, 2026-12-07: the bar stays in apps). Each of
//   its moves and its release is marked short, so it goes home, short or long, fast or slow, and never opens the
//   recents screen; the app then closes (close_on_home).
// - The swipe that came home from an app keeps the folder it was opened from open.
// Pure code, host tested in test/host/test_launcher.cpp.
namespace launcher {

// Brookesia's gesture threshold duration_short_ms for this board (main.cpp sets it): a day, so every swipe is short.
// Brookesia opens the recents screen only on a swipe up held longer, and goes home only on a shorter one.
constexpr int NO_RECENTS_SHORT_SWIPE_MS = 24 * 60 * 60 * 1000;

enum class GesturePhase : uint8_t { PRESS, PRESSING, RELEASE };

struct GestureCall {
    bool block = false;  // stop Brookesia's handlers for this event (lv_event_stop_processing)
    int page = 0;        // +1 the open folder's next page, -1 its previous one, 0 none
    bool short_swipe = false;  // mark the event a short swipe: Brookesia opens no recents screen and goes home on it
};

class GestureGate {
public:
    // on_launcher: no app on screen. from_bottom: the gesture began in Brookesia's bottom edge area. left, right: its
    // direction so far. in_folder: a folder is open.
    GestureCall on(GesturePhase phase, bool on_launcher, bool from_bottom, bool left, bool right, bool in_folder)
    {
        GestureCall call;
        if (phase == GesturePhase::PRESS) {
            // Brookesia's press handler only works the recents screen; the press only says where the gesture began.
            _from_app = !on_launcher;
            return call;
        }
        if (!on_launcher) {
            call.short_swipe = from_bottom;
            return call;
        }
        if (from_bottom) {
            // Brookesia never sees a bottom gesture that began here. For one that came home from an app, the rest of
            // its moves are kept from Brookesia too, but not its release, where Brookesia clears its own navigation
            // lock and hides its mask.
            call.block = (phase == GesturePhase::PRESSING) || !_from_app;
        }
        if ((phase == GesturePhase::RELEASE) && !_from_app && in_folder) {
            call.page = left ? 1 : (right ? -1 : 0);
        }
        return call;
    }

    bool from_app() const
    {
        return _from_app;
    }

private:
    bool _from_app = false;
};

} // namespace launcher
