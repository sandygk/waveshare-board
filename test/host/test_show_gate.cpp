#include <cstdint>
#include <cstdio>
#include "screen_idle_logic.hpp"
#include "show_gate.hpp"

using esp_brookesia::apps::video::show_turn;
using esp_brookesia::apps::video::ShowTurn;
using screen_idle::IdleScreen;
using screen_idle::Screen;

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void test_turns()
{
    CHECK(show_turn(false, false) == ShowTurn::PLAY, "screen on, not paused: play");
    CHECK(show_turn(false, true) == ShowTurn::PAUSED, "screen on, paused: the pause icon");
    CHECK(show_turn(true, false) == ShowTurn::DARK, "screen off: dark, no frames");
    CHECK(show_turn(true, true) == ShowTurn::DARK, "screen off while paused: dark, not even the pause icon");
}

// A model of the player's pipeline as video_player.cpp builds it: a reader that fills SLOT_COUNT read slots,
// DECODERS decoders with one output frame each and a one frame queue to the display task, which takes
// one decoded frame per turn when its turn is PLAY. Each step every stage does at most one thing.
struct Pipeline {
    static constexpr int SLOT_COUNT = 4;
    static constexpr int DECODERS = 2;

    int free_slots = SLOT_COUNT;
    int read_slots = 0;     // read, waiting for a decoder
    int free_outs = DECODERS;
    int decoded = 0;        // decoded, waiting for the display task
    uint32_t next_read = 0;
    uint32_t next_shown = 0;
    int reads = 0;
    int decodes = 0;
    int sends = 0;          // frames sent to the panel
    int icons = 0;          // pause icons sent to the panel
    bool icon_drawn = false;

    void step(ShowTurn turn)
    {
        if (turn == ShowTurn::PLAY) {
            icon_drawn = false;
            if (decoded > 0) {
                decoded--;
                free_outs++;
                next_shown++;
                sends++;
            }
        } else if (turn == ShowTurn::PAUSED) {
            if (!icon_drawn) {
                icons++;
                icon_drawn = true;
            }
        }
        if ((read_slots > 0) && (free_outs > 0)) {
            read_slots--;
            free_slots++;
            free_outs--;
            decoded++;
            decodes++;
        }
        if (free_slots > 0) {
            free_slots--;
            read_slots++;
            next_read++;
            reads++;
        }
    }
};

// The Timer's background video while its screen goes off and on: no frame goes out while it is off, the
// decoders and the reader stop once their few buffers are full, and on wake the video goes on from the
// next frame (no rewind, no skipped frame).
static void test_timer_video_holds_while_the_screen_is_off()
{
    IdleScreen idle(1000);
    uint32_t t = 0;
    idle.start(Screen::TIMER_STOPPED, t);
    Pipeline pl;
    for (int i = 0; i < 50; i++, t += 10) {
        idle.update(Screen::TIMER_STOPPED, t);
        pl.step(show_turn(idle.off(), false));
    }
    CHECK(!idle.off(), "setup: the screen is still on");
    CHECK(pl.sends > 0, "setup: frames should go out while the screen is on");

    for (; !idle.off(); t += 10) {
        idle.update(Screen::TIMER_STOPPED, t);
        pl.step(show_turn(idle.off(), false));
    }
    int sends_at_off = pl.sends;
    uint32_t shown_at_off = pl.next_shown;
    int decodes_at_off = pl.decodes;
    int reads_at_off = pl.reads;
    for (int i = 0; i < 1000; i++, t += 10) {
        idle.update(Screen::TIMER_STOPPED, t);
        pl.step(show_turn(idle.off(), false));
    }
    CHECK(idle.off(), "the screen should stay off with no input");
    CHECK(pl.sends == sends_at_off, "%d frame(s) went to the panel while the screen was off", pl.sends - sends_at_off);
    CHECK(pl.icons == 0, "a pause icon went to the panel while the screen was off");
    CHECK(pl.decodes - decodes_at_off <= Pipeline::DECODERS, "%d decodes while off, more than the %d output frames",
          pl.decodes - decodes_at_off, Pipeline::DECODERS);
    CHECK(pl.reads - reads_at_off <= Pipeline::SLOT_COUNT, "%d reads while off, more than the %d slots",
          pl.reads - reads_at_off, Pipeline::SLOT_COUNT);
    int decodes_settled = pl.decodes;
    int reads_settled = pl.reads;
    for (int i = 0; i < 1000; i++, t += 10) {
        idle.update(Screen::TIMER_STOPPED, t);
        pl.step(show_turn(idle.off(), false));
    }
    CHECK(pl.decodes == decodes_settled, "decoding goes on while the screen is off");
    CHECK(pl.reads == reads_settled, "reading goes on while the screen is off");

    // The waking touch: the screen is on again and the next frame follows the one the panel kept.
    idle.touch(true, t);
    CHECK(!idle.off(), "the touch should turn the screen on");
    pl.step(show_turn(idle.off(), false));
    CHECK(pl.sends == sends_at_off + 1, "the first turn after the wake should send a frame at once");
    CHECK(pl.next_shown == shown_at_off + 1, "the video should go on from the next frame, it went to %u after %u",
          (unsigned)pl.next_shown, (unsigned)shown_at_off);
    for (int i = 0; i < 20; i++) {
        pl.step(show_turn(idle.off(), false));
    }
    CHECK(pl.sends == sends_at_off + 21, "frames should keep going out after the wake (%d)", pl.sends - sends_at_off);
}

// Aerials and Video are never quiet screens, so their videos never go dark whatever the time.
static void test_other_videos_never_go_dark()
{
    IdleScreen idle(1000);
    uint32_t t = 0;
    idle.start(Screen::OTHER, t);
    Pipeline pl;
    for (int i = 0; i < 2000; i++, t += 10) {
        idle.update(Screen::OTHER, t);
        CHECK(show_turn(idle.off(), false) == ShowTurn::PLAY, "Aerials or Video went dark at %u ms", (unsigned)t);
        pl.step(show_turn(idle.off(), false));
    }
    CHECK(pl.sends > 1900, "only %d frames went out in Aerials or Video", pl.sends);
}

// The running Timer keeps its video going, and a Timer that starts running while dark (it cannot without
// a wake, but the screen comes on at once anyway) plays again.
static void test_busy_timer_plays()
{
    IdleScreen idle(1000);
    uint32_t t = 0;
    idle.start(Screen::TIMER_STOPPED, t);
    for (; !idle.off(); t += 10) {
        idle.update(Screen::TIMER_STOPPED, t);
    }
    CHECK(show_turn(idle.off(), false) == ShowTurn::DARK, "setup: dark");
    idle.update(Screen::TIMER_BUSY, t);
    CHECK(show_turn(idle.off(), false) == ShowTurn::PLAY, "the running Timer must play its video");
}

int main()
{
    test_turns();
    test_timer_video_holds_while_the_screen_is_off();
    test_other_videos_never_go_dark();
    test_busy_timer_plays();
    if (s_failures != 0) {
        printf("test_show_gate: %d failure(s)\n", s_failures);
        return 1;
    }
    printf("test_show_gate: all passed\n");
    return 0;
}
