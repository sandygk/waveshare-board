#include <cstdio>
#include <cstdlib>
#include <deque>
#include <vector>
#include <cstring>
#include "lcd_flush_bounce.hpp"
#include "lcd_flush_copy.hpp"
#include "lcd_flush_frame.hpp"
#include "lcd_flush_redraw.hpp"
#include "lcd_flush_split.hpp"
#include "lcd_io_recover.hpp"

using namespace lcd_flush;

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

constexpr int W = 480;
constexpr int BPP = 2;
constexpr int BAND = 50;
constexpr int NO_MEM = 0x101;
constexpr size_t LARGEST_BEFORE_PLAY = 32768 + 2047;

struct Panel {
    size_t largest_block;
    std::vector<int> drawn;
    std::vector<size_t> sizes;
    Panel(size_t largest) : largest_block(largest), drawn(480, 0) {}

    int draw(int y, int rows)
    {
        size_t bytes = (size_t)W * BPP * rows;
        sizes.push_back(bytes);
        if (bytes > largest_block) {
            return NO_MEM;
        }
        for (int r = y; r < y + rows; r++) {
            drawn[r]++;
        }
        return 0;
    }
};

static void test_one_call_band_fails_when_ram_is_tight()
{
    Panel panel(LARGEST_BEFORE_PLAY);
    int err = panel.draw(0, BAND);
    CHECK(err == NO_MEM, "a 48000 byte band should not fit a %zu byte block", LARGEST_BEFORE_PLAY);
    CHECK(panel.drawn[0] == 0, "rows of the failed band must stay undrawn");
}

static void test_chunks_draw_every_row_once_when_ram_is_tight()
{
    Panel panel(LARGEST_BEFORE_PLAY);
    int waits = 0;
    ChunkResult r = draw_in_chunks(100, 100 + BAND, W, BPP, MAX_CHUNK_BYTES, [&](int y, int rows) {
        return panel.draw(y, rows);
    }, [&]() {
        waits++;
    });
    CHECK(r.error == 0, "error %d", r.error);
    CHECK(r.rows_lost == 0, "lost %d rows", r.rows_lost);
    CHECK(waits == 0, "should not need to wait, waited %d", waits);
    for (int y = 100; y < 100 + BAND; y++) {
        CHECK(panel.drawn[y] == 1, "row %d drawn %d times", y, panel.drawn[y]);
    }
    CHECK(panel.drawn[99] == 0 && panel.drawn[150] == 0, "drew outside the area");
    for (size_t s : panel.sizes) {
        CHECK(s <= MAX_CHUNK_BYTES, "chunk of %zu bytes is over the limit", s);
    }
}

static void test_chunks_shrink_when_only_small_blocks_are_free()
{
    Panel panel((size_t)W * BPP * 5);
    ChunkResult r = draw_in_chunks(0, BAND, W, BPP, MAX_CHUNK_BYTES, [&](int y, int rows) {
        return panel.draw(y, rows);
    }, []() {});
    CHECK(r.error == 0 && r.rows_lost == 0, "error %d, lost %d", r.error, r.rows_lost);
    for (int y = 0; y < BAND; y++) {
        CHECK(panel.drawn[y] == 1, "row %d drawn %d times", y, panel.drawn[y]);
    }
    for (size_t i = 0; i < panel.sizes.size(); i++) {
        int rows = (int)(panel.sizes[i] / (W * BPP));
        CHECK(rows % 2 == 0, "chunk %zu has odd rows %d", i, rows);
    }
}

static void test_waits_then_draws_when_ram_comes_back()
{
    Panel panel(0);
    int waits = 0;
    ChunkResult r = draw_in_chunks(0, 4, W, BPP, MAX_CHUNK_BYTES, [&](int y, int rows) {
        return panel.draw(y, rows);
    }, [&]() {
        if (++waits == 3) {
            panel.largest_block = LARGEST_BEFORE_PLAY;
        }
    });
    CHECK(r.error == 0 && r.rows_lost == 0, "error %d, lost %d", r.error, r.rows_lost);
    CHECK(waits == 3, "waited %d times, want 3", waits);
    for (int y = 0; y < 4; y++) {
        CHECK(panel.drawn[y] == 1, "row %d drawn %d times", y, panel.drawn[y]);
    }
}

static void test_gives_up_on_rows_but_finishes_the_area()
{
    Panel panel(0);
    int waits = 0;
    ChunkResult r = draw_in_chunks(0, 6, W, BPP, MAX_CHUNK_BYTES, [&](int y, int rows) {
        return panel.draw(y, rows);
    }, [&]() {
        waits++;
    });
    CHECK(r.error == NO_MEM, "error %d, want NO_MEM", r.error);
    CHECK(r.rows_lost == 6, "lost %d rows, want 6", r.rows_lost);
    CHECK(waits == 3 * MIN_ROW_RETRIES, "waited %d times, want %d", waits, 3 * MIN_ROW_RETRIES);
}

static void test_chunk_rows()
{
    CHECK(chunk_rows(480, 2, MAX_CHUNK_BYTES) == 16, "full width rows %d, want 16", chunk_rows(480, 2, MAX_CHUNK_BYTES));
    CHECK(chunk_rows(100, 2, 1000) == 4, "rows %d, want 4", chunk_rows(100, 2, 1000));
    CHECK(chunk_rows(480, 2, 100) == MIN_ROWS, "tiny budget should still send %d rows", MIN_ROWS);
    CHECK(chunk_rows(0, 2, 100) == MIN_ROWS, "zero width should not divide by zero");
}

// The per frame timing line: strips add up, the end is the last transfer's, and the bus time is 20 bytes a us.
static void test_frame_line()
{
    // A whole screen is 23.04 ms of pixels at 40 MHz QSPI, 11.52 ms at 80 MHz.
    double whole = 23.04 * 40000000.0 / (double)QSPI_HZ;
    CHECK(bus_ms(460800) > whole - 0.01 && bus_ms(460800) < whole + 0.01, "a whole screen is %.2f ms of pixels at %u MHz "
          "QSPI (%.2f)", whole, (unsigned)(QSPI_HZ / 1000000), bus_ms(460800));
    FrameStats f;
    CHECK(!f.open, "no frame before its first strip");
    for (int i = 0; i < 10; i++) {
        uint32_t t0 = 1000000u + (uint32_t)i * 2400u;
        f.strip(t0, t0 + 300u, 48, 48 * ROW_BYTES, 100u + (uint32_t)i, i == 3, (i == 3) ? 250u : 0u);
    }
    CHECK(f.open && f.strips == 10 && f.rows == 480 && f.bytes == 460800 && f.calls_us == 3000 && f.paint_us == 250,
          "ten 48 row strips: %d strips, %d rows, %zu bytes, %u us in the calls, %u us painting", f.strips, f.rows,
          f.bytes, f.calls_us, f.paint_us);
    CHECK(f.start_us == 1000000u && f.last_done == 109u && f.panel, "starts at the first strip, ends with the last's "
          "transfer, and knows the panel was on it");
    char line[256];
    format_frame(line, sizeof(line), f, true, 1000000u + 24500u, "control panel");
    char want[256];
    snprintf(want, sizeof(want), "Frame (control panel): 10 strips, 480 rows, 460800 bytes, 24.5 ms first flush start "
             "to last flush end, 3.0 ms in the draw calls, 0.2 ms painting the panel, %.1f ms of pixels on the bus at "
             "%u MHz", whole, (unsigned)(QSPI_HZ / 1000000));
    CHECK(strcmp(line, want) == 0, "line: %s", line);
    format_frame(line, sizeof(line), f, false, 0, "LVGL");
    CHECK(strstr(line, "end not seen") != nullptr, "without the end: %s", line);
    // The microsecond clock's low 32 bits wrap after 71 minutes; the span stays right across it.
    FrameStats w;
    w.strip(0xFFFFF000u, 0xFFFFF100u, 2, 2 * ROW_BYTES, 1u, false);
    format_frame(line, sizeof(line), w, true, 0x00000F00u, "LVGL");
    CHECK(strstr(line, "7.9 ms first flush start") != nullptr, "across the wrap: %s", line);
    // A new frame starts clean after one closed.
    f.open = false;
    f.strip(5000u, 5100u, 16, 16 * ROW_BYTES, 7u, false);
    CHECK(f.strips == 1 && f.rows == 16 && !f.panel && f.start_us == 5000u && f.paint_us == 0,
          "the next frame starts from nothing");
}


// ---------- the bounce buffers ----------

// esp_lcd's SPI IO as the bounce buffers see it: a draw call first waits for the transfer queued before it (its
// address commands recycle every queued transfer), then queues its own, which reads its buffer until the next call.
struct BusModel {
    const uint8_t *on_bus = nullptr;
    std::vector<int> drawn = std::vector<int>(480, 0);
    int copies_into_busy = 0;
    int calls = 0;
    int fail_at_call = -1;

    void copy(uint8_t *buf, int y, int n)
    {
        if (buf == on_bus) {
            copies_into_busy++;
        }
        // The part's rows, so a draw can check it got them.
        memset(buf, (uint8_t)y, (size_t)n * W * BPP);
    }

    int draw(uint8_t *buf, int y, int n)
    {
        on_bus = nullptr;  // the transfer before has ended
        if (calls++ == fail_at_call) {
            return NO_MEM;  // nothing queued
        }
        CHECK(buf[0] == (uint8_t)y, "part at row %d sent the rows copied for row %d", y, buf[0]);
        for (int r = y; r < y + n; r++) {
            drawn[r]++;
        }
        on_bus = buf;
        return 0;
    }
};

static uint8_t s_buf_a[BOUNCE_BYTES];
static uint8_t s_buf_b[BOUNCE_BYTES];

static BounceResult bounce(BusModel &bus, uint8_t *const bufs[2], int &next, int y0, int y1, int width)
{
    return send_bounced(y0, y1, bounce_rows(width, BPP, BOUNCE_BYTES), bufs, next,
    [&](uint8_t *buf, int y, int n) {
        bus.copy(buf, y, n);
    }, [&](uint8_t *buf, int y, int n) {
        return bus.draw(buf, y, n);
    });
}

// The display's speed settings (display_tuning.hpp): a clock the S3's SPI can make (80 MHz divided by a whole
// number), the frame line's bus time from that same clock, and draw strips the BSP's rounder can use (even rows).
static void test_display_tuning()
{
    namespace dt = display_tuning;
    CHECK((dt::QSPI_HZ > 0) && (dt::QSPI_HZ <= dt::APB_SPI_SOURCE_HZ) && (dt::APB_SPI_SOURCE_HZ % dt::QSPI_HZ == 0),
          "the QSPI clock %u is 80 MHz divided by a whole number", (unsigned)dt::QSPI_HZ);
    CHECK(lcd_flush::QSPI_HZ == dt::QSPI_HZ, "the frame line's bus time uses the clock the display runs at");
    // 80 MHz showed broken pixels on the glass (Sandy, Dec 6), so the display stays at 40 MHz.
    CHECK((dt::QSPI_HZ == 40000000) && (bus_ms(460800) > 23.0), "the display runs at 40 MHz: a whole screen is %.2f ms "
          "on the bus", bus_ms(460800));
    CHECK((dt::DRAW_ROWS >= dt::BSP_DRAW_ROWS) && (dt::DRAW_ROWS <= 480) && (dt::DRAW_ROWS % 2 == 0),
          "LVGL's draw strips are %d rows: at least the BSP's %d, even, at most the screen", dt::DRAW_ROWS, dt::BSP_DRAW_ROWS);
    CHECK(dt::draw_strip_bytes(dt::BSP_DRAW_ROWS) == 48000, "a 50 row strip is 48000 bytes (%zu)", dt::draw_strip_bytes(50));
}

static void test_bounce_rows()
{
    CHECK(bounce_rows(480, 2, BOUNCE_BYTES) == 10, "full width: %d rows, want 10", bounce_rows(480, 2, BOUNCE_BYTES));
    CHECK(BOUNCE_BYTES == 19200 / 2, "one buffer is 9600 bytes (two are 19200)");
    CHECK(bounce_rows(100, 2, BOUNCE_BYTES) == 48, "a 100 px area: %d rows, want 48", bounce_rows(100, 2, BOUNCE_BYTES));
    CHECK(bounce_rows(476, 2, BOUNCE_BYTES) % 2 == 0, "always whole row pairs (the CO5300's areas)");
    CHECK(bounce_rows(0, 2, BOUNCE_BYTES) == 0 && bounce_rows(480, 2, 1000) == 0,
          "0 when not even two rows fit (the caller sends another way)");
}

// LVGL's 50 row strips, the control panel's 20 row strip and a narrow area one after another: every row once, in
// whole row pairs, and never copied into the buffer the bus is still reading.
static void test_bounce_sends_every_row_and_never_overwrites_the_bus()
{
    BusModel bus;
    uint8_t *bufs[2] = {s_buf_a, s_buf_b};
    int next = 0;
    BounceResult r = bounce(bus, bufs, next, 0, 50, W);
    CHECK(r.error == 0 && r.rows_sent == 50 && r.calls == 5, "a 50 row strip: error %d, %d rows in %d calls (want 5)",
          r.error, r.rows_sent, r.calls);
    r = bounce(bus, bufs, next, 50, 70, W);
    CHECK(r.error == 0 && r.calls == 2, "a 20 row strip goes in 2 calls (%d)", r.calls);
    r = bounce(bus, bufs, next, 70, 76, W);
    CHECK(r.error == 0 && r.calls == 1, "6 rows in one call (%d)", r.calls);
    for (int i = 0; i < 40; i++) {
        bounce(bus, bufs, next, 76 + i * 2, 78 + i * 2, W);
    }
    r = bounce(bus, bufs, next, 156, 480, W);
    CHECK(r.error == 0 && r.rows_sent == 324, "the rest: %d rows", r.rows_sent);
    CHECK(bus.copies_into_busy == 0, "%d copies went into the buffer still on the bus", bus.copies_into_busy);
    for (int y = 0; y < 480; y++) {
        CHECK(bus.drawn[y] == 1, "row %d drawn %d times", y, bus.drawn[y]);
    }
    // The model catches the overwrite one buffer would make (each part copied while the last is still sent).
    BusModel one;
    uint8_t *same[2] = {s_buf_a, s_buf_a};
    int n = 0;
    bounce(one, same, n, 0, 50, W);
    CHECK(one.copies_into_busy == 4, "one buffer: %d of 5 copies over the bus's rows, want 4", one.copies_into_busy);
}

// A failed draw stops the area at once (no retry loop holding the LVGL task) and keeps the next turn on the buffer
// that failed, which is not on the bus.
static void test_bounce_stops_at_a_failed_draw()
{
    BusModel bus;
    uint8_t *bufs[2] = {s_buf_a, s_buf_b};
    int next = 0;
    bus.fail_at_call = 2;
    BounceResult r = bounce(bus, bufs, next, 0, 50, W);
    CHECK(r.error == NO_MEM && r.calls == 3 && r.rows_sent == 20, "error %d after %d calls, %d rows sent", r.error,
          r.calls, r.rows_sent);
    CHECK(bus.drawn[19] == 1 && bus.drawn[20] == 0 && bus.drawn[49] == 0, "the rows before the failure went, none after");
    bus.on_bus = s_buf_b;  // part 2 (buffer b) may still be on the bus
    CHECK(bufs[next] == s_buf_a, "the next part goes into the buffer that failed, not the one on the bus");
    r = bounce(bus, bufs, next, 20, 50, W);
    CHECK(r.error == 0 && bus.copies_into_busy == 0, "the redraw after it: error %d, %d copies over the bus", r.error,
          bus.copies_into_busy);
}

// ---------- a failed transfer (lcd_io_recover.hpp) ----------

constexpr int INVALID_STATE = 0x103;
constexpr uint32_t TX_FAIL = 1u << 31;
constexpr uint32_t RX_FAIL = 1u << 30;
constexpr int BLOCKED_FOREVER = -2;

// esp_lcd_panel_io_spi.c's recycle loop (panel_io_spi_tx_param and panel_io_spi_tx_color in ESP-IDF 5.5.6) over
// spi_master's result queue, with or without lcd_io.cpp's wrap of spi_device_get_trans_result.
struct IdfIoModel {
    std::deque<uint32_t> done;  // transfers back from the bus, with their flags
    int inflight = 0;           // esp_lcd's num_trans_inflight
    bool wrapped = false;
    int failed = 0;

    // spi_device_get_trans_result: ESP_ERR_INVALID_STATE for a transfer flagged as failed (spi_master.c).
    int get_result(void)
    {
        uint32_t flags = done.front();
        done.pop_front();
        int ret = (flags & (TX_FAIL | RX_FAIL)) ? INVALID_STATE : 0;
        if (wrapped) {
            bool f = false;
            ret = lcd_io::keep_result(ret, &flags, TX_FAIL | RX_FAIL, INVALID_STATE, &f);
            failed += f ? 1 : 0;
        }
        return ret;
    }

    // for (i < num_trans_inflight) { ret = get_trans_result(portMAX_DELAY); if (ret) goto err; num_trans_inflight--; }
    int recycle(void)
    {
        int n = inflight;
        for (int i = 0; i < n; i++) {
            if (done.empty()) {
                return BLOCKED_FOREVER;  // portMAX_DELAY on a queue nothing will fill
            }
            int ret = get_result();
            if (ret != 0) {
                return ret;  // "recycle spi transactions failed", before num_trans_inflight--
            }
            inflight--;
        }
        return 0;
    }

    // One draw call: recycle, then queue the color transfer, which the bus finishes with flags.
    int draw(uint32_t flags)
    {
        int ret = recycle();
        if (ret != 0) {
            return ret;
        }
        done.push_back(flags);
        inflight++;
        return 0;
    }
};

static void test_underflow_froze_esp_lcd_without_the_wrap()
{
    IdfIoModel io;
    CHECK(io.draw(0) == 0 && io.draw(TX_FAIL) == 0, "the underflowing transfer is queued like any other");
    CHECK(io.draw(0) == INVALID_STATE, "the next call fails: recycle spi transactions failed, then send command failed");
    CHECK(io.draw(0) == BLOCKED_FOREVER, "and the one after waits forever for a transfer that already came back "
          "(the frozen board, 2.7 s after boot)");
}

static void test_wrap_keeps_esp_lcd_going_and_counts_the_failure()
{
    IdfIoModel io;
    io.wrapped = true;
    CHECK(io.draw(0) == 0 && io.draw(TX_FAIL) == 0, "queued");
    CHECK(io.draw(0) == 0 && io.failed == 1, "the next call goes on, and the failure is counted (%d)", io.failed);
    for (int i = 0; i < 100; i++) {
        CHECK(io.draw((i % 7 == 3) ? RX_FAIL : 0) == 0, "call %d", i);
    }
    CHECK(io.recycle() == 0 && io.inflight == 0 && io.done.empty(), "every transfer recycled: %d in flight",
          io.inflight);
    CHECK(io.failed == 1 + 14, "every flagged transfer counted once (%d)", io.failed);
    // Other answers pass through as they were.
    bool f = true;
    uint32_t flags = 0;
    CHECK(lcd_io::keep_result(INVALID_STATE, &flags, TX_FAIL, INVALID_STATE, &f) == INVALID_STATE && !f,
          "INVALID_STATE without the flags is not a failed transfer");
    flags = TX_FAIL | 4u;
    CHECK(lcd_io::keep_result(0x107, &flags, TX_FAIL, INVALID_STATE, &f) == 0x107 && !f && flags == (TX_FAIL | 4u),
          "a timeout is left alone");
    CHECK(lcd_io::keep_result(INVALID_STATE, &flags, TX_FAIL, INVALID_STATE, &f) == 0 && f && flags == 4u,
          "a flagged transfer: done, its fail flag cleared, other flags kept");
}

// ---------- drawing failed rows again (lcd_flush_redraw.hpp) ----------

static void test_redraw_after_a_failure()
{
    Redraw r;
    Area a;
    CHECK(!r.take(1000, &a) && !r.log_first(), "nothing to draw or log before a failure");
    r.note({0, 100, 479, 149}, 1000);
    CHECK(r.log_first() && !r.log_first(), "the first failure is logged, once");
    CHECK(!r.take(1000 + REDRAW_AFTER_MS - 1, &a), "not before %u ms", (unsigned)REDRAW_AFTER_MS);
    r.note({40, 20, 99, 29}, 1050);
    CHECK(r.take(1000 + REDRAW_AFTER_MS, &a), "then drawn again");
    CHECK(a.x1 == 0 && a.y1 == 20 && a.x2 == 479 && a.y2 == 149, "both areas: %d,%d to %d,%d", a.x1, a.y1, a.x2, a.y2);
    CHECK(!r.take(5000, &a), "once");
    r.note({0, 0, 479, 479}, 6000);
    CHECK(!r.log_first() && r.failures == 3, "later failures only count (%d)", r.failures);
    CHECK(r.take(6000 + REDRAW_AFTER_MS, &a) && a.y2 == 479, "a later failure is drawn again too");
    Redraw w;
    w.note({0, 0, 1, 1}, 0xFFFFFFF0u);
    CHECK(!w.take(0x00000010u, &a) && w.take(0xFFFFFFF0u + REDRAW_AFTER_MS, &a), "across the tick's wrap");
}

// The screen copy the control panel sends the app's rows from: what LVGL last sent, row pairs held only while nothing
// else sent to them.
static void test_screen_copy()
{
    static uint16_t px[ScreenCopy::W * ScreenCopy::H];
    ScreenCopy c;
    bool h = true;
    CHECK(!c.holds(0, 2) && (c.run(0, 480, &h) == 480) && !h, "no buffer: it holds nothing");
    c.attach(px);
    CHECK(!c.holds(0, 480), "a new copy holds nothing until LVGL sends");
    std::vector<uint16_t> rows((size_t)W * 50);
    for (size_t i = 0; i < rows.size(); i++) {
        rows[i] = (uint16_t)(i * 7 + 3);
    }
    c.from_lvgl(0, W, 100, 50, rows.data());
    CHECK(c.holds(100, 150) && !c.holds(98, 150) && !c.holds(100, 152), "a full width flush: its rows are held");
    CHECK(memcmp(c.row(100), rows.data(), rows.size() * 2) == 0, "with LVGL's pixels as they were sent");
    CHECK((c.run(0, 480, &h) == 100) && !h && (c.run(100, 480, &h) == 150) && h && (c.run(150, 480, &h) == 480) && !h,
          "runs: not held to 100, held to 150, not held to the end");
    // A part of a row updates the pixels and keeps a held row held; it does not make one held.
    uint16_t part[20 * 4];
    for (int i = 0; i < 80; i++) {
        part[i] = 0xBEEF;
    }
    c.from_lvgl(40, 60, 120, 4, part);
    CHECK(c.holds(100, 150) && (c.row(121)[45] == 0xBEEF) && (c.row(121)[39] == rows[(size_t)21 * W + 39]),
          "a part of held rows: still held, its pixels updated, the others kept");
    c.from_lvgl(40, 60, 300, 4, part);
    CHECK(!c.holds(300, 304), "a part of rows not held does not make them held");
    // Odd rows: only the row pairs it covers whole.
    c.from_lvgl(0, W, 201, 4, rows.data());
    CHECK(c.holds(202, 204) && !c.holds(200, 202) && !c.holds(204, 206), "rows 201 to 204: only the pair 202, 203");
    // Another sender (the video player, a still frame, Cameras) takes rows out.
    c.from_other(130, 141);
    CHECK(c.holds(100, 130) && !c.holds(130, 132) && !c.holds(140, 142) && c.holds(142, 150),
          "rows another task sent are no longer held, up to the pair round row 140");
    c.from_lvgl(0, W, -10, 20, rows.data());
    CHECK(c.holds(0, 10), "rows above the screen are cut off");
    c.attach(px);
    CHECK(!c.holds(100, 130), "attached again: nothing held");
    CHECK(ScreenCopy::BYTES == 460800, "the copy is one screen, 460800 bytes of PSRAM");
}

int main()
{
    test_frame_line();
    test_display_tuning();
    test_one_call_band_fails_when_ram_is_tight();
    test_chunks_draw_every_row_once_when_ram_is_tight();
    test_chunks_shrink_when_only_small_blocks_are_free();
    test_waits_then_draws_when_ram_comes_back();
    test_gives_up_on_rows_but_finishes_the_area();
    test_chunk_rows();
    test_bounce_rows();
    test_bounce_sends_every_row_and_never_overwrites_the_bus();
    test_bounce_stops_at_a_failed_draw();
    test_underflow_froze_esp_lcd_without_the_wrap();
    test_wrap_keeps_esp_lcd_going_and_counts_the_failure();
    test_redraw_after_a_failure();
    test_screen_copy();
    if (s_failures != 0) {
        printf("%d lcd flush checks failed\n", s_failures);
        return EXIT_FAILURE;
    }
    printf("lcd flush checks passed\n");
    return EXIT_SUCCESS;
}
