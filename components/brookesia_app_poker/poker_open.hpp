#pragma once

// How Poker opens without a plain green frame: the panel keeps the screen before it (the launcher) while
// LVGL's flushes are off, the whole table is made and the screen rendered into a spare frame, and that frame
// goes to the panel in one step. Only when the render or the send fails does LVGL get the panel back to draw the
// screen itself (all of it, the table ready by then). Host tested (test_poker).
namespace poker {

template <typename Ops>
bool first_frame(Ops &ops, bool held)
{
    if (!held) {
        return false;  // LVGL draws as usual
    }
    bool ok = ops.render_into_spare() && ops.send_spare();
    if (!ok) {
        ops.release_panel();
    }
    return ok;
}

} // namespace poker
