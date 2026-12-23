#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "orbit_logic.hpp"

// Orbit Duet's saved state as one short line for NVS (a settings_store string in namespace "orbit", key "scores"):
// the mode, sound off (1) or on (0), then for Symmetric and for Equidistant the top 3 and the last 3 (newest
// first, -1 for none): "O2 0 0 127 112 97 12 4 32 40 31 9 40 -1 -1". The original kept the mode, the mute switch
// and the top 3 of each mode in PlayerPrefs; the last 3 are kept on the board. The first board version wrote
// "O1" with one last score per mode; it still reads. Host tested (test/host/test_orbit.cpp).
namespace orbit {

constexpr const char *SAVE_VERSION = "O2";
constexpr int SAVE_MAX = 128;  // settings_store's longest string
constexpr long SCORE_MAX = 1000000;

inline bool save_text(Mode mode, bool muted, const Scores &sym, const Scores &eq, char *out, size_t len)
{
    int w = snprintf(out, len, "%s %d %d %d %d %d %d %d %d %d %d %d %d %d %d", SAVE_VERSION, (int)mode, muted ? 1 : 0,
                     sym.top[0], sym.top[1], sym.top[2], sym.last[0], sym.last[1], sym.last[2], eq.top[0], eq.top[1],
                     eq.top[2], eq.last[0], eq.last[1], eq.last[2]);
    return (w > 0) && ((size_t)w < len);
}

// Reads n numbers separated by single spaces after the 3 character version; false when the line has more or fewer.
inline bool read_numbers(const char *text, long *v, int n)
{
    const char *p = text + 3;
    for (int i = 0; i < n; i++) {
        char *end = nullptr;
        v[i] = strtol(p, &end, 10);
        if ((end == p) || ((i < n - 1) && (*end != ' ')) || ((i == n - 1) && (*end != '\0'))) {
            return false;
        }
        p = end + 1;
    }
    return true;
}

// False, with the outputs unchanged, for text no version wrote or numbers that make no sense (a top 3 out of
// order, a negative top score, a last score below -1).
inline bool load_text(const char *text, Mode *mode, bool *muted, Scores *sym, Scores *eq)
{
    if ((text == nullptr) || (text[0] != 'O') || ((text[1] != '1') && (text[1] != '2')) || (text[2] != ' ')) {
        return false;
    }
    bool v1 = text[1] == '1';
    const int per_mode = v1 ? 4 : 6;
    const int n = 2 + 2 * per_mode;
    long v[14];
    if (!read_numbers(text, v, n)) {
        return false;
    }
    if ((v[0] < 0) || (v[0] > 1) || (v[1] < 0) || (v[1] > 1)) {
        return false;
    }
    Scores s[2];
    for (int m = 0; m < 2; m++) {
        const long *q = v + 2 + m * per_mode;
        for (int k = 0; k < 3; k++) {
            if ((q[k] < 0) || (q[k] > SCORE_MAX)) {
                return false;
            }
            s[m].top[k] = (int)q[k];
        }
        if ((s[m].top[0] < s[m].top[1]) || (s[m].top[1] < s[m].top[2])) {
            return false;
        }
        for (int k = 0; k < (v1 ? 1 : 3); k++) {
            if ((q[3 + k] < NO_SCORE) || (q[3 + k] > SCORE_MAX)) {
                return false;
            }
            s[m].last[k] = (int)q[3 + k];
        }
        if (v1 && (s[m].last[0] == 0)) {
            s[m].last[0] = NO_SCORE;  // O1 wrote 0 for no last score
        }
    }
    *mode = (Mode)v[0];
    *muted = v[1] != 0;
    *sym = s[0];
    *eq = s[1];
    return true;
}

// Middle's short press: it acts on the release, and only when the press was shorter than LONG_MS. Holding the
// power key powers the board off through the AXP2101, so a long press does nothing here.
class ShortPress {
public:
    static constexpr uint32_t LONG_MS = 700;

    bool update(bool down, uint32_t now_ms)
    {
        if (down && !_down) {
            _down = true;
            _since = now_ms;
            return false;
        }
        if (!down && _down) {
            _down = false;
            return (uint32_t)(now_ms - _since) < LONG_MS;
        }
        return false;
    }

    void reset()
    {
        _down = false;
    }

private:
    bool _down = false;
    uint32_t _since = 0;
};

} // namespace orbit
