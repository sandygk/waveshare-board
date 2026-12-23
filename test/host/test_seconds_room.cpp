// The analog clock's seconds hand always has its memory: Aerials Clock's analog mode takes no PSRAM block of its own.
//
// On the board the hand stuck: by the time the mode key reached the analog clock, PSRAM had 62416 bytes free
// (largest block 56320). The marks took 46 KB of it, so the seconds hand's slot (15432 bytes), its task's buffer
// and stack could not be had; the LVGL task drew the hand instead, and with no reserved slot only the second whose
// picture fit the one small block it got (:30) ever showed, so the hand sat there for the rest of the minute.
//
// Now the marks and the seconds use parts of the middle clock's block past the hands (Overlay::share), reserved
// when Aerials opens, and the seconds hand's task and buffer are made at open too. This test runs the overlay
// through every minute and second with the real hands and seconds boxes and checks that nothing allocates, that
// the shared pictures look exactly as pictures in blocks of their own would, and that the center clock takes the
// parts back safely. It also checks Aerials' source for the order that keeps it so.
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include "esp_heap_caps.h"
#include "aerials_analog.hpp"
#include "aerials_analog_slots.hpp"
#include "video_overlay.hpp"

using namespace esp_brookesia::apps::aerials;
using esp_brookesia::apps::video::Overlay;
using esp_brookesia::apps::video::OverlayImage;
namespace video = esp_brookesia::apps::video;

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// The slots as Aerials numbers them.
enum { IMG_CLOCK = 0, IMG_CAPTION, IMG_MARKS, IMG_CENTER_CLOCK, IMG_SECONDS };

static std::string read_file(const char *path)
{
    std::ifstream f(path);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// A picture in a block of its own, filled with a pattern from seed.
struct Pic {
    std::vector<uint8_t> block;
    OverlayImage img;
};

static void fill(OverlayImage &img, uint32_t seed)
{
    for (int r = 0; r < img.h; r++) {
        img.span[2 * r] = 0;
        img.span[2 * r + 1] = (uint16_t)img.w;
        for (int c = 0; c < img.w; c++) {
            uint32_t v = (seed * 2654435761u) ^ (uint32_t)(r * 31 + c * 7);
            img.color[(size_t)r * img.w + c] = (uint16_t)v;
            img.alpha[(size_t)r * img.w + c] = (uint8_t)((v >> 16) % 33);
        }
    }
}

static Pic make_pic(AnalogBox b, uint32_t seed)
{
    Pic p;
    p.block.resize(video::overlay_block_bytes(b.w, b.h) + 8);
    p.img = video::overlay_layout(p.block.data(), b.x, b.y, b.w, b.h);
    fill(p.img, seed);
    return p;
}

// The seconds hand's bands for a face, as Aerials copies them.
static std::vector<Pic> seconds_pics(const AnalogFace &f, uint32_t seed)
{
    AnalogSeconds sec;
    analog_seconds_bands(f, &sec);
    std::vector<Pic> v;
    for (int i = 0; i < sec.count; i++) {
        v.push_back(make_pic(sec.band[i], seed + (uint32_t)i));
    }
    return v;
}

static std::vector<OverlayImage> heads(const std::vector<Pic> &v)
{
    std::vector<OverlayImage> h;
    for (const Pic &p : v) {
        h.push_back(p.img);
    }
    return h;
}

// The marks: a group as large as the largest minute's (the pinned reserve), in a few pictures round the edge.
static std::vector<Pic> marks_pics(uint32_t seed)
{
    std::vector<Pic> v;
    size_t room = ANALOG_MARKS_MOST_PIXEL_BYTES;
    int n = 0;
    while (n < ANALOG_MARKS_MOST_PICTURES) {
        AnalogBox b = {20 + (n % 10) * 44, (n < 10) ? 20 : 430, 30, 30};
        size_t need = video::overlay_align8(video::overlay_block_bytes(b.w, b.h));
        if (need > room) {
            break;
        }
        room -= need;
        v.push_back(make_pic(b, seed + (uint32_t)n));
        n++;
    }
    return v;
}

static std::vector<uint16_t> compose_screen(Overlay &ov)
{
    std::vector<uint16_t> px((size_t)480 * 480, 0x1234);
    for (int y = 0; y < 480; y += 24) {
        ov.compose(px.data() + (size_t)y * 480, 0, y, 480, 24);
    }
    return px;
}

static size_t marks_bytes(void)
{
    return analog_marks_reserve_bytes(sizeof(OverlayImage));
}

static size_t seconds_bytes(void)
{
    return analog_seconds_max_bytes(sizeof(OverlayImage), [](const AnalogBox & b) {
        return video::overlay_block_bytes(b.w, b.h);
    });
}

static void test_analog_mode_allocates_nothing()
{
    size_t marks = marks_bytes();
    size_t seconds = seconds_bytes();
    AnalogMiddleLayout l = analog_middle_layout(marks, seconds);
    size_t center = video::overlay_block_bytes(480, 200);
    size_t middle = std::max(center, l.total);
    CHECK(l.total <= center, "the hands, marks and seconds (%zu bytes) do not fit the center clock's block (%zu): "
          "Aerials would reserve more than before", l.total, center);
    CHECK(l.marks_at >= analog_shape_reserve_bytes() && l.seconds_at >= l.marks_at + marks &&
          l.total >= l.seconds_at + seconds && (l.marks_at % 8) == 0 && (l.seconds_at % 8) == 0,
          "the parts overlap or are not 8 byte aligned: marks at %zu, seconds at %zu, total %zu", l.marks_at,
          l.seconds_at, l.total);

    // shared: Aerials now. own: the same pictures in blocks of their own, to compare against.
    Overlay shared;
    Overlay own;
    CHECK(shared.reserve(IMG_CENTER_CLOCK, middle), "no middle block");
    CHECK(own.reserve(IMG_CENTER_CLOCK, middle) && own.reserve(IMG_MARKS, marks) && own.reserve(IMG_SECONDS, seconds),
          "no blocks for the comparison");
    int before = g_heap_caps_mallocs;
    CHECK(shared.share(IMG_CENTER_CLOCK, l.marks_at, IMG_MARKS, marks) &&
          shared.share(IMG_CENTER_CLOCK, l.seconds_at, IMG_SECONDS, seconds), "the middle block has no room to share");
    for (Overlay *ov : {&shared, &own}) {
        ov->set_visible(IMG_MARKS, true);
        ov->set_visible(IMG_CENTER_CLOCK, true);
        ov->set_visible(IMG_SECONDS, true);
    }
    int differ = 0;
    int failed = 0;
    int steps = 0;
    for (int t = 0; t < 12 * 60; t += 7) {
        AnalogFace f = analog_face(t / 60, t % 60, 0);
        std::vector<Pic> mk = marks_pics((uint32_t)t);
        std::vector<OverlayImage> mh = heads(mk);
        Pic hands = make_pic(analog_shape_box(f), 9000u + (uint32_t)t);
        for (Overlay *ov : {&shared, &own}) {
            failed += ov->copy_group(IMG_MARKS, mh.data(), (int)mh.size()) ? 0 : 1;
            failed += ov->copy_image(IMG_CENTER_CLOCK, hands.img) ? 0 : 1;
        }
        // Every second of a few minutes, a few seconds of the others.
        int step = ((t % 49) == 0) ? 1 : 13;
        for (int sec = 0; sec < 60; sec += step) {
            std::vector<Pic> sp = seconds_pics(analog_face(t / 60, t % 60, sec), (uint32_t)(t * 60 + sec));
            std::vector<OverlayImage> sh = heads(sp);
            for (Overlay *ov : {&shared, &own}) {
                failed += ov->copy_group(IMG_SECONDS, sh.data(), (int)sh.size()) ? 0 : 1;
            }
            differ += (compose_screen(shared) != compose_screen(own)) ? 1 : 0;
            steps++;
        }
    }
    CHECK(failed == 0, "%d copies failed", failed);
    CHECK(g_heap_caps_mallocs == before, "the analog mode allocated %d blocks after Aerials opened",
          g_heap_caps_mallocs - before);
    CHECK(differ == 0, "%d of %d screens with the shared parts differ from pictures in blocks of their own", differ,
          steps);
    CHECK(shared.capacity(IMG_MARKS) == marks && shared.capacity(IMG_SECONDS) == seconds,
          "the hands took a shared part back: marks %zu, seconds %zu", shared.capacity(IMG_MARKS),
          shared.capacity(IMG_SECONDS));
    printf("ok   the analog mode in the middle clock's block: hands, marks (%zu at %zu) and seconds (%zu at %zu) in "
           "%zu of the center clock's %zu bytes, %d screens over 12 hours the same as with blocks of their own, "
           "no allocation\n", marks, l.marks_at, seconds, l.seconds_at, l.total, center, steps);

    // The center clock (the next mode) fills the whole block: the marks and the seconds lose their parts at once,
    // under the overlay's lock, so a frame never shows them over the center clock's pixels.
    std::vector<uint8_t> argb((size_t)480 * 200 * 4);
    for (size_t i = 0; i < argb.size(); i++) {
        argb[i] = (uint8_t)(i * 13);
    }
    CHECK(shared.set_image(IMG_CENTER_CLOCK, argb.data(), 480 * 4, 0, 140, 480, 200), "no center clock");
    CHECK(own.set_image(IMG_CENTER_CLOCK, argb.data(), 480 * 4, 0, 140, 480, 200), "no center clock");
    CHECK(shared.capacity(IMG_MARKS) == 0 && shared.capacity(IMG_SECONDS) == 0, "the center clock did not take the "
          "parts back: marks %zu, seconds %zu", shared.capacity(IMG_MARKS), shared.capacity(IMG_SECONDS));
    own.set_visible(IMG_MARKS, false);
    own.set_visible(IMG_SECONDS, false);
    CHECK(compose_screen(shared) == compose_screen(own), "with the center clock the screen shows more than it");
    CHECK(g_heap_caps_mallocs == before, "the center clock allocated");
    // Back to the analog mode: the parts come back without a new block.
    CHECK(shared.share(IMG_CENTER_CLOCK, l.marks_at, IMG_MARKS, marks) &&
          shared.share(IMG_CENTER_CLOCK, l.seconds_at, IMG_SECONDS, seconds), "the parts did not come back");
    std::vector<Pic> sp = seconds_pics(analog_face(3, 10, 45), 77);
    std::vector<OverlayImage> sh = heads(sp);
    CHECK(shared.copy_group(IMG_SECONDS, sh.data(), (int)sh.size()), "no seconds after the center clock");
    CHECK(g_heap_caps_mallocs == before, "coming back to the analog mode allocated");
    // A new, larger block for the middle picture: the shared parts go with the old one, and nothing frees them.
    std::vector<uint8_t> big((size_t)480 * 240 * 4, 0x80);
    CHECK(shared.set_image(IMG_CENTER_CLOCK, big.data(), 480 * 4, 0, 120, 480, 240), "no larger middle picture");
    CHECK(shared.capacity(IMG_MARKS) == 0 && shared.capacity(IMG_SECONDS) == 0, "parts of a freed block are kept");
    compose_screen(shared);
    // A slot cannot share a block it does not have room in, or its own.
    CHECK(!shared.share(IMG_CENTER_CLOCK, shared.capacity(IMG_CENTER_CLOCK) - 8, IMG_SECONDS, 16), "shared past the end");
    CHECK(!shared.share(IMG_CENTER_CLOCK, 4, IMG_SECONDS, 16), "shared at an odd offset");
    CHECK(!shared.share(IMG_SECONDS, 0, IMG_SECONDS, 16), "a slot shared itself");
    printf("ok   the center clock takes the parts back, the analog mode gets them again with no allocation, and a new "
           "middle block drops them\n");
}

// Every mode the mode key gives, in the order Aerials draws them, twice round: the text modes' corner clock and
// caption, the center clock and the analog clock all in one block, with no allocation, each screen the same as
// with blocks of their own and the other groups' pictures never showing.
static void test_modes_share_one_block()
{
    size_t marks = marks_bytes();
    size_t seconds = seconds_bytes();
    AnalogMiddleLayout al = analog_middle_layout(marks, seconds);
    TextLayout tl = text_layout();
    size_t block = shared_block_bytes(marks, seconds);
    CHECK(tl.caption_at >= tl.clock_bytes && (tl.caption_at % 8) == 0 && tl.total >= tl.caption_at + tl.caption_bytes &&
          block >= tl.total && block >= al.total && block >= video::overlay_block_bytes(480, 200),
          "the shared block (%zu) does not hold every group: text %zu, analog %zu", block, tl.total, al.total);
    CHECK(block <= 300 * 1024, "the shared block takes %zu bytes", block);
    std::vector<uint8_t> clock_argb((size_t)CLOCK_W * CLOCK_H * 4);
    std::vector<uint8_t> caption_argb((size_t)480 * CAPTION_H * 4);
    std::vector<uint8_t> center_argb((size_t)480 * 200 * 4);
    for (size_t i = 0; i < center_argb.size(); i++) {
        center_argb[i] = (uint8_t)(i * 7 + 3);
    }
    for (size_t i = 0; i < caption_argb.size(); i++) {
        caption_argb[i] = (uint8_t)(i * 11 + 5);
    }
    for (size_t i = 0; i < clock_argb.size(); i++) {
        clock_argb[i] = (uint8_t)(i * 5 + 1);
    }
    Overlay shared;
    Overlay own;
    CHECK(shared.reserve(IMG_CENTER_CLOCK, block), "no shared block");
    CHECK(own.reserve(IMG_CENTER_CLOCK, block) && own.reserve(IMG_MARKS, marks) && own.reserve(IMG_SECONDS, seconds) &&
          own.reserve(IMG_CLOCK, tl.clock_bytes) && own.reserve(IMG_CAPTION, tl.caption_bytes), "no own blocks");
    int before = g_heap_caps_mallocs;
    enum Mode { CORNER, CENTER, ANALOG, TITLE, NONE };
    const Mode order[] = {CORNER, CENTER, ANALOG, TITLE, NONE, CORNER, CENTER, ANALOG, TITLE, NONE, TITLE, ANALOG};
    int differ = 0;
    int failed = 0;
    int minute = 0;
    for (Mode m : order) {
        minute += 13;
        AnalogFace f = analog_face((minute / 60) % 12, minute % 60, minute % 60);
        bool text = (m == CORNER) || (m == TITLE);
        for (Overlay *ov : {&shared, &own}) {
            bool sh = (ov == &shared);
            // update_clock and render_pending_caption, as Aerials runs them for the mode.
            if (text && sh) {
                failed += ov->share(IMG_CENTER_CLOCK, 0, IMG_CLOCK, tl.clock_bytes) ? 0 : 1;
                failed += ov->share(IMG_CENTER_CLOCK, tl.caption_at, IMG_CAPTION, tl.caption_bytes) ? 0 : 1;
            }
            if (m == CORNER) {
                clock_argb[0] = (uint8_t)minute;
                failed += ov->set_image(IMG_CLOCK, clock_argb.data(), CLOCK_W * 4, 160, 0, CLOCK_W, CLOCK_H) ? 0 : 1;
            }
            if (text && (!ov->has_picture(IMG_CAPTION) || !sh || (minute % 2 == 0))) {
                caption_argb[0] = (uint8_t)minute;
                failed += ov->set_image(IMG_CAPTION, caption_argb.data(), 480 * 4, 0, 368, 480, CAPTION_H) ? 0 : 1;
            }
            if (m == CENTER) {
                center_argb[0] = (uint8_t)minute;
                failed += ov->set_image(IMG_CENTER_CLOCK, center_argb.data(), 480 * 4, 0, 140, 480, 200) ? 0 : 1;
            }
            if (m == ANALOG) {
                if (sh) {
                    failed += ov->share(IMG_CENTER_CLOCK, al.marks_at, IMG_MARKS, marks) ? 0 : 1;
                    failed += ov->share(IMG_CENTER_CLOCK, al.seconds_at, IMG_SECONDS, seconds) ? 0 : 1;
                }
                std::vector<Pic> mk = marks_pics((uint32_t)minute);
                std::vector<OverlayImage> mh = heads(mk);
                failed += ov->copy_group(IMG_MARKS, mh.data(), (int)mh.size()) ? 0 : 1;
                Pic hands = make_pic(analog_shape_box(f), (uint32_t)minute);
                failed += ov->copy_image(IMG_CENTER_CLOCK, hands.img) ? 0 : 1;
                std::vector<Pic> sp = seconds_pics(f, (uint32_t)minute);
                std::vector<OverlayImage> sh2 = heads(sp);
                failed += ov->copy_group(IMG_SECONDS, sh2.data(), (int)sh2.size()) ? 0 : 1;
            }
            // update_visibility.
            ov->set_visible(IMG_CLOCK, m == CORNER);
            ov->set_visible(IMG_CAPTION, text);
            ov->set_visible(IMG_CENTER_CLOCK, (m == CENTER) || (m == ANALOG));
            ov->set_visible(IMG_MARKS, m == ANALOG);
            ov->set_visible(IMG_SECONDS, m == ANALOG);
        }
        differ += (compose_screen(shared) != compose_screen(own)) ? 1 : 0;
        if (m == ANALOG) {
            CHECK(shared.capacity(IMG_MARKS) == marks && shared.capacity(IMG_SECONDS) == seconds,
                  "the analog mode lost its marks or seconds part");
        }
    }
    CHECK(failed == 0, "%d draws failed", failed);
    CHECK(differ == 0, "%d of %zu modes show something else than with blocks of their own", differ,
          sizeof(order) / sizeof(order[0]));
    CHECK(g_heap_caps_mallocs == before, "the modes allocated %d blocks", g_heap_caps_mallocs - before);
    printf("ok   every mode twice round in one %zu byte block (corner clock %zu and caption %zu at %zu; center clock "
           "%zu; analog %zu), each screen as with blocks of their own, no allocation\n", block, tl.clock_bytes,
           tl.caption_bytes, tl.caption_at, video::overlay_block_bytes(480, 200), al.total);
}

static void test_aerials_order()
{
    std::string src = read_file("../../components/brookesia_app_aerials/esp_brookesia_app_aerials.cpp");
    size_t reserve = src.find("void reserve_analog(void)");
    size_t share_marks = src.find("share(IMG_CENTER_CLOCK, l.marks_at, IMG_MARKS, marks)", reserve);
    size_t share_seconds = src.find("share(IMG_CENTER_CLOCK, l.seconds_at, IMG_SECONDS, seconds)", reserve);
    size_t own = src.find("reserve(IMG_SECONDS, seconds)", reserve);
    CHECK(reserve != std::string::npos && share_marks != std::string::npos && share_seconds != std::string::npos &&
          own != std::string::npos && share_seconds < own,
          "the analog mode's marks and seconds do not take their parts of the middle block before blocks of their own");
    size_t start = src.find("void start_playback(void)");
    size_t middle = src.find("reserve(IMG_CENTER_CLOCK, middle)", start);
    size_t ready = src.find("seconds_ready();", start);
    size_t scan = src.find("scan_videos();", start);
    CHECK(start != std::string::npos && middle != std::string::npos && ready != std::string::npos &&
          scan != std::string::npos && middle < ready && ready < scan,
          "the seconds hand's task and buffer are not made when Aerials opens, before the videos and pictures");
    CHECK(src.find("size_t middle = shared_block_bytes(") != std::string::npos,
          "the middle block is not sized for every mode's pictures");
    size_t update = src.find("void update_clock(bool force)");
    size_t only = src.find("if (place == ClockPlacement::CORNER) {", update);
    CHECK(update != std::string::npos && only != std::string::npos &&
          src.find("render_clock(t);\n        render_middle(t);", update) == std::string::npos,
          "every clock is drawn each minute, not only the one the mode shows");
    size_t caption = src.find("void render_caption(const Video &v)");
    CHECK(caption != std::string::npos && src.find("share_text_parts();", caption) < src.find("snapshot_into(b, IMG_CAPTION)", caption),
          "the caption is drawn before it has its part of the shared block");
    CHECK(src.find("static bool s_failed") == std::string::npos,
          "a task that could not start once stays off until the board restarts");
    size_t render = src.find("void render_middle(const struct tm &t)");
    size_t hide = src.find("seconds_hide(false);", render);
    size_t center = src.find("render_center_clock(t);", render);
    CHECK(render != std::string::npos && hide != std::string::npos && center != std::string::npos && hide < center,
          "the seconds hand's task can still copy while the center clock fills its part");
    printf("ok   Aerials shares the middle block for the marks and seconds, makes the seconds task at open, retries "
           "it at the next open, and stops it before the center clock\n");
}

int main()
{
    test_analog_mode_allocates_nothing();
    test_modes_share_one_block();
    test_aerials_order();
    if (s_failures != 0) {
        printf("%d seconds room check(s) failed\n", s_failures);
        return 1;
    }
    printf("all seconds room checks passed\n");
    return 0;
}
