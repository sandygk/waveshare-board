#include <cstdint>
#include <cstdio>
#include <map>
#include <vector>
#include "frame_pool.hpp"

using namespace esp_brookesia::apps::video;

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// The player's sizes on the board.
constexpr int SLOTS = 4;
constexpr int OUTS = 2;
constexpr size_t SLOT_BYTES = 128 * 1024;
constexpr size_t OUT_BYTES = 480 * 480 * 2;

// A first fit heap over addresses only (nothing is written), like the PSRAM heap: a block needs one free
// stretch of its own size, wherever the free bytes are.
class Heap {
public:
    explicit Heap(size_t size): _size(size) {}

    uintptr_t alloc(size_t bytes, size_t align = 4)
    {
        uintptr_t at = BASE;
        for (auto &used : _used) {
            uintptr_t start = (at + align - 1) / align * align;
            if (start + bytes <= used.first) {
                _used[start] = bytes;
                return start;
            }
            at = used.first + used.second;
        }
        uintptr_t start = (at + align - 1) / align * align;
        if (start + bytes <= BASE + _size) {
            _used[start] = bytes;
            return start;
        }
        return 0;
    }

    void free(uintptr_t addr)
    {
        if (addr != 0) {
            _used.erase(addr);
        }
    }

    size_t free_bytes() const
    {
        size_t used = 0;
        for (auto &u : _used) {
            used += u.second;
        }
        return _size - used;
    }

private:
    static constexpr uintptr_t BASE = 0x3c000000;
    size_t _size;
    std::map<uintptr_t, size_t> _used;
};

// The PSRAM a video start draws from, in the order of the board log of 2026-11-30: Aerials open, PSRAM
// free 2239332 before the first video, one video for about a second (its caption picture drawn while it
// played), home (Brookesia keeps a 480x480 RGB565 snapshot of the app for its recents screen, 460800
// bytes, and about 170 KB more stayed taken), then Aerials again (the clock picture redrawn) and the next
// start. It is a model of how blocks land, not of the board's exact heap.
struct Firmware {
    // The caption and clock pictures Aerials drew before the first video sit in front of the free part.
    Heap heap{2239332 + 161728 + 134960};
    uintptr_t caption = heap.alloc(161728);
    uintptr_t clock = heap.alloc(134960);
    std::vector<uintptr_t> background;

    // A picture is redrawn: the new block is allocated before the old one is freed.
    void redraw(uintptr_t &picture, size_t bytes)
    {
        uintptr_t old = picture;
        picture = heap.alloc(bytes);
        heap.free(old);
    }

    void caption_redraws()
    {
        redraw(caption, 161728);
    }

    void clock_redraws()
    {
        redraw(clock, 134960);
    }

    void aerials_goes_home()
    {
        background.push_back(heap.alloc(460800));
        background.push_back(heap.alloc(170080));
    }

    void aerials_closes()
    {
        for (uintptr_t b : background) {
            heap.free(b);
        }
        background.clear();
        heap.free(caption);
        heap.free(clock);
        caption = 0;
        clock = 0;
    }
};

// The old player: every buffer allocated when a video starts and freed when it stops.
struct PerOpenPlayer {
    Heap &heap;
    std::vector<uintptr_t> buffers;

    bool start()
    {
        for (int i = 0; i < SLOTS; i++) {
            buffers.push_back(heap.alloc(SLOT_BYTES, 16));
            if (buffers.back() == 0) {
                stop();
                return false;
            }
        }
        for (int i = 0; i < OUTS; i++) {
            buffers.push_back(heap.alloc(OUT_BYTES, 64));
            if (buffers.back() == 0) {
                stop();
                return false;
            }
        }
        return true;
    }

    void stop()
    {
        for (uintptr_t b : buffers) {
            heap.free(b);
        }
        buffers.clear();
    }
};

struct PooledPlayer {
    Heap &heap;
    FramePool<SLOTS, OUTS> &pool;
    int allocations = 0;

    bool reserve()
    {
        return pool.reserve([&](size_t bytes, size_t align) {
            allocations++;
            return (void *)heap.alloc(bytes, align);
        }, SLOT_BYTES, OUT_BYTES);
    }

    bool start()
    {
        return reserve() && pool.acquire();
    }

    void stop()
    {
        pool.release();
    }
};

static void test_old_player_fails_after_aerials_was_in_the_background()
{
    Firmware fw;
    PerOpenPlayer player{fw.heap};
    CHECK(player.start(), "the first video did not start");
    fw.caption_redraws();
    player.stop();
    fw.aerials_goes_home();
    fw.clock_redraws();
    CHECK(fw.heap.free_bytes() > SLOTS * SLOT_BYTES + OUTS * OUT_BYTES, "free %zu, the case needs enough bytes in total",
          fw.heap.free_bytes());
    CHECK(!player.start(), "the old per open allocation should fail here, as on the board, with %zu bytes free",
          fw.heap.free_bytes());
}

static void test_pool_starts_in_the_same_case()
{
    Firmware fw;
    FramePool<SLOTS, OUTS> pool;
    PooledPlayer player{fw.heap, pool};
    CHECK(player.reserve(), "reserving at boot failed");
    CHECK(player.start(), "the first video did not start");
    fw.caption_redraws();
    player.stop();
    fw.aerials_goes_home();
    fw.clock_redraws();
    CHECK(player.start(), "the second video did not start");
    CHECK(player.allocations == SLOTS + OUTS, "%d allocations, want only the %d at boot", player.allocations,
          SLOTS + OUTS);
}

static void test_pool_hands_out_the_same_buffers_for_many_videos()
{
    Firmware fw;
    FramePool<SLOTS, OUTS> pool;
    PooledPlayer player{fw.heap, pool};
    CHECK(player.reserve(), "reserving at boot failed");
    uint8_t *slots[SLOTS];
    uint16_t *outs[OUTS];
    for (int i = 0; i < SLOTS; i++) {
        slots[i] = pool.slot(i);
    }
    for (int i = 0; i < OUTS; i++) {
        outs[i] = pool.out(i);
    }
    int failed = 0;
    int moved = 0;
    for (int cycle = 0; cycle < 500; cycle++) {
        // Some videos stop within a second of starting, others play through several picture redraws; then
        // home and back, and every few rounds Aerials closes.
        for (int video = 0; video < 3; video++) {
            if (!player.start()) {
                failed++;
                continue;
            }
            for (int r = 0; r < (cycle + video) % 4; r++) {
                fw.caption_redraws();
                fw.clock_redraws();
            }
            for (int i = 0; i < SLOTS; i++) {
                moved += (pool.slot(i) != slots[i]);
            }
            for (int i = 0; i < OUTS; i++) {
                moved += (pool.out(i) != outs[i]);
            }
            player.stop();
        }
        if (fw.background.empty()) {
            fw.aerials_goes_home();
        }
        fw.clock_redraws();
        if (cycle % 5 == 4) {
            fw.aerials_closes();
        }
    }
    CHECK(failed == 0, "%d of 1500 starts failed", failed);
    CHECK(moved == 0, "buffers moved %d times", moved);
    CHECK(player.allocations == SLOTS + OUTS, "%d allocations, want %d", player.allocations, SLOTS + OUTS);
}

static void test_a_stuck_player_keeps_the_buffers()
{
    Heap heap(4 * 1024 * 1024);
    FramePool<SLOTS, OUTS> pool;
    PooledPlayer player{heap, pool};
    CHECK(player.start(), "first start failed");
    CHECK(!pool.acquire(), "a second player got the buffers while the first one still holds them");
    pool.release();
    CHECK(pool.acquire(), "the buffers did not come back after release");
}

static void test_reserve_retries_only_what_is_missing()
{
    FramePool<SLOTS, OUTS> pool;
    std::vector<size_t> asked;
    int budget = 5;
    static uint8_t block[16];
    auto alloc = [&](size_t bytes, size_t) -> void * {
        asked.push_back(bytes);
        return (budget-- > 0) ? block : nullptr;
    };
    CHECK(!pool.reserve(alloc, SLOT_BYTES, OUT_BYTES), "reserve passed with one buffer missing");
    CHECK(!pool.acquire(), "acquire passed with one buffer missing");
    asked.clear();
    budget = 1;
    CHECK(pool.reserve(alloc, SLOT_BYTES, OUT_BYTES), "the retry did not finish the reserve");
    CHECK(asked.size() == 1 && asked[0] == OUT_BYTES, "the retry asked %zu times", asked.size());
    asked.clear();
    CHECK(pool.reserve(alloc, SLOT_BYTES, OUT_BYTES) && asked.empty(), "a full pool allocated again");
    CHECK(pool.total_bytes() == SLOTS * SLOT_BYTES + OUTS * OUT_BYTES, "total %zu", pool.total_bytes());
}

int main()
{
    test_old_player_fails_after_aerials_was_in_the_background();
    test_pool_starts_in_the_same_case();
    test_pool_hands_out_the_same_buffers_for_many_videos();
    test_a_stuck_player_keeps_the_buffers();
    test_reserve_retries_only_what_is_missing();
    if (s_failures) {
        printf("%d frame pool checks failed\n", s_failures);
        return 1;
    }
    printf("all frame pool checks passed\n");
    return 0;
}
