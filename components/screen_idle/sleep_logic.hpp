#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

// What the board keeps over a power off, and how it comes back. Host tested (test/host/test_sleep.cpp).
//
// When the board goes to sleep (idle or a short press of Middle) it powers off through the AXP2101. Just
// before that it saves a set or paused Timer in flash (NVS), with the keys' resting levels. At the next
// boot the Timer is read once and erased from flash at once, before it opens, so it comes back after that
// power off only: a power off that saved nothing (holding the power key, an empty battery) brings back
// nothing, not an older Timer. The resting levels are kept (they are the board's, not a state), so a key
// still held at boot reads as held instead of being taken for its rest.
namespace sleep_logic {

constexpr int KEY_COUNT = 3;
constexpr int KEY_GPIOS[KEY_COUNT] = {0, 16, 18};  // First, Middle, Last: screen_idle's key order
constexpr int MIDDLE = 1;
constexpr int LAST = 2;

// The key whose press turned the board on (it reads as up until released), or none.
constexpr int WAKE_NONE = -1;

// A Timer that was set or paused when the board powered off.
struct TimerSave {
    bool paused = false;       // false: set, it shows its full time
    int full_minutes = 0;      // 1..99
    int64_t remaining_ms = 0;  // the time left; the full time when set
};

constexpr int MIN_MINUTES = 1;
constexpr int MAX_MINUTES = 99;

// FNV-1a over a record's bytes before its check field.
inline uint32_t bytes_check(const void *rec, size_t len)
{
    const uint8_t *p = (const uint8_t *)rec;
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++) {
        h = (h ^ p[i]) * 16777619u;
    }
    return h;
}

// The saved Timer, as stored in flash under TIMER_KEY.
struct TimerRecord {
    uint32_t magic;
    uint8_t paused;
    uint8_t full_minutes;
    uint8_t pad[2];
    uint32_t remaining_ms;
    uint32_t check;
};

// The keys' resting levels, as stored under KEYS_KEY.
struct KeysRecord {
    uint32_t magic;
    uint8_t resting[KEY_COUNT];
    uint8_t pad;
    uint32_t check;
};

constexpr uint32_t TIMER_MAGIC = 0x54494D31;  // "TIM1"
constexpr uint32_t KEYS_MAGIC = 0x4B455931;   // "KEY1"
constexpr const char *TIMER_KEY = "timer";
constexpr const char *KEYS_KEY = "keys";

inline TimerRecord make_timer_record(const TimerSave &timer)
{
    TimerRecord r;
    memset(&r, 0, sizeof(r));  // the padding too: the check covers every byte
    r.magic = TIMER_MAGIC;
    int minutes = timer.full_minutes;
    minutes = (minutes < MIN_MINUTES) ? MIN_MINUTES : ((minutes > MAX_MINUTES) ? MAX_MINUTES : minutes);
    int64_t full_ms = (int64_t)minutes * 60 * 1000;
    int64_t left = timer.paused ? timer.remaining_ms : full_ms;
    left = (left < 0) ? 0 : ((left > full_ms) ? full_ms : left);
    r.paused = timer.paused ? 1 : 0;
    r.full_minutes = (uint8_t)minutes;
    r.remaining_ms = (uint32_t)left;
    r.check = bytes_check(&r, offsetof(TimerRecord, check));
    return r;
}

// A paused Timer with nothing left opens set at its full time. False for a record no save wrote.
inline bool read_timer_record(const TimerRecord &r, TimerSave *out)
{
    if ((r.magic != TIMER_MAGIC) || (r.check != bytes_check(&r, offsetof(TimerRecord, check))) ||
        (r.full_minutes < MIN_MINUTES) || (r.full_minutes > MAX_MINUTES)) {
        return false;
    }
    int64_t full_ms = (int64_t)r.full_minutes * 60 * 1000;
    int64_t left = (r.remaining_ms > full_ms) ? full_ms : (int64_t)r.remaining_ms;
    out->full_minutes = r.full_minutes;
    out->paused = (r.paused != 0) && (left > 0);
    out->remaining_ms = out->paused ? left : full_ms;
    return true;
}

inline KeysRecord make_keys_record(const int resting[KEY_COUNT])
{
    KeysRecord r;
    memset(&r, 0, sizeof(r));
    r.magic = KEYS_MAGIC;
    for (int i = 0; i < KEY_COUNT; i++) {
        r.resting[i] = (resting[i] != 0) ? 1 : 0;
    }
    r.check = bytes_check(&r, offsetof(KeysRecord, check));
    return r;
}

inline bool read_keys_record(const KeysRecord &r, int out[KEY_COUNT])
{
    if ((r.magic != KEYS_MAGIC) || (r.check != bytes_check(&r, offsetof(KeysRecord, check)))) {
        return false;
    }
    for (int i = 0; i < KEY_COUNT; i++) {
        out[i] = r.resting[i] ? 1 : 0;
    }
    return true;
}

// The flash behind the saved state: NVS on the board (main/board_sleep.cpp), a map in the host tests.
class Store {
public:
    virtual ~Store() = default;
    // Reads the blob under key into buf. False when there is none or its size is not len.
    virtual bool read(const char *key, void *buf, size_t len) = 0;
    // True once the blob is in flash for good (committed).
    virtual bool write(const char *key, const void *buf, size_t len) = 0;
    // True once the key is gone from flash, also when it was never there.
    virtual bool erase(const char *key) = 0;
};

struct PowerOffSave {
    bool timer_saved = false;  // a Timer is in flash for the next boot
    bool cleared = false;      // no Timer: flash holds none (an older one erased)
    bool keys_saved = false;
};

// Just before the power off. timer: nullptr when no Timer is set or paused; flash then holds none, so the
// next boot brings back nothing.
inline PowerOffSave save_before_power_off(Store &store, const int resting[KEY_COUNT], const TimerSave *timer)
{
    PowerOffSave out;
    if (timer != nullptr) {
        TimerRecord r = make_timer_record(*timer);
        out.timer_saved = store.write(TIMER_KEY, &r, sizeof(r));
    } else {
        out.cleared = store.erase(TIMER_KEY);
    }
    KeysRecord k = make_keys_record(resting);
    out.keys_saved = store.write(KEYS_KEY, &k, sizeof(k));
    return out;
}

struct BootState {
    bool has_timer = false;    // a Timer to open again, once
    TimerSave timer;
    bool found_timer = false;  // flash held a good one (also when it could not be erased, and is then dropped)
    bool erased = true;        // flash holds no Timer now
    bool resting_known = false;
    int resting[KEY_COUNT] = {1, 1, 1};
};

// Once at boot, before the Timer opens: reads the saved Timer and erases it from flash right away. A Timer
// that could not be erased is not opened either, so it can never come back twice.
inline BootState take_at_boot(Store &store)
{
    BootState out;
    TimerRecord r;
    memset(&r, 0, sizeof(r));
    TimerSave t;
    out.found_timer = store.read(TIMER_KEY, &r, sizeof(r)) && read_timer_record(r, &t);
    // Every boot, also when the blob was damaged or of another size: nothing old stays behind.
    out.erased = store.erase(TIMER_KEY);
    if (out.found_timer && out.erased) {
        out.has_timer = true;
        out.timer = t;
    }
    KeysRecord k;
    memset(&k, 0, sizeof(k));
    if (store.read(KEYS_KEY, &k, sizeof(k))) {
        out.resting_known = read_keys_record(k, out.resting);
    }
    return out;
}

// The board only goes to sleep with every key at rest, so the levels read then are the resting ones.
inline bool keys_at_rest(const bool down[KEY_COUNT])
{
    for (int i = 0; i < KEY_COUNT; i++) {
        if (down[i]) {
            return false;
        }
    }
    return true;
}

// Hibernate: on USB power after a day idle (screen_idle's USB rule) the board goes to the ESP32-S3's deep sleep,
// the deepest sleep that stays down while VBUS is there (an AXP2101 power off does not stick on USB: the board comes
// straight back on, which is the restart it used to do). The same save as a power off comes first (the Timer and
// the keys' resting levels in NVS), so a wake is a boot that brings back the same things. It wakes on Middle
// (GPIO16, the power key, through ext0) or Last (GPIO18, through ext1), each at the level opposite its rest. First
// (GPIO0) is left out: it is the chip's boot strapping pin, and held low at a reset it starts the ROM downloader.
// A timer wakes it every HIBERNATE_CHECK_MS to look at VBUS: still there, it sleeps again at once; gone, the board
// powers off as on battery.
constexpr uint32_t HIBERNATE_CHECK_MS = 15 * 60 * 1000;

// Kept in RTC memory over the deep sleep (main/board_sleep.cpp), so it must stay a plain struct: a default member
// initializer would give it a constructor that runs at every boot, and the timer wake would sleep again with the
// defaults instead of the levels it went to sleep with.
struct WakePlan {
    int ext0_gpio;        // Middle
    int ext0_level;       // the level that wakes
    uint64_t ext1_mask;   // Last
    bool ext1_high;       // true: ESP_EXT1_WAKEUP_ANY_HIGH, false: ANY_LOW
};

inline WakePlan hibernate_wake_plan(const int resting[KEY_COUNT])
{
    WakePlan p = {};
    p.ext0_gpio = KEY_GPIOS[MIDDLE];
    p.ext0_level = (resting[MIDDLE] != 0) ? 0 : 1;
    p.ext1_mask = 1ULL << KEY_GPIOS[LAST];
    p.ext1_high = (resting[LAST] == 0);
    return p;
}

// The key that woke the board from hibernate: ext0 is Middle, ext1 Last (by its status bits). WAKE_NONE for the
// timer or anything else.
inline int hibernate_wake_key(bool by_ext0, bool by_ext1, uint64_t ext1_status)
{
    if (by_ext0) {
        return MIDDLE;
    }
    if (by_ext1 && (ext1_status & (1ULL << KEY_GPIOS[LAST]))) {
        return LAST;
    }
    return WAKE_NONE;
}

// After the hibernate timer woke the board, before anything else starts.
enum class TimerWake {
    SLEEP_AGAIN,  // VBUS still good: back to deep sleep at once
    POWER_OFF,    // VBUS gone: the battery rule, power off through the AXP2101
    BOOT,         // the power could not be read: boot as usual, the idle rules take over
};

inline TimerWake after_timer_wake(bool read_ok, bool usb_power)
{
    if (!read_ok) {
        return TimerWake::BOOT;
    }
    return usb_power ? TimerWake::SLEEP_AGAIN : TimerWake::POWER_OFF;
}

} // namespace sleep_logic
