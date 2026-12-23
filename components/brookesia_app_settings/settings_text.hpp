#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>

// Text the Settings pages show, kept free of ESP-IDF so the host tests can check it.
namespace settings_text {

// Signal strength in words, with the same steps as the status bar's Wi-Fi icon (3, 2 or 1 bar).
inline const char *signal_word(int rssi)
{
    if (rssi >= -60) {
        return "Strong";
    }
    if (rssi >= -70) {
        return "Good";
    }
    return "Weak";
}

// "61 KB" below 1 MB, "7.8 MB" from there (binary units, one decimal, rounded down).
inline void format_size(size_t bytes, char *buf, size_t n)
{
    constexpr size_t MB = 1024 * 1024;
    if (bytes < MB) {
        snprintf(buf, n, "%u KB", (unsigned)(bytes / 1024));
        return;
    }
    unsigned tenths = (unsigned)((bytes * 10) / MB);
    snprintf(buf, n, "%u.%u MB", tenths / 10, tenths % 10);
}

// "45 s", "12 min", "3 h 05 min", "2 d 4 h".
inline void format_uptime(int64_t seconds, char *buf, size_t n)
{
    if (seconds < 0) {
        seconds = 0;
    }
    if (seconds < 60) {
        snprintf(buf, n, "%d s", (int)seconds);
    } else if (seconds < 3600) {
        snprintf(buf, n, "%d min", (int)(seconds / 60));
    } else if (seconds < 86400) {
        snprintf(buf, n, "%d h %02d min", (int)(seconds / 3600), (int)((seconds % 3600) / 60));
    } else {
        snprintf(buf, n, "%d d %d h", (int)(seconds / 86400), (int)((seconds % 86400) / 3600));
    }
}

// The chip revision as ESP-IDF numbers it (major * 100 + minor), as "v0.2".
inline void format_revision(int revision, char *buf, size_t n)
{
    snprintf(buf, n, "v%d.%d", revision / 100, revision % 100);
}

} // namespace settings_text
