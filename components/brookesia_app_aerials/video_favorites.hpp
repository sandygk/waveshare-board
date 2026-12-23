#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <unistd.h>
#include <vector>
#include "aerials_shuffle.hpp"
#include "psram_alloc.hpp"
#include "video_pin.hpp"

// Video favorites, shared by Aerials Clock and the Timer, apart from the apps so a host test can check them.
//
// The list is one file on the card, favorites.txt in the videos folder: one video file name (no folder) per
// line, so both apps read the same list and it survives a reflash. A missing file means no favorites. Names
// of videos no longer on the card are kept in the file but ignored. The file is written right when the list
// changes, safely: the new list goes to favorites.tmp first, then replaces favorites.txt (FAT's rename does
// not replace a file, so favorites.txt is removed just before). A read that finds only favorites.tmp uses it:
// a save stopped between those two steps, with the new list complete.
//
// The "favorites only" mode is one flag in NVS, namespace "videos", key "fav_only", read by both apps when
// they open. It is in effect only while a favorite is on the card: with none (or when the last one is
// unmarked) both apps go back to all videos and save that.

namespace esp_brookesia::apps::aerials {

constexpr const char *FAV_FILE = "favorites.txt";
constexpr const char *FAV_TMP_FILE = "favorites.tmp";
constexpr size_t FAV_FILE_MAX = 16 * 1024;  // a longer file is read up to here
constexpr const char *FAV_NVS_NAMESPACE = "videos";
constexpr const char *FAV_NVS_KEY_ONLY = "fav_only";

// How long the mode's pill shows, and how long a press on the heart takes to switch the mode.
constexpr int64_t FAV_PILL_SHOW_MS = 2000;
constexpr int64_t HEART_LONG_MS = 600;

class Favorites {
public:
    void clear()
    {
        _text.clear();
        _names.clear();
        _flag.clear();
        _present = 0;
    }

    // Reads the file's text (len bytes; the last line needs no newline). Each line is trimmed of spaces, tabs
    // and \r at both ends; empty lines, repeats and names of PIN_NAME_MAX bytes or more are dropped.
    void parse(const char *text, size_t len)
    {
        clear();
        _text.reserve(len + 512);  // room for a few marks without moving the list
        size_t i = 0;
        while (i < len) {
            size_t end = i;
            while ((end < len) && (text[end] != '\n')) {
                end++;
            }
            size_t a = i;
            size_t b = end;
            while ((a < b) && is_blank(text[a])) {
                a++;
            }
            while ((b > a) && is_blank(text[b - 1])) {
                b--;
            }
            if ((b > a) && (b - a < PIN_NAME_MAX)) {
                add_name(text + a, b - a);
            }
            i = end + 1;
        }
    }

    // Matches the list against the videos on the card: count videos, name_of(i) is video i's file name.
    template <class NameOf>
    void match(int count, NameOf name_of)
    {
        _flag.assign((size_t)((count > 0) ? count : 0), 0);
        _present = 0;
        for (int v = 0; v < count; v++) {
            const char *n = name_of(v);
            if ((n != nullptr) && (find(n) >= 0)) {
                _flag[(size_t)v] = 1;
                _present++;
            }
        }
    }

    bool is_favorite(int index) const
    {
        return (index >= 0) && ((size_t)index < _flag.size()) && (_flag[(size_t)index] != 0);
    }

    // The favorites on the card (names whose video is gone do not count).
    int present() const
    {
        return _present;
    }

    // Every name in the list, those not on the card too.
    int names() const
    {
        return (int)_names.size();
    }

    const char *name(int i) const
    {
        return _text.data() + _names[(size_t)i];
    }

    // Marks video index (file name `name`) as a favorite, or unmarks it. Returns true when it is a favorite
    // now. A video out of range, or a name too long to keep, changes nothing.
    bool toggle(int index, const char *name)
    {
        if ((index < 0) || ((size_t)index >= _flag.size()) || (name == nullptr)) {
            return is_favorite(index);
        }
        size_t n = strlen(name);
        if ((n == 0) || (n >= PIN_NAME_MAX)) {
            return is_favorite(index);
        }
        int at = find(name);
        if (_flag[(size_t)index] != 0) {
            if (at >= 0) {
                _names.erase(_names.begin() + at);
            }
            _flag[(size_t)index] = 0;
            _present--;
            compact_if_needed();
            return false;
        }
        if (at < 0) {
            add_name(name, n);
        }
        _flag[(size_t)index] = 1;
        _present++;
        return true;
    }

    // Reads dir/favorites.txt, or dir/favorites.tmp when only that is there. True when one was read; a
    // missing file leaves no favorites. buf (cap bytes) is where the file is read to.
    bool load(const char *dir, char *buf, size_t cap)
    {
        clear();
        char path[160];
        snprintf(path, sizeof(path), "%s/%s", dir, FAV_FILE);
        FILE *f = fopen(path, "rb");
        if (f == nullptr) {
            snprintf(path, sizeof(path), "%s/%s", dir, FAV_TMP_FILE);
            f = fopen(path, "rb");
        }
        if (f == nullptr) {
            return false;
        }
        size_t len = fread(buf, 1, cap, f);
        fclose(f);
        parse(buf, len);
        return true;
    }

    // Writes the list safely (favorites.tmp, then renamed to favorites.txt). True when it was written.
    bool save(const char *dir) const
    {
        char tmp[160];
        char path[160];
        snprintf(tmp, sizeof(tmp), "%s/%s", dir, FAV_TMP_FILE);
        snprintf(path, sizeof(path), "%s/%s", dir, FAV_FILE);
        FILE *f = fopen(tmp, "wb");
        if (f == nullptr) {
            return false;
        }
        bool ok = true;
        for (int i = 0; ok && (i < names()); i++) {
            ok = (fputs(name(i), f) >= 0) && (fputc('\n', f) != EOF);
        }
        ok = (fflush(f) == 0) && ok;
        ok = (fsync(fileno(f)) == 0) && ok;
        ok = (fclose(f) == 0) && ok;
        if (!ok) {
            unlink(tmp);
            return false;
        }
        unlink(path);
        return rename(tmp, path) == 0;
    }

private:
    static bool is_blank(char c)
    {
        return (c == ' ') || (c == '\t') || (c == '\r');
    }

    int find(const char *name) const
    {
        for (size_t i = 0; i < _names.size(); i++) {
            if (strcmp(_text.data() + _names[i], name) == 0) {
                return (int)i;
            }
        }
        return -1;
    }

    void add_name(const char *s, size_t n)
    {
        std::string_view v(s, n);
        for (size_t i = 0; i < _names.size(); i++) {
            if (v == std::string_view(_text.data() + _names[i])) {
                return;
            }
        }
        _names.push_back((uint32_t)_text.size());
        _text.insert(_text.end(), s, s + n);
        _text.push_back('\0');
    }

    // Unmarked names leave their text behind; once that is most of the buffer it is rebuilt.
    void compact_if_needed()
    {
        size_t used = 0;
        for (uint32_t off : _names) {
            used += strlen(_text.data() + off) + 1;
        }
        if (_text.size() < 2 * used + 1024) {
            return;
        }
        std::vector<char, PsramAllocator<char>> text;
        text.reserve(used + 512);
        for (uint32_t &off : _names) {
            const char *s = _text.data() + off;
            off = (uint32_t)text.size();
            text.insert(text.end(), s, s + strlen(s) + 1);
        }
        _text.swap(text);
    }

    std::vector<char, PsramAllocator<char>> _text;
    std::vector<uint32_t, PsramAllocator<uint32_t>> _names;
    std::vector<uint8_t, PsramAllocator<uint8_t>> _flag;
    int _present = 0;
};

/* ---------- the mode ---------- */

// The mode an app opens in: favorites only needs a favorite on the card. *fell_back is true when the saved
// favorites only had to go back to all videos (the app saves that and shows the All videos pill).
inline bool fav_mode_at_open(bool saved_only, const Favorites &f, bool *fell_back)
{
    bool only = saved_only && (f.present() > 0);
    *fell_back = saved_only && !only;
    return only;
}

// A mode switch (a long press on the heart, or First and Last together). Favorites only with no favorite on
// the card gives all videos.
inline bool fav_mode_switch(bool only, const Favorites &f)
{
    return !only && (f.present() > 0);
}

// After a tap on the heart changed the list: favorites only with no favorite left goes back to all videos
// (*fell_back true: the app saves it and shows the All videos pill).
inline bool fav_mode_after_toggle(bool only, const Favorites &f, bool *fell_back)
{
    *fell_back = only && (f.present() == 0);
    return only && !*fell_back;
}

/* ---------- picks ---------- */

// The next video (next, or a video that ended): in favorites only, the order's next favorite. The video
// playing is never stopped by a change to the list; only the next pick skips a video that is not a favorite
// any more. -1 when there is nothing to play.
inline int fav_next(ShuffleOrder &order, const Favorites &f, bool only)
{
    if (!only) {
        return order.next();
    }
    int v = order.next_if([&](size_t i) {
        return f.is_favorite((int)i);
    });
    return (v >= 0) ? v : order.next();
}

inline int fav_prev(ShuffleOrder &order, const Favorites &f, bool only)
{
    if (!only) {
        return order.prev();
    }
    int v = order.prev_if([&](size_t i) {
        return f.is_favorite((int)i);
    });
    return (v >= 0) ? v : order.prev();
}

// The video an app opens on. Pinned, the saved video, favorite or not. Not pinned, the saved video in all
// videos, or in favorites only when it is a favorite; else the next pick.
// count is the number of videos; the order is reset to it when it starts on the saved video or holds another
// count.
inline int fav_first_video(const VideoPin &pin, ShuffleOrder &order, size_t count, const Favorites &f, bool only)
{
    int saved = pin.index();
    if ((saved >= 0) && ((size_t)saved < count) && (pin.pinned() || !only || f.is_favorite(saved))) {
        order.reset(count);
        order.start_with((size_t)saved);
        return saved;
    }
    if (order.count() != count) {
        order.reset(count);
    }
    return fav_next(order, f, only);
}

/* ---------- the heart's touch ---------- */

// A press on the heart: a tap marks or unmarks the video, a press held HEART_LONG_MS without moving switches
// the mode (once, while the finger is still down; its release then does nothing). Like the pin, it acts only
// when the heart was showing as the finger went down.
class HeartPress {
public:
    // A finger went down; acts: the heart was showing and the finger is on its target.
    void press(bool acts, int64_t now_ms)
    {
        _armed = acts;
        _long_done = false;
        _since = now_ms;
    }

    // The finger is still down; moved: it went further than a tap. True once, when the hold is long enough.
    bool hold(bool moved, int64_t now_ms)
    {
        if (moved) {
            _armed = false;
        }
        if (!_armed || _long_done || ((now_ms - _since) < HEART_LONG_MS)) {
            return false;
        }
        _long_done = true;
        return true;
    }

    // The finger came up; plain_tap: it did not move further than a tap. True when the tap marks or unmarks.
    bool release(bool plain_tap, int64_t now_ms)
    {
        bool tap = _armed && !_long_done && plain_tap && ((now_ms - _since) < HEART_LONG_MS);
        _armed = false;
        _long_done = false;
        return tap;
    }

private:
    bool _armed = false;
    bool _long_done = false;
    int64_t _since = 0;
};

} // namespace esp_brookesia::apps::aerials
