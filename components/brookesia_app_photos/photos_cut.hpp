#pragma once

namespace esp_brookesia::apps::photos {

// The two full screen photo layers and the switch between them. The front layer is on screen; the back one
// is hidden and holds the next photo once it is decoded ahead. The next photo, on the 30 second advance or
// on next or previous, replaces the one on screen in one step: a plain cut, no fade. The title changes in
// the same step. Host tested (test/host/test_photos.cpp).
struct Layers {
    int front = -1;  // -1 before the first photo
    bool visible[2] = {false, false};
};

inline int back_layer(const Layers &l)
{
    return (l.front == 0) ? 1 : 0;
}

// Layer i, holding the new photo, becomes the front and shows at full opacity; the other hides. Nothing is
// in between: the screen goes from the old photo to the new one in this one call.
inline Layers cut_to(Layers l, int i)
{
    l.front = i;
    l.visible[i] = true;
    l.visible[1 - i] = false;
    return l;
}

// Both hidden (a message shows, or the app stops). The layers keep the photos they hold.
inline Layers hide_all(Layers l)
{
    l.front = -1;
    l.visible[0] = false;
    l.visible[1] = false;
    return l;
}

} // namespace esp_brookesia::apps::photos
