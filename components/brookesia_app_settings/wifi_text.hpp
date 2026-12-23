#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include "settings_text.hpp"
#include "wifi_networks.hpp"
#include "wifi_station.hpp"

// What the Wi-Fi page says and does, kept free of ESP-IDF and LVGL so the host tests can check it.
namespace wifi_text {

using wifi_networks::Network;
using wifi_station::Attempt;
using wifi_station::Link;
using wifi_station::Status;

inline const char *status_word(const Status &st)
{
    switch (st.link) {
    case Link::OFF:
        return "Off";
    case Link::CONNECTING:
        return "Connecting";
    case Link::CONNECTED:
        return "Connected";
    case Link::NOT_CONNECTED:
    default:
        return "Not connected";
    }
}

// The line under the station rows about the last network picked on the page, or "" for none.
// "Connecting to Cafe", "Connected to Cafe", "Cafe: Wrong password. Back on Home.".
inline void attempt_message(const Status &st, char *buf, size_t n)
{
    switch (st.attempt) {
    case Attempt::CONNECTING:
        snprintf(buf, n, "Connecting to %.32s", st.attempt_ssid);
        return;
    case Attempt::CONNECTED:
        snprintf(buf, n, "Connected to %.32s", st.attempt_ssid);
        return;
    case Attempt::FAILED:
        if (st.fallback_ssid[0] != '\0') {
            snprintf(buf, n, "%.32s: %s. Back on %.32s.", st.attempt_ssid, wifi_networks::failure_text(st.failure),
                     st.fallback_ssid);
        } else {
            snprintf(buf, n, "%.32s: %s.", st.attempt_ssid, wifi_networks::failure_text(st.failure));
        }
        return;
    case Attempt::NONE:
    default:
        if (n > 0) {
            buf[0] = '\0';
        }
        return;
    }
}

// The page shows the connect message only for a connect made since it opened, or one still running.
// opened_id is the attempt id when the page opened from the Settings list.
inline bool message_is_old(const Status &st, bool opened_fresh, uint32_t opened_id)
{
    return opened_fresh && (st.attempt != Attempt::CONNECTING) && (st.attempt_id == opened_id);
}

inline bool is_current(const Network &net, const Status &st)
{
    return (st.link == Link::CONNECTED) && wifi_networks::same_ssid(net.ssid, st.ssid);
}

inline bool is_connecting_to(const Network &net, const Status &st)
{
    return (st.link == Link::CONNECTING) && wifi_networks::same_ssid(net.ssid, st.ssid);
}

// Bars for a network row's signal icon (the original page's wifi_1 to wifi_4): the status bar's steps
// (-60, -70 dBm) and one more at -50 dBm for full bars.
inline int signal_bars(int rssi)
{
    if (rssi >= -50) {
        return 4;
    }
    if (rssi >= -60) {
        return 3;
    }
    if (rssi >= -70) {
        return 2;
    }
    return 1;
}

// The words next to a network's icons: "Connected", "Connecting", "Saved" or nothing.
inline void network_hint(const Network &net, const Status &st, bool saved, char *buf, size_t n)
{
    if (is_current(net, st)) {
        snprintf(buf, n, "Connected");
    } else if (is_connecting_to(net, st)) {
        snprintf(buf, n, "Connecting");
    } else if (saved) {
        snprintf(buf, n, "Saved");
    } else if (n > 0) {
        buf[0] = '\0';
    }
}

enum class Tap : uint8_t {
    NOTHING,       // the network in use, or one being connected to
    CONNECT_OPEN,  // no password needed
    CONNECT_SAVED, // use the saved password
    ASK_PASSWORD,  // open the password page
};

// What a tap on a network row does. A saved network whose last try here failed with a wrong password
// asks for the password again instead of retrying the saved one.
inline Tap tap_action(const Network &net, const Status &st, bool saved)
{
    if (is_current(net, st) || is_connecting_to(net, st)) {
        return Tap::NOTHING;
    }
    if (net.security == wifi_networks::Security::OPEN) {
        return Tap::CONNECT_OPEN;
    }
    const bool failed_password = (st.attempt == Attempt::FAILED) &&
                                 (st.failure == wifi_networks::Failure::WRONG_PASSWORD) &&
                                 wifi_networks::same_ssid(st.attempt_ssid, net.ssid);
    if (saved && !failed_password) {
        return Tap::CONNECT_SAVED;
    }
    return Tap::ASK_PASSWORD;
}

// What the password page says when Connect is tapped with a password the network cannot take.
inline const char *password_hint(uint8_t authmode)
{
    return (authmode == wifi_networks::AUTH_WEP) ? "Use 5 or 13 characters" : "Use 8 to 63 characters";
}

} // namespace wifi_text
