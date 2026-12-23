#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace esp_brookesia::apps::photos {

// The order photos show in: every photo once in random order before any repeats, then a new shuffle that
// never starts with the photo that just showed. prev() steps back through what actually showed, and next()
// after prev() walks forward through that same history before it draws a new photo. peek_next() says what
// next() will return without moving, so the next photo can be decoded before its turn. Host tested
// (test/host/test_photos.cpp). Alloc lets the device keep the lists in PSRAM.
template <typename Alloc = std::allocator<uint32_t>>
class PhotoOrder {
public:
    static constexpr size_t MAX_HISTORY = 500;

    explicit PhotoOrder(uint32_t seed = 1) : _rng(seed ? seed : 1) {}

    void reset(size_t count)
    {
        _count = count;
        _bag.clear();
        _history.clear();
        _pos = -1;
    }

    // Frees the lists (the app closing).
    void release()
    {
        reset(0);
        _bag.shrink_to_fit();
        _history.shrink_to_fit();
    }

    size_t count() const
    {
        return _count;
    }

    // The photo on screen, or -1 before the first next().
    int current() const
    {
        return (_pos >= 0) ? (int)_history[(size_t)_pos] : -1;
    }

    int peek_next()
    {
        if (_count == 0) {
            return -1;
        }
        if (_pos + 1 < (int)_history.size()) {
            return (int)_history[(size_t)_pos + 1];
        }
        if (_bag.empty()) {
            refill();
        }
        return (int)_bag.back();
    }

    int next()
    {
        if (_count == 0) {
            return -1;
        }
        if (_pos + 1 < (int)_history.size()) {
            _pos++;
            return (int)_history[(size_t)_pos];
        }
        if (_bag.empty()) {
            refill();
        }
        uint32_t item = _bag.back();
        _bag.pop_back();
        _history.push_back(item);
        if (_history.size() > MAX_HISTORY) {
            _history.erase(_history.begin());
        }
        _pos = (int)_history.size() - 1;
        return (int)item;
    }

    // What prev() will return without moving: the photo before the current one, or the current one at the
    // oldest entry.
    int peek_prev() const
    {
        if (_pos < 0) {
            return -1;
        }
        return (int)_history[(size_t)((_pos > 0) ? _pos - 1 : 0)];
    }

    // Steps back in the history. At the oldest entry it stays there. Before the first next() it is next().
    int prev()
    {
        if (_pos < 0) {
            return next();
        }
        if (_pos > 0) {
            _pos--;
        }
        return (int)_history[(size_t)_pos];
    }

private:
    uint32_t rand32()
    {
        // xorshift32, as the Aerials shuffle.
        _rng ^= _rng << 13;
        _rng ^= _rng >> 17;
        _rng ^= _rng << 5;
        return _rng;
    }

    void refill()
    {
        _bag.resize(_count);
        for (size_t i = 0; i < _count; i++) {
            _bag[i] = (uint32_t)i;
        }
        for (size_t i = _count; i > 1; i--) {
            size_t j = rand32() % i;
            uint32_t t = _bag[i - 1];
            _bag[i - 1] = _bag[j];
            _bag[j] = t;
        }
        // The bag is drawn from the back: keep the photo that just showed from coming out first.
        if ((_count > 1) && !_history.empty() && (_bag.back() == _history.back())) {
            uint32_t t = _bag.back();
            _bag.back() = _bag.front();
            _bag.front() = t;
        }
    }

    uint32_t _rng;
    size_t _count = 0;
    std::vector<uint32_t, Alloc> _bag;
    std::vector<uint32_t, Alloc> _history;
    int _pos = -1;
};

} // namespace esp_brookesia::apps::photos
