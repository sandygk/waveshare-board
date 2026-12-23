// The Cameras app's order with a board.local that sets it (camera_override_board.txt: CAMERA_ORDER=5,2 and
// CAMERA_HIDE=3 7, made into camera_config.h by the build's own cmake/board_local.cmake). cam_view.hpp must follow
// it: the listed channels first, the rest in number order, the hidden ones never, and channel 1 shown like any
// other. test_cameras covers the built in order (no board.local).
#include <cstdio>
#include "cam_view.hpp"

using namespace cameras;

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

int main()
{
    const int want[] = {5, 2, 1, 4, 6, 8};
    CHECK(ORDER_COUNT == 6, "%d cameras in the list, want 6 (8 less two hidden)", ORDER_COUNT);
    for (int i = 0; (i < 6) && (i < ORDER_COUNT); i++) {
        CHECK(CHANNEL_ORDER[i] == want[i], "place %d is channel %d, want %d", i, CHANNEL_ORDER[i], want[i]);
        CHECK(next_channel(want[i], 1) == want[(i + 1) % 6], "next after %d", want[i]);
        CHECK(next_channel(want[(i + 1) % 6], -1) == want[i], "prev before %d", want[(i + 1) % 6]);
    }
    CHECK(listed(1) && order_index(1) == 2, "channel 1 is listed when board.local does not hide it");
    CHECK(!listed(3) && !listed(7), "hidden channels 3 and 7 are not listed");

    ChannelSet c;
    CHECK(c.count_shown() == 6, "six shown with every camera online");
    CHECK(c.online(3) && !c.shown(3), "a hidden camera online is still not shown");
    CHECK(c.settle(CHANNEL_ORDER[0]) == 5, "opens on the first in CAMERA_ORDER");
    CHECK(c.settle(3) == 5 && c.settle(7) == 5, "a remembered hidden channel settles on the first");
    CHECK(c.step(8, 1) == 5 && c.step(5, -1) == 8, "wraps from the last to the first and back");
    c.set_online(1, false);
    CHECK(c.step(2, 1) == 4, "an offline camera is skipped");
    for (int start : want) {
        int ch = start;
        for (int k = 0; k < 20; k++) {
            ch = c.step(ch, (k % 3 == 0) ? -1 : 1);
            CHECK((ch != 3) && (ch != 7), "stepping from %d reached hidden channel %d", start, ch);
        }
    }
    if (s_failures) {
        printf("%d check(s) failed\n", s_failures);
        return 1;
    }
    printf("ok   camera order from board.local: CAMERA_ORDER first, the rest in number order, CAMERA_HIDE never\n");
    return 0;
}
