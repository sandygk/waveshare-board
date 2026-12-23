#pragma once

#include <cstddef>
#include <cstdint>
#include "wifi_networks.hpp"

namespace esp_brookesia::systems::phone {
class Phone;
}

// The Wi-Fi station. One task owns the radio: it connects at boot to the strongest remembered network
// (the wifi.local one when nothing else is saved), keeps the status bar icon current, and runs the scans,
// connects and forgets the Settings app asks for. The calls below only copy data in or out under a mutex,
// so they are safe from the LVGL task (whose stack is in PSRAM: NVS writes happen on the Wi-Fi task).
// Network names and passwords are never logged.

void wifi_station_start(esp_brookesia::systems::phone::Phone *phone);

namespace wifi_station {

enum class Link : uint8_t {
    OFF,           // Wi-Fi did not start
    NOT_CONNECTED, // started, no network (waiting to retry)
    CONNECTING,
    CONNECTED,
};

// The last connect the person asked for on the Wi-Fi page.
enum class Attempt : uint8_t {
    NONE,
    CONNECTING,
    CONNECTED,
    FAILED,
};

struct Status {
    Link link;
    char ssid[wifi_networks::SSID_MAX + 1]; // connected or being connected to
    int8_t rssi;
    uint32_t ip; // IPv4 in network order, 0 when none
    bool scanning;
    uint32_t scan_gen;  // changes when the scan list changes
    uint32_t saved_gen; // changes when the saved list changes

    uint32_t attempt_id; // changes with every connect asked for
    Attempt attempt;
    wifi_networks::Failure failure;
    char attempt_ssid[wifi_networks::SSID_MAX + 1];
    char fallback_ssid[wifi_networks::SSID_MAX + 1]; // network it went back to after a failure, or ""
};

// One saved network as the page lists it: no password.
struct SavedName {
    char ssid[wifi_networks::SSID_MAX + 1];
    bool builtin;
};

void get_status(Status *out);

// The last scan, strongest first. Returns the count (at most cap).
size_t get_networks(wifi_networks::Network *out, size_t cap);

// The saved networks and the built in one, most recently used first. Returns the count.
size_t get_saved(SavedName *out, size_t cap);

bool is_saved(const char *ssid);

// Asks for a scan. Returns false when Wi-Fi is off.
bool request_scan(void);

// Asks to connect. password nullptr uses the saved one (or none, for an open network). The password is
// copied and the caller should wipe its own copy.
bool request_connect(const char *ssid, const char *password, uint8_t authmode);

// Forgets a saved network (not the built in one). Disconnects first when it is the current network.
bool request_forget(const char *ssid);

} // namespace wifi_station
