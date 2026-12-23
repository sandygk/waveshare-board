#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

// The Wi-Fi picker's logic, kept free of ESP-IDF so the host tests can check it: the scan list (dedupe by
// name, strongest first, capped), the saved networks (add, forget, the oldest goes when full), which network
// to try at boot, and what a disconnect reason means for the person who typed the password.
namespace wifi_networks {

constexpr size_t SSID_MAX = 32;
constexpr size_t PASSWORD_MAX = 64;
// Networks the Wi-Fi page lists.
constexpr size_t SCAN_CAP = 20;
// Networks kept while reading the driver's scan records, before dedupe and the cap.
constexpr size_t SCAN_RAW_CAP = 32;
// Networks remembered in NVS (the built in one from wifi.local is not counted).
constexpr size_t SAVED_CAP = 8;
// Saved networks plus the built in one.
constexpr size_t CANDIDATE_CAP = SAVED_CAP + 1;

// ESP-IDF's wifi_auth_mode_t values this file needs (esp_wifi_types_generic.h, IDF 5.5).
constexpr uint8_t AUTH_OPEN = 0;
constexpr uint8_t AUTH_WEP = 1;
constexpr uint8_t AUTH_WPA2_PSK = 3;
constexpr uint8_t AUTH_OWE = 9;

enum class Security : uint8_t {
    OPEN,       // no password (open or OWE)
    PASSWORD,   // WEP, WPA, WPA2, WPA3 personal
    ENTERPRISE, // WPA enterprise: not supported, left off the list
};

// One network from a scan.
struct Network {
    char ssid[SSID_MAX + 1];
    int8_t rssi;
    Security security;
    uint8_t authmode; // the driver's wifi_auth_mode_t
};

// One remembered network. Also the NVS blob, so keep the layout stable (version first).
struct Saved {
    uint8_t version;
    uint8_t authmode;
    uint8_t builtin; // 1 for the wifi.local network (never stored in NVS)
    uint8_t reserved;
    uint32_t last_used; // higher is more recent; 0 with an empty ssid is a free slot
    char ssid[SSID_MAX + 1];
    char password[PASSWORD_MAX + 1];
};

constexpr uint8_t SAVED_VERSION = 1;

// Why a connect failed, in the words the page shows.
enum class Failure : uint8_t {
    NONE,
    WRONG_PASSWORD,
    NOT_FOUND,
    TIMEOUT,
    UNSUPPORTED,
    OTHER,
};

inline const char *failure_text(Failure f)
{
    switch (f) {
    case Failure::NONE:
        return "Connected";
    case Failure::WRONG_PASSWORD:
        return "Wrong password";
    case Failure::NOT_FOUND:
        return "Network not found";
    case Failure::TIMEOUT:
        return "Timed out";
    case Failure::UNSUPPORTED:
        return "Security not supported";
    case Failure::OTHER:
    default:
        return "Could not connect";
    }
}

// Maps a WIFI_EVENT_STA_DISCONNECTED reason (wifi_err_reason_t) to a Failure. With no password given, a
// handshake failure is not a wrong password.
inline Failure failure_from_reason(int reason, bool password_given)
{
    switch (reason) {
    case 14:  // WIFI_REASON_MIC_FAILURE
    case 15:  // WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT
    case 202: // WIFI_REASON_AUTH_FAIL
    case 204: // WIFI_REASON_HANDSHAKE_TIMEOUT
        return password_given ? Failure::WRONG_PASSWORD : Failure::OTHER;
    case 201: // WIFI_REASON_NO_AP_FOUND
    case 212: // WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD
        return Failure::NOT_FOUND;
    case 210: // WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY
    case 211: // WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD
        return Failure::UNSUPPORTED;
    case 39:  // WIFI_REASON_TIMEOUT
    case 200: // WIFI_REASON_BEACON_TIMEOUT
        return Failure::TIMEOUT;
    default:
        return Failure::OTHER;
    }
}

inline bool is_hex(char c)
{
    return ((c >= '0') && (c <= '9')) || ((c >= 'a') && (c <= 'f')) || ((c >= 'A') && (c <= 'F'));
}

inline bool all_hex(const char *s, size_t n)
{
    for (size_t i = 0; i < n; ++i) {
        if (!is_hex(s[i])) {
            return false;
        }
    }
    return true;
}

// A password the driver can use: WPA takes 8 to 63 characters or 64 hex digits, WEP 5 or 13 characters or
// 10 or 26 hex digits.
inline bool password_ok(const char *password, uint8_t authmode)
{
    if (password == nullptr) {
        return false;
    }
    size_t n = strnlen(password, PASSWORD_MAX + 1);
    if (authmode == AUTH_WEP) {
        return (n == 5) || (n == 13) || (((n == 10) || (n == 26)) && all_hex(password, n));
    }
    if ((n >= 8) && (n <= 63)) {
        return true;
    }
    return (n == 64) && all_hex(password, n);
}

inline bool same_ssid(const char *a, const char *b)
{
    return strncmp(a, b, SSID_MAX) == 0;
}

inline void copy_ssid(char *dst, const char *src)
{
    size_t n = strnlen(src, SSID_MAX);
    memcpy(dst, src, n);
    dst[n] = '\0';
}

// Adds one scan record to raw (n records, room for cap). A name already there keeps the stronger signal;
// a full list drops its weakest record for a stronger one. Hidden networks (no name) and enterprise
// networks are skipped.
inline void add_scan_result(Network *raw, size_t &n, size_t cap, const Network &x)
{
    if ((x.ssid[0] == '\0') || (x.security == Security::ENTERPRISE)) {
        return;
    }
    for (size_t i = 0; i < n; ++i) {
        if (same_ssid(raw[i].ssid, x.ssid)) {
            if (x.rssi > raw[i].rssi) {
                raw[i] = x;
            }
            return;
        }
    }
    if (n < cap) {
        raw[n++] = x;
        return;
    }
    size_t weakest = 0;
    for (size_t i = 1; i < n; ++i) {
        if (raw[i].rssi < raw[weakest].rssi) {
            weakest = i;
        }
    }
    if (x.rssi > raw[weakest].rssi) {
        raw[weakest] = x;
    }
}

// Strongest first; equal signals by name, so the order does not jump between scans.
inline bool stronger(const Network &a, const Network &b)
{
    if (a.rssi != b.rssi) {
        return a.rssi > b.rssi;
    }
    return strncmp(a.ssid, b.ssid, SSID_MAX) < 0;
}

// Dedupes list by name (keeping the strongest record), sorts it strongest first and keeps at most cap.
// Returns the new count.
inline size_t sort_and_dedupe(Network *list, size_t n, size_t cap)
{
    size_t kept = 0;
    for (size_t i = 0; i < n; ++i) {
        Network x = list[i];
        add_scan_result(list, kept, n, x);
    }
    for (size_t i = 1; i < kept; ++i) {
        Network x = list[i];
        size_t j = i;
        while ((j > 0) && stronger(x, list[j - 1])) {
            list[j] = list[j - 1];
            --j;
        }
        list[j] = x;
    }
    return (kept < cap) ? kept : cap;
}

inline bool slot_used(const Saved &s)
{
    return s.ssid[0] != '\0';
}

inline int find_saved(const Saved *saved, size_t n, const char *ssid)
{
    for (size_t i = 0; i < n; ++i) {
        if (slot_used(saved[i]) && same_ssid(saved[i].ssid, ssid)) {
            return (int)i;
        }
    }
    return -1;
}

inline uint32_t next_use(const Saved *saved, size_t n)
{
    uint32_t most = 0;
    for (size_t i = 0; i < n; ++i) {
        if (slot_used(saved[i]) && (saved[i].last_used > most)) {
            most = saved[i].last_used;
        }
    }
    return most + 1;
}

// Remembers a network that connected: updates its slot, or takes a free one, or replaces the one used
// longest ago. Returns the slot written.
inline int remember(Saved *saved, size_t n, const char *ssid, const char *password, uint8_t authmode)
{
    if ((n == 0) || (ssid == nullptr) || (ssid[0] == '\0')) {
        return -1;
    }
    uint32_t use = next_use(saved, n);
    int slot = find_saved(saved, n, ssid);
    if (slot < 0) {
        for (size_t i = 0; i < n; ++i) {
            if (!slot_used(saved[i])) {
                slot = (int)i;
                break;
            }
        }
    }
    if (slot < 0) {
        slot = 0;
        for (size_t i = 1; i < n; ++i) {
            if (saved[i].last_used < saved[slot].last_used) {
                slot = (int)i;
            }
        }
    }
    Saved &s = saved[slot];
    memset(&s, 0, sizeof(s));
    s.version = SAVED_VERSION;
    s.authmode = authmode;
    s.last_used = use;
    copy_ssid(s.ssid, ssid);
    if (password != nullptr) {
        size_t len = strnlen(password, PASSWORD_MAX);
        memcpy(s.password, password, len);
    }
    return slot;
}

// Forgets a saved network: the slot is wiped (password included). Returns the slot, or -1.
inline int forget(Saved *saved, size_t n, const char *ssid)
{
    int slot = find_saved(saved, n, ssid);
    if (slot >= 0) {
        memset(&saved[slot], 0, sizeof(Saved));
    }
    return slot;
}

// The networks to try: every saved one, then the built in one unless a saved network has its name (a
// password typed on the board wins over the built in one). Returns the count written to out.
inline size_t build_candidates(
    const Saved *saved, size_t n, const char *builtin_ssid, const char *builtin_password, Saved *out, size_t cap)
{
    size_t count = 0;
    for (size_t i = 0; (i < n) && (count < cap); ++i) {
        if (slot_used(saved[i])) {
            out[count++] = saved[i];
        }
    }
    if ((builtin_ssid != nullptr) && (builtin_ssid[0] != '\0') && (count < cap) &&
            (find_saved(out, count, builtin_ssid) < 0)) {
        Saved &b = out[count++];
        memset(&b, 0, sizeof(b));
        b.version = SAVED_VERSION;
        b.authmode = AUTH_WPA2_PSK;
        b.builtin = 1;
        copy_ssid(b.ssid, builtin_ssid);
        if (builtin_password != nullptr) {
            memcpy(b.password, builtin_password, strnlen(builtin_password, PASSWORD_MAX));
        }
    }
    return count;
}

// Signal of ssid in the scan, or INT16_MIN when it was not seen.
inline int16_t seen_rssi(const Network *scan, size_t scan_n, const char *ssid)
{
    for (size_t i = 0; i < scan_n; ++i) {
        if (same_ssid(scan[i].ssid, ssid)) {
            return scan[i].rssi;
        }
    }
    return INT16_MIN;
}

// The order to try candidates in: the ones the scan saw, strongest first, then the rest, most recently
// used first (a scan can miss a network, so they still get a try). Writes candidate indexes to order and
// returns how many; visible gets how many of them the scan saw.
inline size_t rank_candidates(
    const Saved *cands, size_t n, const Network *scan, size_t scan_n, uint8_t *order, size_t &visible)
{
    size_t count = 0;
    visible = 0;
    for (size_t i = 0; i < n; ++i) {
        if (slot_used(cands[i])) {
            order[count++] = (uint8_t)i;
        }
    }
    auto key_less = [&](uint8_t a, uint8_t b) {
        int16_t ra = seen_rssi(scan, scan_n, cands[a].ssid);
        int16_t rb = seen_rssi(scan, scan_n, cands[b].ssid);
        if (ra != rb) {
            return ra > rb;
        }
        if (cands[a].last_used != cands[b].last_used) {
            return cands[a].last_used > cands[b].last_used;
        }
        return a < b;
    };
    for (size_t i = 1; i < count; ++i) {
        uint8_t x = order[i];
        size_t j = i;
        while ((j > 0) && key_less(x, order[j - 1])) {
            order[j] = order[j - 1];
            --j;
        }
        order[j] = x;
    }
    for (size_t i = 0; i < count; ++i) {
        if (seen_rssi(scan, scan_n, cands[order[i]].ssid) != INT16_MIN) {
            visible++;
        }
    }
    return count;
}

} // namespace wifi_networks
