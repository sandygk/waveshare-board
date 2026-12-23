#pragma once

#include <cstdint>
#include "aerials_keys.hpp"
#include "poker_rules.hpp"

namespace poker {

enum class Press : uint8_t { NONE, SHORT, LONG };

// One key's presses, from its debounced level: a short press on release before LONG_MS, a long press once it
// has been held LONG_MS (then its release does nothing). The app passes Middle's long press to nothing: the
// game ignores it (holding the power key powers the board off), so Middle acts on a short press only.
class PressDetector {
public:
    Press update(bool down, uint32_t now_ms)
    {
        if (down && !_down) {
            _down = true;
            _fired = false;
            _since = now_ms;
            return Press::NONE;
        }
        if (!down && _down) {
            _down = false;
            return _fired ? Press::NONE : Press::SHORT;
        }
        if (down && !_fired && ((uint32_t)(now_ms - _since) >= LONG_MS)) {
            _fired = true;
            return Press::LONG;
        }
        return Press::NONE;
    }

    bool down() const
    {
        return _down;
    }

private:
    bool _down = false;
    bool _fired = false;
    uint32_t _since = 0;
};

// The three keys together: First and Last pressed within 100 ms of each other are a chord (the video apps'
// favorites chord, KeyChord), which opens the Continue / New match choice; alone, First and Last count 100 ms
// late so a chord never also folds or raises. Middle goes straight to its press detector.
//
// With the animation test on (CONFIG_POKER_ANIM_TEST), First and Middle together play the match win and Middle
// and Last together the match loss, with the same 100 ms chord timing: then Middle also counts 100 ms late.
struct KeyEvents {
    bool chord = false;      // First and Last
    bool test_win = false;   // First and Middle (the animation test only)
    bool test_loss = false;  // Middle and Last (the animation test only)
    Press press[3] = {Press::NONE, Press::NONE, Press::NONE};
};

// KeyChord for three keys: any two that go down within CHORD_MS of each other are a chord. update returns the
// pair as a bit mask (bit i for key i), or 0. After a chord no key acts until all three are up. level(i) is the
// level key i's own action sees (down CHORD_MS late; a press shorter than that is down for one poll as it comes
// up).
class KeyChord3 {
public:
    static constexpr uint32_t CHORD_MS = esp_brookesia::apps::aerials::KeyChord::CHORD_MS;

    int update(const bool in[3], uint32_t now_ms)
    {
        if (_latched) {
            if (!in[0] && !in[1] && !in[2]) {
                _latched = false;
            }
            for (int k = 0; k < 3; k++) {
                _st[k] = St::UP;
                _out[k] = false;
                _raw[k] = in[k];
            }
            return 0;
        }
        int pair = 0;
        for (int k = 0; (k < 3) && !pair; k++) {
            bool rise = in[k] && !_raw[k];
            bool fall = !in[k] && _raw[k];
            switch (_st[k]) {
            case St::UP:
            case St::TAP:
                _st[k] = St::UP;
                if (rise) {
                    for (int j = 0; j < 3; j++) {
                        if ((j != k) && (_st[j] == St::WAIT)) {
                            pair = (1 << k) | (1 << j);
                        }
                    }
                    if (!pair) {
                        _st[k] = St::WAIT;
                        _since[k] = now_ms;
                    }
                }
                break;
            case St::WAIT:
                if (fall) {
                    _st[k] = St::TAP;
                } else if ((uint32_t)(now_ms - _since[k]) >= CHORD_MS) {
                    _st[k] = St::DOWN;
                }
                break;
            case St::DOWN:
                if (fall) {
                    _st[k] = St::UP;
                }
                break;
            }
            _raw[k] = in[k];
        }
        if (pair) {
            _latched = true;
            for (int k = 0; k < 3; k++) {
                _st[k] = St::UP;
                _out[k] = false;
                _raw[k] = in[k];
            }
            return pair;
        }
        for (int k = 0; k < 3; k++) {
            _out[k] = (_st[k] == St::DOWN) || (_st[k] == St::TAP);
        }
        return 0;
    }

    bool level(int k) const
    {
        return _out[k];
    }

private:
    enum class St : uint8_t { UP, WAIT, DOWN, TAP };

    St _st[3] = {St::UP, St::UP, St::UP};
    uint32_t _since[3] = {0, 0, 0};
    bool _raw[3] = {false, false, false};
    bool _out[3] = {false, false, false};
    bool _latched = false;
};

class PokerKeys {
public:
    explicit PokerKeys(bool anim_test = false) : _anim_test(anim_test)
    {
    }

    void reset()
    {
        *this = PokerKeys(_anim_test);
    }

    KeyEvents update(const bool down[3], uint32_t now_ms)
    {
        KeyEvents e;
        bool level[3];
        if (_anim_test) {
            int pair = _chord3.update(down, now_ms);
            e.chord = (pair == 5);
            e.test_win = (pair == 3);
            e.test_loss = (pair == 6);
            for (int i = 0; i < 3; i++) {
                level[i] = _chord3.level(i);
            }
        } else {
            e.chord = _chord.update(down[0], down[2], now_ms);
            level[0] = _chord.first();
            level[1] = down[1];
            level[2] = _chord.last();
        }
        for (int i = 0; i < 3; i++) {
            e.press[i] = _press[i].update(level[i], now_ms);
        }
        return e;
    }

private:
    bool _anim_test = false;
    esp_brookesia::apps::aerials::KeyChord _chord;
    KeyChord3 _chord3;
    PressDetector _press[3];
};

} // namespace poker
