#pragma once

#include <cctype>
#include <cstddef>
#include <string_view>

namespace esp_brookesia::apps::aerials {

// Compare mode: when /sdcard/compare holds .mjpeg files, Aerials plays only those, in file name order, each
// one looping until next or previous steps to another.

// A file the compare folder plays: a .mjpeg or .mjpg name (any case) that is not hidden.
inline bool is_compare_file(std::string_view name)
{
    if (name.empty() || (name.front() == '.')) {
        return false;
    }
    auto ends_with = [&](std::string_view ext) {
        if (name.size() <= ext.size()) {
            return false;
        }
        std::string_view tail = name.substr(name.size() - ext.size());
        for (size_t i = 0; i < ext.size(); i++) {
            if (tolower((unsigned char)tail[i]) != ext[i]) {
                return false;
            }
        }
        return true;
    };
    return ends_with(".mjpeg") || ends_with(".mjpg");
}

// File name order: ignoring case, and byte order when two names differ only in case, so the order never
// depends on what the card's directory listing returns first.
inline bool compare_name_less(std::string_view a, std::string_view b)
{
    size_t n = (a.size() < b.size()) ? a.size() : b.size();
    for (size_t i = 0; i < n; i++) {
        int ca = tolower((unsigned char)a[i]);
        int cb = tolower((unsigned char)b[i]);
        if (ca != cb) {
            return ca < cb;
        }
    }
    if (a.size() != b.size()) {
        return a.size() < b.size();
    }
    return a < b;
}

// Steps through items 0..count-1 in order; next() after the last is the first and prev() before the first
// is the last.
class StepOrder {
public:
    void reset(size_t count)
    {
        _count = count;
        _pos = -1;
    }

    size_t count() const
    {
        return _count;
    }

    // The item now playing, or -1 before the first next().
    int current() const
    {
        return _pos;
    }

    int next()
    {
        if (_count == 0) {
            return -1;
        }
        _pos = (_pos + 1 >= (int)_count) ? 0 : _pos + 1;
        return _pos;
    }

    int prev()
    {
        if (_count == 0) {
            return -1;
        }
        _pos = (_pos <= 0) ? (int)_count - 1 : _pos - 1;
        return _pos;
    }

private:
    size_t _count = 0;
    int _pos = -1;
};

} // namespace esp_brookesia::apps::aerials
