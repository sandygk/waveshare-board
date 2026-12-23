#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>

namespace orientation {

// Rotation of the picture on the glass, clockwise, in quarter turns from the board's normal orientation.
enum Rotation : uint8_t {
    ROT_0 = 0,
    ROT_90 = 1,
    ROT_180 = 2,
    ROT_270 = 3,
};

// How the accelerometer's axes sit against the screen. Each screen axis takes one sensor axis (0 x, 1 y,
// 2 z) with a sign. The readings point up (an accelerometer at rest reads +1 g away from the ground), so
// the signs turn them into the down direction.
struct AxisMap {
    int screen_x_axis;
    int screen_x_sign;
    int screen_y_axis;
    int screen_y_sign;
};

// This board's mapping, checked on the board: sideways was right from the start, and the y sign was
// flipped after normal and upside down came out swapped (it was {0, -1, 1, -1}).
constexpr AxisMap BOARD_AXES = {0, -1, 1, 1};

// Turns a sensor reading (milli g, sensor axes) into the down direction on the screen, as Filter takes it.
inline void sensor_to_screen_down(const AxisMap &map, const int sensor_mg[3], int *down_x_mg, int *down_y_mg)
{
    *down_x_mg = map.screen_x_sign * sensor_mg[map.screen_x_axis];
    *down_y_mg = map.screen_y_sign * sensor_mg[map.screen_y_axis];
}

// The apps that turn with the board (Sandy, 2026-12-06): Album Clock, Aerials Clock and the Timer, by the
// name Brookesia gives the open app (its launcher label). The launcher, its folders and every other app stay
// in the normal orientation. nullptr is the launcher.
inline bool app_rotates(const char *app_name)
{
    if (app_name == nullptr) {
        return false;
    }
    return (strcmp(app_name, "Album Clock") == 0) || (strcmp(app_name, "Aerials Clock") == 0) ||
           (strcmp(app_name, "Aerials Timer") == 0);
}

// The rotation the panel should use. Rotation is decided per app only: a screen that does not turn
// (app_rotates false) stays in the normal orientation, whatever the board says; one that turns follows the
// board. An app's lock (Poker keeps its key labels under the keys on top) wins over both until it lets go.
inline Rotation wanted_rotation(Rotation board, bool locked, Rotation lock, bool screen_rotates)
{
    if (locked) {
        return lock;
    }
    return screen_rotates ? board : ROT_0;
}

struct FilterConfig {
    int min_tilt_mg = 500;      // below this much gravity in the screen plane the board counts as lying flat
    int hysteresis_deg = 20;    // beyond the 45 degree half way line before a turn counts
    uint32_t settle_ms = 500;   // the new orientation must hold this long
};

// Picks the rotation that keeps the picture upright from the gravity direction in screen axes.
// down_x points to the right edge of the screen in its normal orientation and down_y to its bottom edge,
// both in milli g, pointing the way gravity pulls (the opposite of what an accelerometer at rest reads).
class Filter {
public:
    explicit Filter(FilterConfig cfg = {}) : _cfg(cfg) {}

    Rotation rotation() const
    {
        return _rot;
    }

    void force(Rotation r)
    {
        _rot = r;
        _has_candidate = false;
    }

    // Feeds one sample. Returns true when the rotation changed.
    bool update(int down_x_mg, int down_y_mg, uint32_t now_ms)
    {
        double planar = std::sqrt((double)down_x_mg * down_x_mg + (double)down_y_mg * down_y_mg);
        if (planar < _cfg.min_tilt_mg) {
            _has_candidate = false;
            return false;
        }
        // 0 degrees: the normal bottom edge is down. 90: the board is turned a quarter clockwise, so its
        // normal right edge is down and the picture must turn a quarter counterclockwise to stay upright.
        double angle = std::atan2((double)down_x_mg, (double)down_y_mg) * 180.0 / M_PI;
        double from_current = wrap(angle + 90.0 * (int)_rot);
        if (std::fabs(from_current) <= 45.0 + _cfg.hysteresis_deg) {
            _has_candidate = false;
            return false;
        }
        Rotation want = nearest(angle);
        if (!_has_candidate || (want != _candidate)) {
            _has_candidate = true;
            _candidate = want;
            _since_ms = now_ms;
            return false;
        }
        if ((uint32_t)(now_ms - _since_ms) < _cfg.settle_ms) {
            return false;
        }
        _rot = want;
        _has_candidate = false;
        return true;
    }

    static Rotation nearest(double angle_deg)
    {
        int quarters = (int)std::lround(-angle_deg / 90.0);
        return (Rotation)(((quarters % 4) + 4) % 4);
    }

private:
    static double wrap(double deg)
    {
        while (deg > 180.0) {
            deg -= 360.0;
        }
        while (deg <= -180.0) {
            deg += 360.0;
        }
        return deg;
    }

    FilterConfig _cfg;
    Rotation _rot = ROT_0;
    bool _has_candidate = false;
    Rotation _candidate = ROT_0;
    uint32_t _since_ms = 0;
};

// Where a touch on the glass lands in the picture. (x, y) is the touch in the normal orientation's
// coordinates, as the touch driver reports it; the result is the point in the rotated picture.
// size is the square screen's side in pixels.
inline void touch_to_picture(Rotation r, int size, int x, int y, int *out_x, int *out_y)
{
    int m = size - 1;
    switch (r) {
    case ROT_90:      // picture turned clockwise: undo with a counterclockwise turn
        *out_x = y;
        *out_y = m - x;
        break;
    case ROT_180:
        *out_x = m - x;
        *out_y = m - y;
        break;
    case ROT_270:
        *out_x = m - y;
        *out_y = x;
        break;
    default:
        *out_x = x;
        *out_y = y;
        break;
    }
}

// Where a picture pixel shows on the glass, in the normal orientation's coordinates (the inverse of
// touch_to_picture).
inline void picture_to_glass(Rotation r, int size, int x, int y, int *out_x, int *out_y)
{
    int m = size - 1;
    switch (r) {
    case ROT_90:
        *out_x = m - y;
        *out_y = x;
        break;
    case ROT_180:
        *out_x = m - x;
        *out_y = m - y;
        break;
    case ROT_270:
        *out_x = y;
        *out_y = m - x;
        break;
    default:
        *out_x = x;
        *out_y = y;
        break;
    }
}

// MADCTL for each rotation on this board. The panel's normal setting is 0xA0 (MY | MV, from the BSP's init
// sequence, matched by the touch flags swap_xy and mirror_y). With MV applied before the mirrors, each
// clockwise quarter turn of the picture steps through 0xA0, 0x00, 0x60, 0xC0, the same cycle as the BSP's
// bsp_display_rotation_set() table.
inline uint8_t madctl_for(Rotation r)
{
    static const uint8_t table[4] = {0xA0, 0x00, 0x60, 0xC0};
    return table[r & 3];
}

// The bsp_display_rotation_t value that sets madctl_for(r). The BSP's table starts at MADCTL 0x00 (its
// ROTATE_0) and steps 0x00, 0x60, 0xC0, 0xA0, so this board's normal setting 0xA0 is its ROTATE_270.
inline int bsp_rotation_for(Rotation r)
{
    return (3 + (int)(r & 3)) % 4;
}

struct TurnConfig {
    uint32_t after_release_ms = 300;   // a turn waits this long after the finger lifts
    uint32_t min_gap_ms = 1000;        // and at least this long after the last turn
};

// Decides when a new wanted rotation reaches the panel, on top of the Filter's settle time: never while a
// finger is on the glass (the point under it would jump mid drag or mid gesture), not right after it lifts,
// and not sooner than min_gap_ms after the last turn, so a board waved around turns at most once a second.
// at_once (the screen's turning changed, or an app took or let go of the lock) skips the two waits but still not while touched.
class TurnGate {
public:
    explicit TurnGate(TurnConfig cfg = {}) : _cfg(cfg) {}

    // Feeds the touch state after each read.
    void touch(bool pressed, uint32_t now_ms)
    {
        if (_pressed && !pressed) {
            _released = true;
            _released_ms = now_ms;
        }
        _pressed = pressed;
    }

    // True when the panel may go from applied to want now. A true answer counts as the turn.
    bool try_turn(Rotation want, Rotation applied, uint32_t now_ms, bool at_once = false)
    {
        if ((want == applied) || _pressed) {
            return false;
        }
        if (!at_once) {
            if (_released && ((uint32_t)(now_ms - _released_ms) < _cfg.after_release_ms)) {
                return false;
            }
            if (_turned && ((uint32_t)(now_ms - _turned_ms) < _cfg.min_gap_ms)) {
                return false;
            }
        }
        _turned = true;
        _turned_ms = now_ms;
        return true;
    }

private:
    TurnConfig _cfg;
    bool _pressed = false;
    bool _released = false;
    uint32_t _released_ms = 0;
    bool _turned = false;
    uint32_t _turned_ms = 0;
};

} // namespace orientation
