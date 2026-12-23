// Host tests for the Cameras app's pure code: MD5 and Digest auth (with the rule that stops after a refused
// login), HTTP heads, MJPEG multipart parts, the stream plan, the view (filled start, fit to 3x, pan clamps),
// the zoom slider (finger row to zoom, clamps, show and hide, its look), double tap, the keys, the camera
// order without Kids Room and offline cameras, the NVR's titles, the name's shadow and snapshot, the spinner,
// and the JPEG fit scale.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "cam_digest.hpp"
#include "cam_http.hpp"
#include "cam_live.hpp"
#include "cam_md5.hpp"
#include "cam_slider.hpp"
#include "cam_spinner.hpp"
#include "cam_view.hpp"
#include "home_bar_rule.hpp"

using namespace cameras;

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static std::string md5_of(const std::string &s)
{
    return md5_hex(s);
}

static void test_md5()
{
    CHECK(md5_of("") == "d41d8cd98f00b204e9800998ecf8427e", "md5 of empty");
    CHECK(md5_of("abc") == "900150983cd24fb0d6963f7d28e17f72", "md5 of abc");
    CHECK(md5_of("12345678901234567890123456789012345678901234567890123456789012345678901234567890") ==
          "57edf4a22be3c955ac49da2e2107b67a", "md5 of 80 digits (two blocks)");
    Md5 m;
    m.update("a");
    m.update("bc");
    char hex[33];
    m.finish_hex(hex);
    CHECK(strcmp(hex, "900150983cd24fb0d6963f7d28e17f72") == 0, "md5 in pieces");
}

static void test_digest()
{
    // RFC 2617 section 3.5.
    Challenge c = parse_challenge("Digest realm=\"testrealm@host.com\", qop=\"auth,auth-int\", "
                                  "nonce=\"dcd98b7102dd2f0e8b11d0f600bfb0c093\", opaque=\"5ccc069c403ebaf9f0171e9517f40e41\"");
    CHECK(c.digest && c.qop_auth, "challenge parsed with qop auth");
    CHECK(c.realm == "testrealm@host.com", "realm");
    CHECK(c.opaque == "5ccc069c403ebaf9f0171e9517f40e41", "opaque");
    std::string h = digest_authorization(c, "Mufasa", "Circle Of Life", "GET", "/dir/index.html", 1, "0a4f113b");
    CHECK(h.find("response=\"6629fae49393a05397450978507c4ef1\"") != std::string::npos, "RFC 2617 response: %s",
          h.c_str());
    CHECK(h.find("nc=00000001") != std::string::npos, "nc");
    CHECK(h.find("opaque=\"5ccc069c403ebaf9f0171e9517f40e41\"") != std::string::npos, "opaque echoed");
    // RTSP style, no qop.
    Challenge r = parse_challenge("Digest realm=\"Login to 1234\", nonce=\"abc\"");
    CHECK(r.digest && !r.qop_auth, "rtsp challenge without qop");
    std::string rh = digest_authorization(r, "u", "p", "DESCRIBE", "rtsp://x/cam", 1, "c");
    std::string want = md5_hex(md5_hex("u:Login to 1234:p") + ":abc:" + md5_hex("DESCRIBE:rtsp://x/cam"));
    CHECK(rh.find("response=\"" + want + "\"") != std::string::npos, "RFC 2069 style response");
    CHECK(rh.find("qop") == std::string::npos, "no qop sent when none offered");
    CHECK(!parse_challenge("Basic realm=\"x\"").digest, "Basic is not answered");
    CHECK(!parse_challenge("Digest realm=\"x\"").digest, "no nonce: not usable");
    Challenge q = parse_challenge("Digest realm=\"a \\\"b\\\"\", nonce=\"n\", stale=TRUE, algorithm=MD5");
    CHECK(q.realm == "a \"b\"" && q.stale && q.algorithm == "MD5", "escaped quotes, stale, algorithm");
}

static void test_auth_guard()
{
    Challenge fresh = parse_challenge("Digest realm=\"r\", nonce=\"n1\"");
    Challenge fresh2 = parse_challenge("Digest realm=\"r\", nonce=\"n2\"");
    {
        AuthGuard g;
        CHECK(g.on_401(fresh, ""), "first 401 to a request with no login: answer it");
        g.answering_fresh("n1");
        CHECK(!g.on_401(fresh2, "n1"), "a 401 to the answer of a fresh challenge: stop");
        CHECK(g.refused(), "refused after that");
        CHECK(!g.on_401(fresh, ""), "nothing more after a refused login");
    }
    {
        AuthGuard g;
        CHECK(g.on_401(fresh, ""), "answer");
        g.answering_fresh("n1");
        g.on_success();
        // RTSP: SETUP reused n1, the server wants a new nonce: answer it once.
        CHECK(g.on_401(fresh2, "n1"), "a reused nonce that went stale: answer the new one");
        g.answering_fresh("n2");
        CHECK(!g.on_401(parse_challenge("Digest realm=\"r\", nonce=\"n3\""), "n2"), "then a 401 again: stop");
    }
    {
        AuthGuard g;
        g.answering_fresh("n1");
        g.on_success();
        CHECK(!g.on_401(fresh, "n1"), "the server sends the same nonce back for a reused one: stop, not a loop");
    }
    {
        AuthGuard g;
        CHECK(!g.on_401(parse_challenge("Basic realm=\"x\""), ""), "no digest challenge: stop");
    }
}

static void test_head()
{
    const char *text = "HTTP/1.1 401 Unauthorized\r\nWWW-Authenticate: Digest realm=\"a\", nonce=\"b\"\r\n"
                       "www-authenticate: Basic realm=\"a\"\r\nContent-Length: 12\r\n\r\nbody";
    size_t end = head_end(text, strlen(text));
    CHECK(end == strlen(text) - 4, "head end %zu", end);
    CHECK(head_end(text, 20) == 0, "incomplete head");
    Head h = parse_head(text, end);
    CHECK(h.status == 401, "status");
    CHECK(h.all("WWW-Authenticate").size() == 2, "both challenges, any case");
    CHECK(h.content_length() == 12, "content length");
    Head r = parse_head("RTSP/1.0 200 OK\r\nCSeq: 2\r\nSession: 1234ABCD;timeout=60\r\n\r\n", 54);
    CHECK(r.status == 200 && r.get("session") && (*r.get("session") == "1234ABCD;timeout=60"), "rtsp head");
    CHECK(multipart_boundary("multipart/x-mixed-replace; boundary=myboundary") == "myboundary", "boundary");
    CHECK(multipart_boundary("multipart/x-mixed-replace;boundary=\"--abc\"") == "abc", "quoted boundary, dashes");
    CHECK(multipart_boundary("image/jpeg").empty(), "no boundary");
}

static void test_multipart()
{
    std::string stream;
    std::vector<std::string> bodies = {std::string("\xff\xd8 one \xff\xd9", 9), std::string("\xff\xd8 second! \xff\xd9", 13)};
    for (const auto &b : bodies) {
        stream += "--myboundary\r\nContent-Type: image/jpeg\r\nContent-Length: " + std::to_string(b.size()) +
                  "\r\n\r\n" + b + "\r\n";
    }
    // No Content-Length: framed by the next boundary.
    stream += "--myboundary\r\nContent-Type: image/jpeg\r\n\r\nthird\r\n--myboundary\r\n";
    for (size_t chunk : {1, 7, 64, 100000}) {
        MultipartReader r("myboundary", 1000);
        std::vector<std::string> got;
        for (size_t i = 0; i < stream.size(); i += chunk) {
            size_t n = std::min(chunk, stream.size() - i);
            r.feed((const uint8_t *)stream.data() + i, n, [&](const uint8_t *d, size_t len) {
                got.emplace_back((const char *)d, len);
            });
        }
        CHECK(got.size() == 3, "three parts with chunk %zu, got %zu", chunk, got.size());
        if (got.size() == 3) {
            CHECK(got[0] == bodies[0] && got[1] == bodies[1] && got[2] == "third", "bodies intact, chunk %zu", chunk);
        }
    }
    MultipartReader small("myboundary", 10);
    int parts = 0;
    small.feed((const uint8_t *)stream.data(), stream.size(), [&](const uint8_t *, size_t) {
        parts++;
    });
    CHECK(parts == 2 && small.skipped == 1, "a part over the limit is skipped (parts %d skipped %u)", parts, small.skipped);
}

static void test_view()
{
    View v;
    v.set_source(704, 480);
    int x, y, w, h;
    v.dest(&x, &y, &w, &h);
    CHECK(x == 0 && y == 0 && w == 480 && h == 480, "starts filled: full screen: %d %d %d %d", x, y, w, h);
    CHECK(v.is_filled() && fabsf(v.zoom() - 1) < 1e-4f, "filled is zoom 1");
    float wx, wy, ww, wh;
    v.window(&wx, &wy, &ww, &wh);
    CHECK(ww == 480 && wh == 480 && wx == 112 && wy == 0, "filled: the middle 480x480, sides cropped");
    CHECK(v.pan(100, 0), "drag right in filled view");
    v.window(&wx, &wy, &ww, &wh);
    CHECK(fabsf(wx - 12) < 0.01f, "the picture follows the finger (%f)", wx);
    CHECK(!v.pan(0, 50), "no vertical room when filled");
    // Zoom out to fit: the whole picture with bars.
    v.set_scale(0.01f);
    CHECK(v.is_fit(), "clamped at fit");
    v.dest(&x, &y, &w, &h);
    CHECK(w == 480 && h == 328 && x == 0 && y == 76, "fit: 480 wide, bars above and below: %d %d %d %d", x, y, w, h);
    v.window(&wx, &wy, &ww, &wh);
    CHECK(wx == 0 && wy == 0 && ww == 704 && wh == 480, "fit shows the whole picture");
    CHECK(!v.pan(50, 50), "nothing to pan at fit");
    // Half way between fit and filled: full width, part of the height, bars still above and below.
    v.set_scale((v.fit_scale() + v.fill_scale()) / 2);
    v.dest(&x, &y, &w, &h);
    v.window(&wx, &wy, &ww, &wh);
    CHECK(w == 480 && h < 480 && h > 328 && wh == 480 && wx >= 0 && wx + ww <= 704, "between fit and filled: %dx%d", w, h);
    v.set_scale(100);
    CHECK(fabsf(v.zoom() - View::MAX_ZOOM) < 1e-4f, "clamped at 3x filled");
    v.window(&wx, &wy, &ww, &wh);
    CHECK(fabsf(ww - 160) < 0.01f && fabsf(wh - 160) < 0.01f, "3x: a 160x160 window");
    v.reset();
    CHECK(v.is_filled(), "reset: filled again");
    v.window(&wx, &wy, &ww, &wh);
    CHECK(wx == 112 && wy == 0, "and centered");
    v.set_scale(2 * v.fill_scale());
    v.set_source(704, 480);
    CHECK(!v.is_filled(), "the same source keeps the zoom");
    v.set_source(640, 480);
    CHECK(v.is_filled(), "a new source starts filled");
}

// At every scale from fit to 3x, after drags as far as they go in every direction, the window stays inside the
// picture: no black shows except the bars below filled. From filled up, the window fills the screen.
static void test_zoom_clamp()
{
    const int sizes[][2] = {{704, 480}, {480, 272}, {640, 480}};
    for (const auto &sz : sizes) {
        View v;
        v.set_source(sz[0], sz[1]);
        for (int step = 0; step <= 20; step++) {
            float sc = v.fit_scale() + (v.max_scale() - v.fit_scale()) * step / 20.0f;
            v.set_scale(sc);
            const int drags[][2] = {{0, 0}, {5000, 0}, {-5000, 0}, {0, 5000}, {0, -5000}, {3000, 3000}, {-3000, -3000},
                                    {37, -12}};
            for (const auto &d : drags) {
                v.pan(d[0], d[1]);
                float wx, wy, ww, wh;
                v.window(&wx, &wy, &ww, &wh);
                bool inside = (wx >= -0.001f) && (wy >= -0.001f) && (wx + ww <= sz[0] + 0.001f) &&
                              (wy + wh <= sz[1] + 0.001f);
                CHECK(inside, "%dx%d scale %.3f drag %d,%d: window %.1f %.1f %.1f %.1f inside", sz[0], sz[1], sc, d[0], d[1],
                      wx, wy, ww, wh);
                int x, y, w, h;
                v.dest(&x, &y, &w, &h);
                if (v.scale() >= v.fill_scale() - 1e-4f) {
                    CHECK(w == 480 && h == 480, "%dx%d scale %.3f: filled or more covers the screen", sz[0], sz[1], sc);
                }
                CHECK((x >= 0) && (y >= 0) && (x + w <= 480) && (y + h <= 480), "dest on screen");
            }
        }
    }
}

static void test_touch()
{
    DoubleTap d;
    CHECK(!d.release(100, 100, 1000, 102, 101, 1080), "first tap");
    CHECK(d.release(105, 100, 1250, 104, 100, 1320), "second tap soon after, near: double tap");
    CHECK(!d.release(100, 100, 2000, 100, 100, 2080) && !d.release(100, 100, 2600, 100, 100, 2680), "too far apart in time");
    d.cancel();
    CHECK(!d.release(100, 100, 3000, 100, 100, 3080) && !d.release(300, 300, 3200, 300, 300, 3260), "too far apart in place");
    d.cancel();
    CHECK(!d.release(100, 100, 4000, 160, 100, 4100) && !d.release(160, 100, 4200, 160, 100, 4260), "a drag is no tap");
    CHECK(!d.release(100, 100, 5000, 100, 100, 5400), "a long press is no tap");
}

// The zoom slider: the finger's height on the track maps to the zoom (top 3x, bottom fit, even ratios), the
// thumb follows the zoom, and zooming keeps the view's centre, clamped inside the picture.
static void test_slider()
{
    CHECK(SLIDER_SHOW_MS == HOME_BAR_SHOW_MS, "the slider hides after the home bar's 3 s");
    CHECK(slider_position_at(TRACK_TOP) == 1.0f && slider_position_at(TRACK_BOTTOM) == 0.0f, "top 1, bottom 0");
    CHECK(slider_position_at(0) == 1.0f && slider_position_at(479) == 0.0f, "past the ends: clamped");
    CHECK(fabsf(slider_position_at((TRACK_TOP + TRACK_BOTTOM) / 2) - 0.5f) < 1e-4f, "the middle is half way");
    CHECK(slider_y_at(1) == TRACK_TOP && slider_y_at(0) == TRACK_BOTTOM && slider_y_at(2) == TRACK_TOP, "thumb rows");
    for (int y = TRACK_TOP; y <= TRACK_BOTTOM; y += 7) {
        CHECK(slider_y_at(slider_position_at(y)) == y, "row %d round trips", y);
    }
    View v;
    v.set_source(704, 480);
    CHECK(set_zoom_position(&v, 1) && fabsf(v.zoom() - View::MAX_ZOOM) < 1e-3f, "top: 3x (%f)", v.zoom());
    CHECK(set_zoom_position(&v, 0) && v.is_fit(), "bottom: fit, the whole picture");
    CHECK(!set_zoom_position(&v, -1) && v.is_fit(), "below the bottom: still fit, no change");
    set_zoom_position(&v, 5);
    CHECK(fabsf(v.zoom() - View::MAX_ZOOM) < 1e-3f, "above the top: 3x, not more");
    // Even ratios: half way is the geometric mean of fit and 3x.
    set_zoom_position(&v, 0.5f);
    float mid = std::sqrt(v.fit_scale() * v.max_scale());
    CHECK(fabsf(v.scale() - mid) < 1e-3f, "half way: %f, want %f", v.scale(), mid);
    float tick = zoom_position(v, v.fill_scale());
    CHECK(tick > 0.2f && tick < 0.3f, "the filled view's tick sits a quarter up: %f", tick);
    int tick_y = slider_y_at(tick);
    CHECK(tick_y > 300 && tick_y < 330, "tick row %d", tick_y);
    v.reset();
    CHECK(slider_y_at(zoom_position(v)) == tick_y, "the thumb starts on the tick");
    // Monotonic: higher on the track is more zoom.
    float prev = 0;
    for (int y = TRACK_BOTTOM; y >= TRACK_TOP; y -= 10) {
        set_zoom_position(&v, slider_position_at(y));
        CHECK(v.scale() >= prev, "row %d zooms in more", y);
        prev = v.scale();
    }
    // The zoom keeps the view's centre: pan to the right part at 2x, zoom to 2.5x, the centre stays.
    v.reset();
    v.set_scale(2 * v.fill_scale());
    v.pan(-200, -100);
    float wx, wy, ww, wh;
    v.window(&wx, &wy, &ww, &wh);
    float cx = wx + ww / 2;
    float cy = wy + wh / 2;
    set_zoom_position(&v, zoom_position(v, 2.5f * v.fill_scale()));
    v.window(&wx, &wy, &ww, &wh);
    CHECK(fabsf(wx + ww / 2 - cx) < 0.01f && fabsf(wy + wh / 2 - cy) < 0.01f, "zoom in keeps the centre");
    // Zooming out near an edge clamps: no black past the picture.
    v.set_scale(3 * v.fill_scale());
    v.pan(-5000, -5000);
    set_zoom_position(&v, zoom_position(v, v.fill_scale()));
    v.window(&wx, &wy, &ww, &wh);
    CHECK(wx >= 0 && wy >= 0 && wx + ww <= 704.001f && wy + wh <= 480.001f, "clamped inside: %.1f %.1f %.1f %.1f", wx, wy,
          ww, wh);
    int dx, dy, dw, dh;
    v.dest(&dx, &dy, &dw, &dh);
    CHECK(dw == 480 && dh == 480, "filled covers the screen");
    for (int k = 0; k <= 40; k++) {
        v.pan(37 * (k % 5) - 70, 23 * (k % 7) - 60);
        set_zoom_position(&v, k / 40.0f);
        v.window(&wx, &wy, &ww, &wh);
        CHECK(wx >= -0.001f && wy >= -0.001f && wx + ww <= 704.001f && wy + wh <= 480.001f, "step %d inside", k);
    }
    char text[16];
    v.reset();
    zoom_text(v, text, sizeof(text));
    CHECK(strcmp(text, "1.0x") == 0, "filled reads 1.0x: %s", text);
    set_zoom_position(&v, 1);
    zoom_text(v, text, sizeof(text));
    CHECK(strcmp(text, "3.0x") == 0, "top reads 3.0x: %s", text);
    set_zoom_position(&v, 0);
    zoom_text(v, text, sizeof(text));
    CHECK(strcmp(text, "0.7x") == 0, "fit reads 0.7x: %s", text);
    v.set_scale(1.8f * v.fill_scale());
    zoom_text(v, text, sizeof(text));
    CHECK(strcmp(text, "1.8x") == 0, "1.8x: %s", text);

    // Shown on a touch, hidden 3 s after the finger lifts, hidden at open.
    SliderShow sh;
    CHECK(!sh.update(100, false), "hidden at open");
    CHECK(sh.update(200, true) && sh.update(5000, true), "shown while touching");
    CHECK(sh.update(5000 + SLIDER_SHOW_MS - 1, false), "still shown just under 3 s after the lift");
    CHECK(!sh.update(5000 + SLIDER_SHOW_MS, false), "hidden 3 s after the lift");
    sh.reset();
    CHECK(!sh.update(9000, false), "reset: hidden");

    // The name bottom left: hidden before the first trigger, shown by a trigger (open, a camera switch,
    // Middle) for 3 s, shown again with the slider by any touch and hidden 3 s after the lift.
    CHECK(NAME_SHOW_MS == SLIDER_SHOW_MS && NAME_SHOW_MS == 3000, "the name hides after the slider's 3 s");
    NameShow nm;
    CHECK(!nm.update(0, false), "name: hidden before the app opens");
    nm.trigger(1000);
    CHECK(nm.update(1000, false), "name: shown when the app opens");
    CHECK(nm.update(1000 + NAME_SHOW_MS - 1, false), "name: still shown just under 3 s");
    CHECK(!nm.update(1000 + NAME_SHOW_MS, false), "name: hidden 3 s after the open");
    CHECK(!nm.update(60000, false), "name: stays hidden");
    nm.trigger(70000);
    CHECK(nm.update(70001, false) && !nm.update(70000 + NAME_SHOW_MS, false), "name: a camera switch shows it for 3 s");
    CHECK(nm.update(80000, true) && nm.update(90000, true), "name: any touch shows it");
    CHECK(nm.update(90000 + NAME_SHOW_MS - 1, false), "name: shown until 3 s after the finger lifts");
    CHECK(!nm.update(90000 + NAME_SHOW_MS, false), "name: hidden with the slider, 3 s after the lift");
    nm.trigger(100000);
    nm.update(100500, true);
    CHECK(nm.update(100500 + NAME_SHOW_MS - 1, false), "name: a touch during the 3 s restarts it");
    nm.reset();
    CHECK(!nm.update(100600, false), "name: reset: hidden");
    {
        // Hidden while the slider shows: the rows are untouched by the name (text nullptr), as the display task sends.
        std::vector<uint16_t> row(480, 0x1234);
        std::vector<uint8_t> t(LABEL_W * LABEL_H, 255), sh2(LABEL_W * LABEL_H, 0);
        label_row(row.data(), 0, 480, LABEL_Y + 20, nullptr, sh2.data());
        CHECK(row[LABEL_X + 5] == 0x1234, "name hidden: the row is the picture");
        label_row(row.data(), 0, 480, LABEL_Y + 20, t.data(), sh2.data());
        CHECK(row[LABEL_X + 5] != 0x1234, "name shown: the row carries the name");
        // The picture under the name's box is kept so a hide can redraw it with no ghost.
        std::vector<uint16_t> pic(480 * 328), under(LABEL_W * LABEL_H, 7);
        for (size_t i = 0; i < pic.size(); i++) {
            pic[i] = (uint16_t)(i % 4099 + 1);
        }
        copy_under_rect(under.data(), LABEL_X, LABEL_Y, LABEL_W, LABEL_H, pic.data(), 0, 76, 480, 328);
        CHECK(under[0] == pic[(size_t)(LABEL_Y - 76) * 480 + LABEL_X], "name box under: the picture's pixel");
        CHECK(under[LABEL_W * LABEL_H - 1] == pic[(size_t)(LABEL_Y + LABEL_H - 1 - 76) * 480 + LABEL_X + LABEL_W - 1],
              "name box under: the last pixel");
        copy_under_rect(under.data(), LABEL_X, LABEL_Y, LABEL_W, LABEL_H, nullptr, 0, 0, 0, 0);
        CHECK(under[100] == 0, "name box under: no picture is black");
    }

    // A drag from the right strip drives the zoom; elsewhere it pans; a small wobble does not zoom.
    ZoomDrag d;
    d.press(455, 300);
    CHECK(d.grabbing() && !d.move(455, 304), "on the slider: grabbed, a 4 px wobble does not zoom yet");
    CHECK(d.move(455, 280) && d.active(), "past 8 px: the zoom follows");
    d.release();
    CHECK(!d.grabbing() && !d.active(), "released");
    d.press(GRAB_X - 1, 200);
    CHECK(!d.grabbing() && !d.move(GRAB_X - 1, 100), "left of the strip: a pan");
    d.press(470, 470);
    CHECK(!d.grabbing(), "bottom right corner (the home swipe): not the slider");
    d.press(470, 20);
    CHECK(!d.grabbing(), "top right corner: not the slider");
    d.press(GRAB_X, TRACK_TOP);
    CHECK(d.grabbing(), "the strip's edge at the top of the track: grabbed");
    // A drag from the slider zooms absolutely: the finger's row is the zoom.
    View z;
    z.set_source(704, 480);
    ZoomDrag g;
    g.press(440, 315);
    int rows[] = {300, 250, 180, TRACK_TOP, 20, 350, TRACK_BOTTOM, 470};
    for (int y : rows) {
        if (g.move(440, y)) {
            set_zoom_position(&z, slider_position_at(y));
        }
        CHECK(slider_y_at(zoom_position(z)) == std::clamp(y, TRACK_TOP, TRACK_BOTTOM), "finger at %d, thumb at %d", y,
              slider_y_at(zoom_position(z)));
    }
}

// The slider's look: the masks, the row blend and the box under it.
static void test_slider_draw()
{
    CHECK(SL_X % 2 == 0 && SL_Y % 2 == 0 && SL_W % 2 == 0 && SL_H % 2 == 0, "the box is even for the panel");
    CHECK(SL_X >= SPIN_BOX_X + SPIN_BOX_W, "the box is right of the spinner");
    CHECK(SL_X >= LABEL_X + LABEL_W, "and right of the name");
    CHECK(PILL_X >= SL_X && SLIDER_X + THUMB_D / 2 + 5 <= SL_X + SL_W, "pill and thumb inside the box");
    CHECK(SL_Y <= TRACK_TOP - THUMB_D / 2 - 3 && SL_Y + SL_H >= TRACK_BOTTOM + 1 + THUMB_D / 2 + 3, "thumb and its shadow inside the box");
    CHECK(SL_Y >= 64 && SL_Y + SL_H <= 480 - 64 && 480 - (SLIDER_X + THUMB_D / 2) >= 14, "clear of the rounded corners");
    std::vector<uint8_t> light(SL_W * SL_H), shade(SL_W * SL_H);
    std::vector<uint8_t> pill(PILL_W * PILL_H, 0);
    pill[(PILL_H / 2) * PILL_W + PILL_W / 2] = 255;
    int thumb_y = 200;
    draw_slider(light.data(), shade.data(), thumb_y, 320, pill.data());
    auto at = [&](const std::vector<uint8_t> &m, int x, int y) {
        return (int)m[(y - SL_Y) * SL_W + (x - SL_X)];
    };
    CHECK(at(light, SLIDER_X, thumb_y) == 255, "the thumb is white");
    CHECK(at(light, SLIDER_X, 300) > 200, "below the thumb the track is filled white: %d", at(light, SLIDER_X, 300));
    CHECK(at(light, SLIDER_X, 120) > 30 && at(light, SLIDER_X, 120) < 120, "above it a grey rail: %d",
          at(light, SLIDER_X, 120));
    CHECK(at(light, SLIDER_X + 10, 120) == 0 && at(shade, SLIDER_X + 10, 120) == 0, "the track is thin");
    CHECK(at(light, PILL_X + PILL_W / 2, thumb_y) == 255 && at(shade, PILL_X + 4, thumb_y) > 100, "the pill: text on dark");
    CHECK(at(light, SLIDER_X - 4 - 3, 320) > 150, "the tick left of the track");
    CHECK(at(light, SL_X + 2, SL_Y + 2) == 0 && at(shade, SL_X + 2, SL_Y + 2) == 0, "nothing in the box's corner");
    std::vector<uint16_t> row(480, 0x1234);
    slider_row(row.data(), 0, 480, thumb_y, light.data(), shade.data());
    CHECK(row[SLIDER_X] == 0xFFFF && row[0] == 0x1234 && row[479] == 0x1234, "a row through the thumb");
    std::vector<uint16_t> hidden(480, 0x1234);
    slider_row(hidden.data(), 0, 480, thumb_y, nullptr, shade.data());
    CHECK(hidden[SLIDER_X] == 0x1234, "hidden: rows are untouched");
    std::vector<uint16_t> part(SL_W, 0x1234);
    slider_row(part.data(), SL_X, SL_W, thumb_y, light.data(), shade.data());
    CHECK(part[SLIDER_X - SL_X] == 0xFFFF, "the box's own rows");
    // The box under the slider from a fit picture (480x328 at y 76): picture rows, black above it.
    std::vector<uint16_t> pic(480 * 328);
    for (int y = 0; y < 328; y++) {
        for (int x = 0; x < 480; x++) {
            pic[y * 480 + x] = (uint16_t)(y * 3 + x);
        }
    }
    std::vector<uint16_t> under(SL_W * SL_H, 7);
    copy_under_slider(under.data(), pic.data(), 0, 76, 480, 328);
    CHECK(under[0] == 0 && under[(76 - SL_Y) * SL_W + 5] == (uint16_t)(0 * 3 + SL_X + 5), "the bar is black, then the picture");
    CHECK(under[(SL_H - 1) * SL_W] == 0, "below the picture: black");
    copy_under_slider(under.data(), nullptr, 0, 0, 0, 0);
    CHECK(under[100] == 0, "no picture: black");
}

static void test_channels()
{
    ChannelSet c;
    CHECK(c.count_shown() == 7 && c.online(1), "unknown counts as online; Kids Room is never counted");
    std::string answer = "states[0].channel=0\r\nstates[0].connectionState=Disconnected\r\nstates[1].channel=1\r\n"
                         "states[1].connectionState=Connected\r\nstates[2].channel=2\r\nstates[2].connectionState=Connected\r\n";
    CHECK(parse_camera_states(answer, &c) == 3, "three states");
    CHECK(!c.online(1) && c.online(2) && c.online(3) && c.online(8), "channel 1 offline (index 0), the rest online");
    CHECK(c.step(8, 1) == 4 && c.step(4, -1) == 8, "neighbours in Sandy's order");
    CHECK(c.settle(1) == 3 && c.settle(5) == 5, "an offline channel settles on the next online one (wrapping)");
    ChannelSet one;
    for (int ch = 1; ch <= 8; ch++) {
        one.set_online(ch, ch == 4);
    }
    CHECK(one.step(4, 1) == 4 && one.step(4, -1) == 4, "only one online: it stays");
    ChannelSet none;
    for (int ch = 1; ch <= 8; ch++) {
        none.set_online(ch, false);
    }
    CHECK(none.count_shown() == 0 && none.step(3, 1) == 3, "none online: no move");
    ChannelSet back = c;
    std::string again = "states[0].channel=0\nstates[0].connectionState=Connected\n";
    CHECK(parse_camera_states(again, &back) == 1 && back.online(1), "a camera that comes back shows again");
    ChannelSet keep = c;
    CHECK(parse_camera_states("Error\r\nBad Request!\r\n", &keep) == 0 && !keep.online(1), "no states: unchanged");
    c.reset();
    CHECK(c.count_shown() == 7, "reset at each open");
    LivePlan p;
    p.result((int)Source::MJPEG_1, Outcome::PLAYED);
    p.result((int)Source::MJPEG_1, Outcome::CHANNEL_OFFLINE);
    CHECK(p.next() == (int)Source::MJPEG_1 && !p.bad((int)Source::MJPEG_1), "an offline camera does not mark the stream bad");
}

static void test_keys()
{
    CHECK(key_channel_step(Key::FIRST) == -1 && key_channel_step(Key::LAST) == 1, "First is Prev, Last is Next");
    CHECK(key_channel_step(Key::MIDDLE) == 0, "Middle stays on the camera");
    CHECK(key_resets_view(Key::MIDDLE), "Middle resets the zoom and pan");
    CHECK(key_resets_view(Key::FIRST) && key_resets_view(Key::LAST), "First and Last reset too");
    {
        ChannelSet all;
        View v;
        v.set_source(704, 480);
        v.set_scale(2.2f * v.fill_scale());
        v.pan(-300, 120);
        CHECK(!v.is_filled(), "zoomed in and panned before the key");
        CHECK(apply_key(Key::MIDDLE, all, 4, &v) == 4, "Middle stays on Pool");
        float wx, wy, ww, wh;
        v.window(&wx, &wy, &ww, &wh);
        CHECK(v.is_filled() && wx == 112 && wy == 0, "Middle: filled and centered again (%.1f %.1f)", wx, wy);
        v.set_scale(0.1f);
        CHECK(v.is_fit(), "zoomed out to fit");
        CHECK(apply_key(Key::MIDDLE, all, 4, &v) == 4 && v.is_filled(), "Middle from fit: filled");
        v.set_scale(3 * v.fill_scale());
        CHECK(apply_key(Key::LAST, all, 4, &v) == 5 && v.is_filled(), "Last: Next (Driveway) and filled");
        v.set_scale(3 * v.fill_scale());
        CHECK(apply_key(Key::FIRST, all, 4, &v) == 8 && v.is_filled(), "First: Prev (Kitchen) and filled");
    }
    // Sandy's order: Living Room, Kitchen, Pool, Driveway, Front Yard, Garage, Side Corridor. No Kids Room.
    const int order[] = {3, 8, 4, 5, 6, 2, 7};
    CHECK(ORDER_COUNT == 7, "seven cameras in the list");
    for (int i = 0; i < 7; i++) {
        CHECK(next_channel(order[i], 1) == order[(i + 1) % 7], "next after %d", order[i]);
        CHECK(next_channel(order[(i + 1) % 7], -1) == order[i], "prev before %d", order[(i + 1) % 7]);
        CHECK(order[i] != 1, "channel 1 is not in the list");
    }
    CHECK(!listed(1) && order_index(1) == -1, "Kids Room (channel 1) is not listed");
    CHECK(strcmp(channel_name(3), "Living Room") == 0 && strcmp(channel_name(9), "?") == 0, "names");
    ChannelSet c;
    CHECK(c.online(1) && !c.shown(1), "Kids Room online is still not shown");
    CHECK(c.step(7, 1) == 3, "Next from Side Corridor goes to Living Room, never Kids Room");
    CHECK(c.step(3, -1) == 7, "Prev from Living Room goes to Side Corridor");
    CHECK(c.settle(CHANNEL_ORDER[0]) == 3, "opens on Living Room");
    CHECK(c.settle(1) == 3, "a remembered Kids Room settles on Living Room");
    CHECK(next_channel(1, 1) == 3 && next_channel(1, -1) == 7, "from channel 1: Next is the first, Prev the last");
    for (int start : order) {
        int ch = start;
        for (int k = 0; k < 20; k++) {
            ch = c.step(ch, (k % 3 == 0) ? -1 : 1);
            CHECK(ch != 1, "stepping from %d never reaches Kids Room", start);
        }
    }
    ChannelSet kids_only;
    for (int ch = 1; ch <= 8; ch++) {
        kids_only.set_online(ch, ch == 1);
    }
    CHECK(kids_only.count_shown() == 0, "only Kids Room online: no camera to show");
    std::string names[CHANNELS];
    std::string t = "table.ChannelTitle[0].Name=Kids Room\r\ntable.ChannelTitle[2].Name=Living Room\r\n"
                    "table.ChannelTitle[7].Name=Kitchen\r\ntable.Other[1].Name=x\r\n";
    CHECK(parse_channel_titles(t, names) == 3 && names[0] == "Kids Room" && names[2] == "Living Room" &&
          names[7] == "Kitchen" && names[1].empty(), "titles from the NVR");
}

static void test_label()
{
    std::vector<uint8_t> text(LABEL_W * LABEL_H, 0);
    for (int x = 10; x < 20; x++) {
        text[20 * LABEL_W + x] = 255;
    }
    std::vector<uint8_t> shadow(LABEL_W * LABEL_H, 0);
    make_shadow(text.data(), shadow.data(), LABEL_W, LABEL_H, SHADOW_DY, SHADOW_BLUR, SHADOW_256);
    CHECK(shadow[21 * LABEL_W + 15] > shadow[19 * LABEL_W + 15], "the shadow sits 1 px lower");
    CHECK(shadow[21 * LABEL_W + 15] > 0 && shadow[21 * LABEL_W + 15] < 205, "soft: %d", shadow[21 * LABEL_W + 15]);
    CHECK(shadow[30 * LABEL_W + 15] == 0 && shadow[21 * LABEL_W + 40] == 0, "no shadow far away");
    CHECK(label_px(0x1234, 0, 0) == 0x1234, "outside the label: unchanged");
    CHECK(label_px(0x1234, 255, 200) == 0xFFFF, "text is white");
    uint16_t lit = swap16(0xFFFF);
    uint16_t darker = swap16(label_px(lit, 0, 128));
    CHECK(((darker >> 11) & 31) < 31 && ((darker >> 11) & 31) > 8, "the shadow darkens the picture");
    std::vector<uint16_t> row(480, 0x5555);
    label_row(row.data(), 0, 480, LABEL_Y + 20, text.data(), shadow.data());
    CHECK(row[LABEL_X + 15] == 0xFFFF && row[0] == 0x5555 && row[479] == 0x5555, "a row through the label");
    std::vector<uint16_t> part(100, 0x5555);
    label_row(part.data(), LABEL_X + 10, 100, LABEL_Y + 20, text.data(), shadow.data());
    CHECK(part[5] == 0xFFFF && part[50] == 0x5555, "a strip that starts inside the label");
    std::vector<uint16_t> above(480, 0x5555);
    label_row(above.data(), 0, 480, LABEL_Y - 1, text.data(), shadow.data());
    CHECK(above[LABEL_X + 15] == 0x5555, "rows above the label are untouched");
    CHECK(LABEL_X >= 14 && LABEL_Y + LABEL_H <= 480 - 32, "inside the rounded corner");
}

// The name never showed on the board: lv_snapshot refuses a buffer smaller than the label plus its ext draw size
// (a quarter of the font's line height on every side), and the buffer was the label's own size. The snapshot
// buffer is now that larger shape, and the label's coverage is cut from its middle.
static void test_label_snapshot()
{
    const int ext30 = 33 / 4;  // Montserrat 30: line height 33
    SnapshotShape sh = snapshot_shape(LABEL_W, LABEL_H, ext30);
    CHECK(sh.w == LABEL_W + 16 && sh.h == LABEL_H + 16 && sh.stride == sh.w * 2, "name snapshot %dx%d", sh.w, sh.h);
    // LVGL's rule (lv_draw_buf_reshape): the buffer must hold the object plus ext on every side.
    size_t lvgl_needs = (size_t)(LABEL_W + 2 * ext30) * 2 * (LABEL_H + 2 * ext30);
    CHECK(sh.bytes >= lvgl_needs, "the name's buffer is big enough for lv_snapshot");
    CHECK((size_t)LABEL_W * LABEL_H * 2 < lvgl_needs, "a buffer of the label's own size is refused (the bug)");
    const int ext20 = 22 / 4;  // Montserrat 20, the spinner's line
    SnapshotShape sp = snapshot_shape(SPIN_BOX_W, SPIN_TEXT_H, ext20);
    CHECK(sp.bytes >= (size_t)(SPIN_BOX_W + 2 * ext20) * 2 * (SPIN_TEXT_H + 2 * ext20), "the spinner line fits too");
    // A snapshot with a white pixel at the label's (5, 3), black elsewhere, ext px around: the cut finds it there.
    const int ext = 4;
    const int w = 20;
    const int h = 10;
    SnapshotShape s = snapshot_shape(w, h, ext);
    std::vector<uint8_t> snap(s.bytes, 0);
    uint16_t white = 0xFFFF;
    memcpy(&snap[(size_t)(3 + ext) * s.stride + (5 + ext) * 2], &white, 2);
    uint16_t green_half = (uint16_t)(32 << 5);
    memcpy(&snap[(size_t)(0 + ext) * s.stride + (0 + ext) * 2], &green_half, 2);
    std::vector<uint8_t> cov(w * h, 7);
    coverage_from_snapshot(snap.data(), s.stride, ext, w, h, cov.data());
    CHECK(cov[3 * w + 5] == 255, "white text is full coverage: %d", cov[3 * w + 5]);
    CHECK(cov[0] > 120 && cov[0] < 135, "half grey is half coverage: %d", cov[0]);
    int lit = 0;
    for (uint8_t c : cov) {
        lit += (c != 0);
    }
    CHECK(lit == 2, "only those two pixels: %d", lit);
}

static void test_pixels()
{
    int w, h;
    CHECK(jpeg_fit_scale(704, 480, &w, &h) && w == 480 && h == 328, "substream JPEG fit 480x328: %dx%d", w, h);
    CHECK(jpeg_fit_scale(2560, 1440, &w, &h) && w == 480 && h == 272, "4 MP fit: %dx%d", w, h);
    CHECK(!jpeg_fit_scale(4096, 2160, &w, &h), "more than 1/8: not possible");
    CHECK(jpeg_fit_scale(352, 240, &w, &h) && w == 352 && h == 240, "small source stays its size");
}

static void test_live_plan()
{
    LivePlan p;
    CHECK(p.next() == (int)Source::MJPEG_1, "MJPEG on the substream first");
    p.result((int)Source::MJPEG_1, Outcome::NO_ANSWER);
    CHECK(p.next() == (int)Source::MJPEG_1, "no answer is the network: the same stream again");
    p.result((int)Source::MJPEG_1, Outcome::UNPLAYABLE);
    CHECK(p.next() == (int)Source::MJPEG_2, "not MJPEG: the second substream next");
    p.result((int)Source::MJPEG_2, Outcome::PLAYED);
    CHECK(p.next() == (int)Source::MJPEG_2 && p.played() == (int)Source::MJPEG_2, "the one that played stays first");
    p.result((int)Source::MJPEG_2, Outcome::STOPPED);
    CHECK(p.next() == (int)Source::MJPEG_2, "a camera switch keeps it");
    p.result((int)Source::MJPEG_2, Outcome::UNPLAYABLE);
    CHECK(p.next() == -1 && p.played() == -1, "nothing left");
    CHECK(p.bad((int)Source::MJPEG_1) && !p.bad(7), "bad flags");
    LivePlan q;
    q.result((int)Source::MJPEG_2, Outcome::PLAYED);
    CHECK(q.next() == (int)Source::MJPEG_2, "a stream that played is asked first, before the order");
    CHECK(subtype_of(Source::MJPEG_1) == 1 && subtype_of(Source::MJPEG_2) == 2, "subtypes");
    CHECK(FirstFrame::ms(1000, 251000) == 250 && FirstFrame::ms(0, 5) == -1 && FirstFrame::ms(10, 5) == -1, "ms");
}

static void test_spinner()
{
    CHECK(ease_in_out(0) == 0 && ease_in_out(1) == 1 && fabsf(ease_in_out(0.5f) - 0.5f) < 1e-6f, "ease ends");
    CHECK(ease_in_out(0.1f) < 0.1f && ease_in_out(0.9f) > 0.9f, "slow at both ends");
    CHECK(spinner_angle(0) == 0 && fabsf(spinner_angle(SPIN_PERIOD_MS / 2) - 180) < 0.01f, "angle");
    CHECK(spinner_angle(SPIN_PERIOD_MS) == 0, "one turn per period");
    float last = -1;
    bool rising = true;
    for (uint32_t t = 0; t < SPIN_PERIOD_MS; t += 10) {
        float a = spinner_angle(t);
        rising = rising && (a >= last);
        last = a;
    }
    CHECK(rising, "turns one way only");
    const float cx = 50, cy = 50, r = 22, w = 5;
    // start 0 (12 o'clock), sweep 100: the ring at 50 degrees is covered, at 200 degrees it is not.
    float mid = r - w / 2;
    int xin = (int)(cx + mid * sinf(50 / 57.29578f));
    int yin = (int)(cy - mid * cosf(50 / 57.29578f));
    CHECK(arc_alpha(xin, yin, cx, cy, r, w, 0, 100) > 200, "on the arc: %d", arc_alpha(xin, yin, cx, cy, r, w, 0, 100));
    int xout = (int)(cx + mid * sinf(200 / 57.29578f));
    int yout = (int)(cy - mid * cosf(200 / 57.29578f));
    CHECK(arc_alpha(xout, yout, cx, cy, r, w, 0, 100) == 0, "past the sweep: 0");
    CHECK(arc_alpha(50, 50, cx, cy, r, w, 0, 100) == 0, "the centre is empty");
    CHECK(arc_alpha(xout, yout, cx, cy, r, w, 150, 100) > 200, "it moves with the start angle");
    CHECK(dim565be(0xFFFF, DIM_256) == swap16((uint16_t)((18 << 11) | (37 << 5) | 18)), "white at 60%%");
    CHECK(dim565be(0, DIM_256) == 0, "black stays black");
    CHECK(blend_white565be(0, 0) == 0 && blend_white565be(0x1234, 255) == 0xFFFF, "blend ends");
    uint16_t half = swap16(blend_white565be(0, 128));
    CHECK(((half >> 11) & 31) == 16 && ((half >> 5) & 63) == 32, "half white");
    std::vector<uint16_t> box(SPIN_BOX_W * SPIN_BOX_H, 0x1111);
    std::vector<uint8_t> text(SPIN_BOX_W * SPIN_TEXT_H, 0);
    text[5 * SPIN_BOX_W + 100] = 255;
    draw_spinner_box(box.data(), nullptr, text.data(), 0);
    CHECK(box[0] == 0, "no background: black");
    CHECK(box[(SPIN_TEXT_Y + 5) * SPIN_BOX_W + 100] == 0xFFFF, "the line is drawn white");
    int lit = 0;
    for (uint16_t px : box) {
        lit += (px != 0);
    }
    CHECK(lit > 100 && lit < 1200, "a small arc: %d pixels", lit);
    std::vector<uint16_t> bg(SPIN_BOX_W * SPIN_BOX_H, 0x00F8);
    draw_spinner_box(box.data(), bg.data(), nullptr, 0);
    CHECK(box[0] == 0x00F8, "the dimmed picture shows around the arc");
}

int main()
{
    test_spinner();
    test_live_plan();
    test_md5();
    test_digest();
    test_auth_guard();
    test_head();
    test_multipart();
    test_view();
    test_zoom_clamp();
    test_channels();
    test_keys();
    test_touch();
    test_slider();
    test_slider_draw();
    test_label();
    test_label_snapshot();
    test_pixels();
    if (s_failures) {
        printf("test_cameras: %d failure(s)\n", s_failures);
        return 1;
    }
    printf("test_cameras: all passed\n");
    return 0;
}
