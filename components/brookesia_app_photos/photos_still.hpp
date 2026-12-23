#pragma once

// A photo change reaches the panel in one step. LVGL on its own redraws the whole screen in its 50 row strips
// and sends each strip as soon as it is drawn, so a new photo showed from top to bottom over about 100 ms. So
// the change (the cut, the title, what shows) is made with LVGL's dirty areas held, so nothing is queued for
// its strips; the whole screen is rendered into the decode frame the old photo leaves free (that frame then
// holds no photo); and that frame goes to the panel at once through the video player's display path
// (player_show_still, still_frame.hpp). When the render or the send fails, the whole screen is marked dirty
// and LVGL draws it as before. Host tested (test/host/test_photos.cpp).
namespace esp_brookesia::apps::photos {

template <typename Ops>
bool change_in_one_step(Ops &ops)
{
    ops.hold_redraws(true);
    ops.change();
    bool ok = ops.render_into_spare();
    ok = ok && ops.send_spare();
    ops.hold_redraws(false);
    if (!ok) {
        ops.redraw_all();
    }
    return ok;
}

} // namespace esp_brookesia::apps::photos
