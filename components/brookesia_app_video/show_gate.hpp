#pragma once

// What the player's display task does on one turn of its loop. Host tested (test/host/test_show_gate.cpp).
namespace esp_brookesia::apps::video {

enum class ShowTurn {
    PLAY,    // take the next decoded frame and send it to the panel
    PAUSED,  // paused by the viewer (the Video app): the pause icon once, then wait
    DARK,    // the screen is off (screen_idle): send nothing, not even the pause icon, and wait
};

// screen_off is display_brightness's screen off wish. It is only ever on for the launcher, Settings and the
// set or paused Timer, so of the video screens only the Timer's background video goes dark. While it does,
// the display task takes no frames: the decoders fill the frames they have and the reader the read slots,
// then all of them wait, so decoding, card reads and panel writes stop until the screen is on again. The
// panel keeps the last frame with its overlay, which shows again on wake, and the next frame follows it.
inline ShowTurn show_turn(bool screen_off, bool paused)
{
    if (screen_off) {
        return ShowTurn::DARK;
    }
    if (paused) {
        return ShowTurn::PAUSED;
    }
    return ShowTurn::PLAY;
}

} // namespace esp_brookesia::apps::video
