#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace esp_brookesia::apps::aerials {

// Plays every item once in random order before any repeats. When a round ends, the next round is shuffled
// again and never starts with the item that just played. prev() and next() walk the play history first, so
// "previous" shows the one before in what was actually played.
class ShuffleOrder {
public:
    explicit ShuffleOrder(uint32_t seed = 1) : _rng(seed ? seed : 1) {}

    void reset(size_t count)
    {
        _count = count;
        _bag.clear();
        _history.clear();
        _pos = -1;
    }

    size_t count() const
    {
        return _count;
    }

    // The item now playing, or -1 before the first next().
    int current() const
    {
        return (_pos >= 0) ? (int)_history[(size_t)_pos] : -1;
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
        size_t item = _bag.back();
        _bag.pop_back();
        _history.push_back(item);
        if (_history.size() > MAX_HISTORY) {
            _history.erase(_history.begin());
        }
        _pos = (int)_history.size() - 1;
        return (int)item;
    }

    // Right after reset(): item plays first (the pinned video), as if next() had picked it, and the rest of
    // the round is shuffled without it.
    void start_with(size_t item)
    {
        if (item >= _count) {
            return;
        }
        refill();
        for (size_t i = 0; i < _bag.size(); i++) {
            if (_bag[i] == item) {
                _bag.erase(_bag.begin() + (long)i);
                break;
            }
        }
        _history.push_back(item);
        if (_history.size() > MAX_HISTORY) {
            _history.erase(_history.begin());
        }
        _pos = (int)_history.size() - 1;
    }

    // Steps back in the play history. At the oldest entry it stays there.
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

    // next() limited to the items accept(item) takes (favorites only): the history first, skipping the others,
    // then the round's next accepted item, the others staying in the round for later. A round with none left
    // starts a new one, which does not begin with the item that just played when another is accepted.
    // -1 (and nothing moves) when no item is accepted.
    template <class Accept>
    int next_if(Accept accept)
    {
        if (_count == 0) {
            return -1;
        }
        for (int p = _pos + 1; p < (int)_history.size(); p++) {
            if (accept(_history[(size_t)p])) {
                _pos = p;
                return (int)_history[(size_t)p];
            }
        }
        int at = take_accepted(accept, false);
        if (at < 0) {
            refill();
            at = take_accepted(accept, true);
        }
        if (at < 0) {
            return -1;
        }
        size_t item = _bag[(size_t)at];
        _bag.erase(_bag.begin() + at);
        // Entries past _pos were all refused: the new item follows the history's end, as next() does.
        _history.push_back(item);
        if (_history.size() > MAX_HISTORY) {
            _history.erase(_history.begin());
        }
        _pos = (int)_history.size() - 1;
        return (int)item;
    }

    // prev() limited to accepted items: the one before in the history that is accepted. With none, the item
    // playing when it is accepted, else next_if().
    template <class Accept>
    int prev_if(Accept accept)
    {
        if (_pos < 0) {
            return next_if(accept);
        }
        for (int p = _pos - 1; p >= 0; p--) {
            if (accept(_history[(size_t)p])) {
                _pos = p;
                return (int)_history[(size_t)p];
            }
        }
        if (accept(_history[(size_t)_pos])) {
            return (int)_history[(size_t)_pos];
        }
        return next_if(accept);
    }

    static constexpr size_t MAX_HISTORY = 200;

private:
    uint32_t rand32()
    {
        // xorshift32: small, fast, and enough to shuffle a playlist.
        _rng ^= _rng << 13;
        _rng ^= _rng >> 17;
        _rng ^= _rng << 5;
        return _rng;
    }

    void refill()
    {
        _bag.resize(_count);
        for (size_t i = 0; i < _count; i++) {
            _bag[i] = i;
        }
        for (size_t i = _count; i > 1; i--) {
            size_t j = rand32() % i;
            size_t t = _bag[i - 1];
            _bag[i - 1] = _bag[j];
            _bag[j] = t;
        }
        // The bag is drawn from the back. Keep the last played item from coming out first.
        if ((_count > 1) && !_history.empty() && (_bag.back() == _history.back())) {
            size_t t = _bag.back();
            _bag.back() = _bag.front();
            _bag.front() = t;
        }
    }

    // The bag's position of the next accepted item (drawn from the back), or -1. fresh: a new round, which skips
    // the item that just played while another is accepted.
    template <class Accept>
    int take_accepted(Accept accept, bool fresh)
    {
        int fallback = -1;
        for (int i = (int)_bag.size() - 1; i >= 0; i--) {
            if (!accept(_bag[(size_t)i])) {
                continue;
            }
            if (fresh && !_history.empty() && (_bag[(size_t)i] == _history.back())) {
                fallback = i;
                continue;
            }
            return i;
        }
        return fallback;
    }

    uint32_t _rng;
    size_t _count = 0;
    std::vector<size_t> _bag;
    std::vector<size_t> _history;
    int _pos = -1;
};

} // namespace esp_brookesia::apps::aerials
