#include <cstdio>
#include <cstdlib>
#include <vector>
#include "player_memory.hpp"

using namespace esp_brookesia::apps::video;

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint16_t s_pool[480 * 24];

static void test_strip_takes_full_size_when_it_fits()
{
    std::vector<size_t> asked;
    int lines = -1;
    uint16_t *strip = alloc_strip([&](size_t bytes) {
        asked.push_back(bytes);
        return s_pool;
    }, 480, &lines);
    CHECK(strip == s_pool, "strip not returned");
    CHECK(lines == 24, "lines %d, want 24", lines);
    CHECK(asked.size() == 1 && asked[0] == 480 * 24 * 2, "asked %zu times", asked.size());
}

static void test_strip_falls_back_to_fewer_lines()
{
    std::vector<size_t> asked;
    int lines = -1;
    size_t largest_block = 480 * 9 * 2;
    uint16_t *strip = alloc_strip([&](size_t bytes) {
        asked.push_back(bytes);
        return (bytes <= largest_block) ? s_pool : nullptr;
    }, 480, &lines);
    CHECK(strip == s_pool, "strip not returned");
    CHECK(lines == 8, "lines %d, want 8", lines);
    CHECK(asked.size() == 4, "asked %zu times, want 24, 16, 12, 8", asked.size());
    CHECK(lines % 2 == 0, "odd line count %d breaks the even blit rows the panel needs", lines);
}

static void test_strip_fails_when_nothing_fits()
{
    int lines = -1;
    int calls = 0;
    uint16_t *strip = alloc_strip([&](size_t) {
        calls++;
        return (uint16_t *)nullptr;
    }, 480, &lines);
    CHECK(strip == nullptr, "strip returned with no memory");
    CHECK(lines == 0, "lines %d, want 0", lines);
    CHECK(calls == (int)(sizeof(STRIP_LINE_CHOICES) / sizeof(STRIP_LINE_CHOICES[0])), "calls %d", calls);
}

static void test_pause_band_rows()
{
    CHECK(pause_band_rows(480 * 24, 96) == 96, "24 line strip should draw the icon in one blit");
    CHECK(pause_band_rows(480 * 16, 96) == 80, "16 lines: %d", pause_band_rows(480 * 16, 96));
    CHECK(pause_band_rows(480 * 2, 96) == 10, "2 lines: %d", pause_band_rows(480 * 2, 96));
    for (int lines : STRIP_LINE_CHOICES) {
        int rows = pause_band_rows(480 * lines, 96);
        CHECK(rows >= 2 && rows % 2 == 0 && rows * 96 <= 480 * lines, "lines %d gives band %d", lines, rows);
    }
}

static void test_stack_prefers_psram_then_internal()
{
    std::vector<StackPlace> tried;
    StackPlace place = create_with_fallback([&](StackPlace where) {
        tried.push_back(where);
        return true;
    });
    CHECK(place == StackPlace::PSRAM, "first choice should be PSRAM");
    CHECK(tried.size() == 1, "tried %zu", tried.size());

    tried.clear();
    place = create_with_fallback([&](StackPlace where) {
        tried.push_back(where);
        return where == StackPlace::INTERNAL;
    });
    CHECK(place == StackPlace::INTERNAL, "should fall back to internal RAM");
    CHECK(tried.size() == 2 && tried[0] == StackPlace::PSRAM, "order wrong");

    place = create_with_fallback([&](StackPlace) {
        return false;
    });
    CHECK(place == StackPlace::NONE, "should report no stack");
}

static void test_decoders_fall_back_to_one()
{
    CHECK(start_decoders(2, [](int) {
        return true;
    }) == 2, "both decoders should start");
    CHECK(start_decoders(2, [](int id) {
        return id == 0;
    }) == 1, "second decoder failing should leave one");
    CHECK(start_decoders(2, [](int) {
        return false;
    }) == 0, "first decoder failing should leave none");
    int calls = 0;
    start_decoders(2, [&](int) {
        calls++;
        return false;
    });
    CHECK(calls == 1, "should stop at the first failure, called %d times", calls);
}

// A fake internal heap: `free` bytes, the strip comes out of it.
struct FakeHeap {
    size_t free;
    size_t held = 0;
    uint16_t *alloc(size_t bytes)
    {
        if (bytes > free) {
            return nullptr;
        }
        free -= bytes;
        held = bytes;
        return s_pool;
    }
    void release(uint16_t *)
    {
        free += held;
        held = 0;
    }
};

static uint16_t *strip_keeping(FakeHeap &heap, int *lines)
{
    return alloc_strip_keeping([&](size_t bytes) {
        return heap.alloc(bytes);
    }, [&](uint16_t *p) {
        heap.release(p);
    }, [&]() {
        return heap.free;
    }, 480, INTERNAL_RESERVE, lines);
}

static void test_strip_leaves_the_internal_reserve()
{
    // The board's numbers from the crash: 41 KB free after taking over the display.
    FakeHeap heap{41475};
    int lines = -1;
    CHECK(strip_keeping(heap, &lines) == s_pool, "strip not returned");
    CHECK(lines == 16, "lines %d, want 16 (24 would leave %u bytes)", lines, (unsigned)(41475 - 480 * 24 * 2));
    CHECK(heap.free >= INTERNAL_RESERVE, "only %zu bytes left", heap.free);

    FakeHeap roomy{80000};
    CHECK(strip_keeping(roomy, &lines) == s_pool && lines == 24, "with room the strip should be 24, got %d", lines);

    FakeHeap tight{12000};
    CHECK(strip_keeping(tight, &lines) == s_pool, "with no room for the reserve the player must still start");
    CHECK(lines == 12, "tight: lines %d, want the largest that fits (12)", lines);
}

static void test_display_task_prefers_internal()
{
    std::vector<StackPlace> tried;
    StackPlace place = create_internal_first([&](StackPlace where) {
        tried.push_back(where);
        return true;
    });
    CHECK(place == StackPlace::INTERNAL && tried.size() == 1, "internal first should take internal at once");
    tried.clear();
    place = create_internal_first([&](StackPlace where) {
        tried.push_back(where);
        return where == StackPlace::PSRAM;
    });
    CHECK(place == StackPlace::PSRAM && tried.size() == 2 && tried[0] == StackPlace::INTERNAL,
          "with no internal room it should fall back to PSRAM");
}

int main()
{
    test_strip_takes_full_size_when_it_fits();
    test_strip_falls_back_to_fewer_lines();
    test_strip_fails_when_nothing_fits();
    test_pause_band_rows();
    test_strip_leaves_the_internal_reserve();
    test_display_task_prefers_internal();
    test_stack_prefers_psram_then_internal();
    test_decoders_fall_back_to_one();
    if (s_failures != 0) {
        printf("%d player memory checks failed\n", s_failures);
        return EXIT_FAILURE;
    }
    printf("player memory checks passed\n");
    return EXIT_SUCCESS;
}
