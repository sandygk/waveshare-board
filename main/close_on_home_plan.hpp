#pragma once

#include <vector>

// Which open apps close_on_home closes, from what Brookesia shows. Apps never wait in the background:
// going home pauses the app on screen, and it is closed right after, so opening it again starts it fresh.
// There is no recents screen (launcher_gesture.hpp), so home is the only way an app leaves the screen.
struct CloseOnHomePlan {
    std::vector<int> close;   // app ids to close
};

// running: the ids of the apps Brookesia has open; active: the app on screen (-1 for none). An app left
// the screen when it is open but not on screen.
inline CloseOnHomePlan plan_close_on_home(const std::vector<int> &running, int active)
{
    CloseOnHomePlan plan;
    for (int id : running) {
        if (id != active) {
            plan.close.push_back(id);
        }
    }
    return plan;
}
