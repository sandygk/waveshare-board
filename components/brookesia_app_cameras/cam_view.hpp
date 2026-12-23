#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include "camera_config.h"

// The Cameras screen's rules (Sandy's final design, 2026-12-03, the zoom slider 2026-12-04): the video, the
// camera's name bottom left and, while a finger is on the screen and 3 s after, the zoom slider on the right
// (cam_slider.hpp). Each camera opens filled (the 704x480 picture fills the 480x480 screen, sides cropped).
// The slider zooms from the whole picture (fit, black bars above and below) up to 3x the filled view; one
// finger pans elsewhere; a double tap and the Middle key go back to filled. First and Last are the previous and
// next camera, in the board's camera order.
// Pure code, host tested (test/host/test_cameras.cpp).
namespace cameras {

constexpr int SCREEN = 480;
constexpr int CHANNELS = 8;

// Built in names, used until the NVR's own titles (ChannelTitle) are read.
inline const char *channel_name(int channel)
{
    static const char *NAMES[CHANNELS] = {"Kids Room", "Garage", "Living Room", "Pool", "Driveway", "Front Yard",
                                          "Side Corridor", "Kitchen"
                                         };
    return ((channel >= 1) && (channel <= CHANNELS)) ? NAMES[channel - 1] : "?";
}

// The order for Prev and Next (wrapping), from CAMERA_ORDER= and CAMERA_HIDE= in board.local (camera_config.h,
// made by cmake/board_local.cmake). A hidden channel is not in it and never shows, online or not. With neither key
// set it is Sandy's: Living Room, Kitchen, Pool, Driveway, Front Yard, Garage, Side Corridor, with Kids Room
// (channel 1) hidden (Sandy, 2026-12-04).
constexpr int ORDER_COUNT = CAMERA_ORDER_COUNT;
constexpr int CHANNEL_ORDER[ORDER_COUNT] = {CAMERA_ORDER_LIST};
static_assert((ORDER_COUNT >= 1) && (ORDER_COUNT <= CHANNELS), "camera_config.h: 1 to 8 channels");

// The place of channel in the order, -1 when it is not in it.
inline int order_index(int channel)
{
    for (int i = 0; i < ORDER_COUNT; i++) {
        if (CHANNEL_ORDER[i] == channel) {
            return i;
        }
    }
    return -1;
}

inline bool listed(int channel)
{
    return order_index(channel) >= 0;
}

// The channel step places after channel in the order (step may be negative), wrapping. A channel not in
// the order counts as sitting just before the first one.
inline int next_channel(int channel, int step)
{
    int at = order_index(channel);
    if ((at < 0) && (step > 0)) {
        at = -1;
    } else if (at < 0) {
        at = 0;
    }
    int i = (at + step) % ORDER_COUNT;
    if (i < 0) {
        i += ORDER_COUNT;
    }
    return CHANNEL_ORDER[i];
}

// Reads the NVR's channel titles ("table.ChannelTitle[0].Name=Kids Room", channels counted from 0) into
// names[0..7] (channel 1 at names[0]). Returns how many it found.
inline int parse_channel_titles(const std::string &text, std::string names[CHANNELS])
{
    int found = 0;
    size_t i = 0;
    while (i < text.size()) {
        size_t e = text.find('\n', i);
        std::string line = text.substr(i, (e == std::string::npos) ? std::string::npos : e - i);
        i = (e == std::string::npos) ? text.size() : e + 1;
        while (!line.empty() && ((line.back() == '\r') || (line.back() == ' '))) {
            line.pop_back();
        }
        size_t at = line.find("ChannelTitle[");
        size_t key = line.find("].Name=");
        if ((at == std::string::npos) || (key == std::string::npos) || (key < at)) {
            continue;
        }
        int idx = atoi(line.c_str() + at + 13);
        std::string name = line.substr(key + 7);
        if ((idx >= 0) && (idx < CHANNELS) && !name.empty() && (name.size() < 40)) {
            names[idx] = name;
            found++;
        }
    }
    return found;
}

// Which channels have a camera connected (Sandy, 2026-12-03: an offline camera is left out of Prev and
// Next, and every open asks again so one that comes back shows up). Unknown counts as online. Only the
// channels in the order ever show (shown()).
class ChannelSet {
public:
    void reset()
    {
        for (bool &o : _offline) {
            o = false;
        }
    }

    void set_online(int channel, bool online)
    {
        if ((channel >= 1) && (channel <= CHANNELS)) {
            _offline[channel - 1] = !online;
        }
    }

    // What the NVR says (for the log).
    bool online(int channel) const
    {
        return (channel >= 1) && (channel <= CHANNELS) && !_offline[channel - 1];
    }

    // In the order and online: a camera the app shows.
    bool shown(int channel) const
    {
        return listed(channel) && online(channel);
    }

    int count_shown() const
    {
        int n = 0;
        for (int c : CHANNEL_ORDER) {
            n += shown(c) ? 1 : 0;
        }
        return n;
    }

    // The next shown channel from channel in direction dir (+1 or -1), wrapping. channel itself when no
    // other one is shown (it may be hidden too: then there is nothing to show anywhere).
    int step(int channel, int dir) const
    {
        int c = channel;
        for (int i = 0; i < ORDER_COUNT; i++) {
            c = next_channel(c, (dir < 0) ? -1 : 1);
            if (shown(c)) {
                return c;
            }
        }
        return channel;
    }

    // channel when it is shown, else the next shown one after it.
    int settle(int channel) const
    {
        return shown(channel) ? channel : step(channel, 1);
    }

private:
    bool _offline[CHANNELS] = {};
};

// Reads the NVR's camera states (LogicDeviceManager.cgi?action=getCameraState, Dahua's key=value lines:
// "states[0].channel=0", "states[0].connectionState=Connected", channels counted from 0) into set. Returns
// how many channels it found a state for (0: the answer had none, the set is unchanged).
inline int parse_camera_states(const std::string &text, ChannelSet *set)
{
    int channel_of[64];
    std::string state_of[64];
    for (int &c : channel_of) {
        c = -1;
    }
    size_t i = 0;
    while (i < text.size()) {
        size_t e = text.find('\n', i);
        std::string line = text.substr(i, (e == std::string::npos) ? std::string::npos : e - i);
        i = (e == std::string::npos) ? text.size() : e + 1;
        while (!line.empty() && ((line.back() == '\r') || (line.back() == ' '))) {
            line.pop_back();
        }
        size_t at = line.find("states[");
        if (at == std::string::npos) {
            continue;
        }
        int idx = atoi(line.c_str() + at + 7);
        size_t close = line.find("].", at);
        size_t eq = line.find('=', at);
        if ((idx < 0) || (idx >= 64) || (close == std::string::npos) || (eq == std::string::npos) || (eq < close)) {
            continue;
        }
        std::string key = line.substr(close + 2, eq - close - 2);
        std::string value = line.substr(eq + 1);
        if (key == "channel") {
            channel_of[idx] = atoi(value.c_str());
        } else if (key == "connectionState") {
            state_of[idx] = value;
        }
    }
    int found = 0;
    for (int k = 0; k < 64; k++) {
        if ((channel_of[k] >= 0) && !state_of[k].empty()) {
            set->set_online(channel_of[k] + 1, state_of[k] == "Connected");
            found++;
        }
    }
    return found;
}

enum class Key { FIRST, MIDDLE, LAST };

// What a key does: First and Last step through the cameras; Middle stays on the camera. Every key puts the
// zoom and pan back to the starting filled view (Sandy, 2026-12-04: Middle resets).
inline int key_channel_step(Key key)
{
    return (key == Key::FIRST) ? -1 : ((key == Key::LAST) ? 1 : 0);
}

inline bool key_resets_view(Key key)
{
    (void)key;
    return true;
}

inline int round_even(float v)
{
    return 2 * (int)(v / 2 + 0.5f);
}

// Where the picture goes and which part of the source it shows, for a continuous scale (screen pixels per
// source pixel) from fit (the whole picture, black bars where it is narrower than the screen) to MAX_ZOOM
// times filled (the screen full, the longer side cropped). A new source or reset() starts filled and centered.
// Pan keeps the window inside the picture, so no black shows except the bars below filled.
class View {
public:
    static constexpr float MAX_ZOOM = 3.0f;

    void set_source(int w, int h)
    {
        if ((w == _sw) && (h == _sh)) {
            return;
        }
        _sw = w;
        _sh = h;
        reset();
    }

    void reset()
    {
        _scale = fill_scale();
        _cx = _sw / 2.0f;
        _cy = _sh / 2.0f;
        clamp();
    }

    float fit_scale() const
    {
        return ((_sw > 0) && (_sh > 0)) ? (float)SCREEN / (float)std::max(_sw, _sh) : 1.0f;
    }

    float fill_scale() const
    {
        return ((_sw > 0) && (_sh > 0)) ? (float)SCREEN / (float)std::min(_sw, _sh) : 1.0f;
    }

    float max_scale() const
    {
        return fill_scale() * MAX_ZOOM;
    }

    float scale() const
    {
        return _scale;
    }

    // Zoom relative to filled (1.0 filled, below 1 towards fit).
    float zoom() const
    {
        return _scale / fill_scale();
    }

    bool is_filled() const
    {
        return std::fabs(_scale - fill_scale()) < 1e-4f;
    }

    bool is_fit() const
    {
        return std::fabs(_scale - fit_scale()) < 1e-4f;
    }

    // Clamped to fit .. max. False when nothing changed.
    bool set_scale(float s)
    {
        float c = std::clamp(s, fit_scale(), max_scale());
        if (std::fabs(c - _scale) < 1e-5f) {
            return false;
        }
        _scale = c;
        clamp();
        return true;
    }

    // The destination rectangle on the screen (even sizes and offsets): the full screen, or less with bars.
    void dest(int *x, int *y, int *w, int *h) const
    {
        float ww, wh;
        sizes(&ww, &wh);
        *w = std::min(SCREEN, round_even(ww * _scale));
        *h = std::min(SCREEN, round_even(wh * _scale));
        *x = ((SCREEN - *w) / 2) & ~1;
        *y = ((SCREEN - *h) / 2) & ~1;
    }

    // The source window shown, in source pixels.
    void window(float *x, float *y, float *w, float *h) const
    {
        float ww, wh;
        sizes(&ww, &wh);
        *w = ww;
        *h = wh;
        *x = _cx - ww / 2;
        *y = _cy - wh / 2;
    }

    // A drag of (dx, dy) screen pixels moves the picture with the finger. False when nothing moved.
    bool pan(int dx, int dy)
    {
        float ox = _cx;
        float oy = _cy;
        _cx -= dx / _scale;
        _cy -= dy / _scale;
        clamp();
        return (std::fabs(ox - _cx) > 1e-4f) || (std::fabs(oy - _cy) > 1e-4f);
    }

private:
    void sizes(float *ww, float *wh) const
    {
        *ww = std::min((float)_sw, SCREEN / _scale);
        *wh = std::min((float)_sh, SCREEN / _scale);
    }

    void clamp()
    {
        if ((_sw <= 0) || (_sh <= 0)) {
            return;
        }
        float ww, wh;
        sizes(&ww, &wh);
        _cx = std::clamp(_cx, ww / 2, _sw - ww / 2);
        _cy = std::clamp(_cy, wh / 2, _sh - wh / 2);
    }

    int _sw = 0;
    int _sh = 0;
    float _scale = 1.0f;
    float _cx = 0;
    float _cy = 0;
};

// A key press on channel: the camera to show next (channel itself for Middle, or when no other camera is
// shown), with the view back to filled and centered.
inline int apply_key(Key key, const ChannelSet &set, int channel, View *view)
{
    int step = key_channel_step(key);
    int ch = (step == 0) ? channel : set.step(channel, step);
    if (key_resets_view(key)) {
        view->reset();
    }
    return ch;
}

// A double tap: two short taps that hardly move, close in time and place.
class DoubleTap {
public:
    static constexpr uint32_t TAP_MS = 250;
    static constexpr uint32_t GAP_MS = 350;
    static constexpr int SLOP = 20;
    static constexpr int NEAR = 60;

    // One finger lifted after going down at (px, py) at down_ms and up at (x, y) at up_ms. True on the second
    // tap of a double tap.
    bool release(int px, int py, uint32_t down_ms, int x, int y, uint32_t up_ms)
    {
        bool tap = (std::abs(x - px) < SLOP) && (std::abs(y - py) < SLOP) && ((up_ms - down_ms) < TAP_MS);
        if (!tap) {
            _have = false;
            return false;
        }
        if (_have && ((down_ms - _last_up) < GAP_MS) && (std::abs(x - _lx) < NEAR) && (std::abs(y - _ly) < NEAR)) {
            _have = false;
            return true;
        }
        _have = true;
        _last_up = up_ms;
        _lx = x;
        _ly = y;
        return false;
    }

    void cancel()
    {
        _have = false;
    }

private:
    bool _have = false;
    uint32_t _last_up = 0;
    int _lx = 0;
    int _ly = 0;
};

// ---------- pixels ----------

constexpr uint16_t be16(uint16_t c)
{
    return (uint16_t)((c >> 8) | (c << 8));
}

inline uint8_t clamp8(int v)
{
    return (uint8_t)((v < 0) ? 0 : ((v > 255) ? 255 : v));
}

// The JPEG decoder's scale for a fit picture: a width and height that are multiples of 8, at most 480 wide
// and no less than 1/8 of the source (esp_new_jpeg's limits). False when the source cannot be scaled so
// (then decode at full size, if it fits).
inline bool jpeg_fit_scale(int sw, int sh, int *ow, int *oh)
{
    if ((sw <= 0) || (sh <= 0)) {
        return false;
    }
    int w = std::min(SCREEN, sw) & ~7;
    int h = ((int)((float)sh * w / sw + 4)) & ~7;
    if ((w <= 0) || (h <= 0) || (w * 8 < sw) || (h * 8 < sh) || (h > SCREEN)) {
        return false;
    }
    *ow = w;
    *oh = h;
    return true;
}

} // namespace cameras
