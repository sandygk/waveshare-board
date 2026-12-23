#include <cstdio>
#include <cstring>
#include "wifi_networks.hpp"
#include "wifi_text.hpp"

using namespace wifi_networks;
using wifi_station::Attempt;
using wifi_station::Link;
using wifi_station::Status;

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static Network net(const char *ssid, int rssi, Security security = Security::PASSWORD, uint8_t authmode = AUTH_WPA2_PSK)
{
    Network n = {};
    copy_ssid(n.ssid, ssid);
    n.rssi = (int8_t)rssi;
    n.security = security;
    n.authmode = authmode;
    return n;
}

static void test_dedupe_and_sort()
{
    Network list[8] = {
        net("Cafe", -80),
        net("Home", -50),
        net("Cafe", -62),
        net("", -40),
        net("Office", -70, Security::ENTERPRISE),
        net("Guest", -62, Security::OPEN, AUTH_OPEN),
        net("Home", -75),
    };
    size_t n = sort_and_dedupe(list, 7, SCAN_CAP);
    CHECK(n == 3, "kept %zu networks, want 3 (Home, Cafe, Guest)", n);
    CHECK(strcmp(list[0].ssid, "Home") == 0 && list[0].rssi == -50, "first is %s %d", list[0].ssid, list[0].rssi);
    CHECK(strcmp(list[1].ssid, "Cafe") == 0 && list[1].rssi == -62, "second is %s %d (the strongest Cafe record)",
          list[1].ssid, list[1].rssi);
    CHECK(strcmp(list[2].ssid, "Guest") == 0, "third is %s (same signal as Cafe, sorted by name)", list[2].ssid);
    printf("ok   scan list: one row per name with its strongest signal, strongest first, no hidden or enterprise\n");
}

static void test_scan_cap()
{
    Network raw[SCAN_RAW_CAP];
    size_t n = 0;
    char name[8];
    for (int i = 0; i < 40; ++i) {
        snprintf(name, sizeof(name), "N%02d", i);
        add_scan_result(raw, n, SCAN_RAW_CAP, net(name, -90 + i));
    }
    CHECK(n == SCAN_RAW_CAP, "raw list holds %zu, want %zu", n, SCAN_RAW_CAP);
    bool has_strongest = false;
    bool has_weakest = false;
    for (size_t i = 0; i < n; ++i) {
        has_strongest |= strcmp(raw[i].ssid, "N39") == 0;
        has_weakest |= strcmp(raw[i].ssid, "N00") == 0;
    }
    CHECK(has_strongest, "a full raw list dropped the strongest network");
    CHECK(!has_weakest, "a full raw list kept the weakest network");
    n = sort_and_dedupe(raw, n, SCAN_CAP);
    CHECK(n == SCAN_CAP, "page list has %zu, want %zu", n, SCAN_CAP);
    CHECK(strcmp(raw[0].ssid, "N39") == 0, "page list starts with %s", raw[0].ssid);
    CHECK(strcmp(raw[SCAN_CAP - 1].ssid, "N20") == 0, "page list ends with %s", raw[SCAN_CAP - 1].ssid);
    printf("ok   scan list: capped at %zu on the page, the strongest kept when the driver sees more\n", SCAN_CAP);
}

static void test_remember_and_forget()
{
    Saved saved[3] = {};
    CHECK(remember(saved, 3, "A", "password-a", AUTH_WPA2_PSK) == 0, "A goes in slot 0");
    CHECK(remember(saved, 3, "B", "password-b", AUTH_WPA2_PSK) == 1, "B goes in slot 1");
    CHECK(remember(saved, 3, "C", "password-c", AUTH_WPA2_PSK) == 2, "C goes in slot 2");
    CHECK(remember(saved, 3, "A", "new-password", AUTH_WPA2_PSK) == 0, "A again keeps slot 0");
    CHECK(strcmp(saved[0].password, "new-password") == 0, "A's password was not replaced");
    // B is now the one used longest ago.
    CHECK(remember(saved, 3, "D", "password-d", AUTH_WPA2_PSK) == 1, "D did not replace B, the oldest");
    CHECK(find_saved(saved, 3, "B") < 0, "B is still saved");
    CHECK(find_saved(saved, 3, "D") == 1, "D is not in slot 1");
    CHECK(forget(saved, 3, "C") == 2, "forget C");
    CHECK(find_saved(saved, 3, "C") < 0, "C is still saved after forget");
    bool zeroed = true;
    for (size_t i = 0; i < sizeof(Saved); ++i) {
        zeroed &= reinterpret_cast<const uint8_t *>(&saved[2])[i] == 0;
    }
    CHECK(zeroed, "forget left bytes in the slot (the password must be wiped)");
    CHECK(forget(saved, 3, "Z") == -1, "forgetting an unknown network");
    CHECK(remember(saved, 3, "E", "password-e", AUTH_WPA2_PSK) == 2, "E did not take the free slot");
    printf("ok   saved networks: update in place, free slot next, the oldest goes when full, forget wipes\n");
}

static void test_candidates()
{
    Saved saved[SAVED_CAP] = {};
    Saved cands[CANDIDATE_CAP];
    size_t n = build_candidates(saved, SAVED_CAP, "Home", "home-password", cands, CANDIDATE_CAP);
    CHECK(n == 1 && cands[0].builtin == 1 && strcmp(cands[0].ssid, "Home") == 0,
          "with nothing saved the built in network is the one candidate");
    n = build_candidates(saved, SAVED_CAP, "", "", cands, CANDIDATE_CAP);
    CHECK(n == 0, "no built in network and nothing saved gives %zu candidates", n);

    remember(saved, SAVED_CAP, "Cafe", "cafe-password", AUTH_WPA2_PSK);
    n = build_candidates(saved, SAVED_CAP, "Home", "home-password", cands, CANDIDATE_CAP);
    CHECK(n == 2, "one saved plus built in gives %zu", n);

    remember(saved, SAVED_CAP, "Home", "typed-password", AUTH_WPA2_PSK);
    n = build_candidates(saved, SAVED_CAP, "Home", "home-password", cands, CANDIDATE_CAP);
    int home = find_saved(cands, n, "Home");
    CHECK(n == 2 && home >= 0 && cands[home].builtin == 0 && strcmp(cands[home].password, "typed-password") == 0,
          "a password typed for the built in network does not win over wifi.local's");
    printf("ok   candidates: built in network is the default, a saved one with its name replaces it\n");
}

static void test_boot_choice()
{
    Saved saved[SAVED_CAP] = {};
    remember(saved, SAVED_CAP, "Cafe", "cafe-password", AUTH_WPA2_PSK);
    remember(saved, SAVED_CAP, "Office", "office-password", AUTH_WPA2_PSK);
    remember(saved, SAVED_CAP, "Phone", "phone-password", AUTH_WPA2_PSK);
    Saved cands[CANDIDATE_CAP];
    size_t n = build_candidates(saved, SAVED_CAP, "Home", "home-password", cands, CANDIDATE_CAP);

    Network scan[] = {net("Neighbor", -40), net("Home", -55), net("Cafe", -70), net("Office", -50)};
    uint8_t order[CANDIDATE_CAP];
    size_t visible = 0;
    size_t count = rank_candidates(cands, n, scan, 4, order, visible);
    CHECK(count == 4 && visible == 3, "count %zu visible %zu, want 4 and 3", count, visible);
    CHECK(strcmp(cands[order[0]].ssid, "Office") == 0, "first try is %s, want Office (strongest saved)",
          cands[order[0]].ssid);
    CHECK(strcmp(cands[order[1]].ssid, "Home") == 0, "second try is %s, want Home", cands[order[1]].ssid);
    CHECK(strcmp(cands[order[2]].ssid, "Cafe") == 0, "third try is %s, want Cafe", cands[order[2]].ssid);
    CHECK(strcmp(cands[order[3]].ssid, "Phone") == 0, "last is %s, want Phone (not seen)", cands[order[3]].ssid);

    count = rank_candidates(cands, n, scan, 0, order, visible);
    CHECK(visible == 0, "an empty scan sees %zu", visible);
    CHECK(strcmp(cands[order[0]].ssid, "Phone") == 0, "with nothing seen the first try is %s, want Phone (used last)",
          cands[order[0]].ssid);
    printf("ok   boot: the strongest remembered network first, the most recent one when the scan sees none\n");
}

static void test_failures()
{
    CHECK(failure_from_reason(15, true) == Failure::WRONG_PASSWORD, "4-way handshake timeout with a password");
    CHECK(failure_from_reason(202, true) == Failure::WRONG_PASSWORD, "auth fail with a password");
    CHECK(failure_from_reason(204, true) == Failure::WRONG_PASSWORD, "handshake timeout with a password");
    CHECK(failure_from_reason(15, false) == Failure::OTHER, "handshake failure on an open network");
    CHECK(failure_from_reason(201, true) == Failure::NOT_FOUND, "no AP found");
    CHECK(failure_from_reason(211, true) == Failure::UNSUPPORTED, "no AP in the auth mode threshold");
    CHECK(failure_from_reason(200, true) == Failure::TIMEOUT, "beacon timeout");
    CHECK(failure_from_reason(8, true) == Failure::OTHER, "leaving");
    CHECK(strcmp(failure_text(Failure::WRONG_PASSWORD), "Wrong password") == 0, "wrong password text");
    CHECK(!password_ok("1234567", AUTH_WPA2_PSK), "7 characters accepted for WPA2");
    CHECK(password_ok("12345678", AUTH_WPA2_PSK), "8 characters refused for WPA2");
    char hex64[65];
    memset(hex64, 'a', 64);
    hex64[64] = '\0';
    CHECK(password_ok(hex64, AUTH_WPA2_PSK), "64 hex digits refused");
    hex64[3] = 'x';
    CHECK(!password_ok(hex64, AUTH_WPA2_PSK), "64 characters that are not hex accepted");
    CHECK(password_ok("abcde", AUTH_WEP) && !password_ok("abcdef", AUTH_WEP), "WEP lengths");
    printf("ok   failures: disconnect reasons become wrong password, not found, timed out; password lengths\n");
}

static Status status(Link link, const char *ssid)
{
    Status st = {};
    st.link = link;
    copy_ssid(st.ssid, ssid);
    return st;
}

static void test_page_text()
{
    Status st = status(Link::CONNECTED, "Home");
    Network home = net("Home", -50);
    Network cafe = net("Cafe", -65);
    Network guest = net("Guest", -72, Security::OPEN, AUTH_OPEN);
    CHECK(wifi_text::tap_action(home, st, true) == wifi_text::Tap::NOTHING, "tap on the network in use");
    CHECK(wifi_text::tap_action(guest, st, false) == wifi_text::Tap::CONNECT_OPEN, "tap on an open network");
    CHECK(wifi_text::tap_action(cafe, st, false) == wifi_text::Tap::ASK_PASSWORD, "tap on a new secured network");
    CHECK(wifi_text::tap_action(cafe, st, true) == wifi_text::Tap::CONNECT_SAVED, "tap on a saved network");
    st.attempt = Attempt::FAILED;
    st.failure = Failure::WRONG_PASSWORD;
    copy_ssid(st.attempt_ssid, "Cafe");
    CHECK(wifi_text::tap_action(cafe, st, true) == wifi_text::Tap::ASK_PASSWORD,
          "a saved network that just failed with a wrong password does not ask again");

    char buf[96];
    copy_ssid(st.fallback_ssid, "Home");
    wifi_text::attempt_message(st, buf, sizeof(buf));
    CHECK(strcmp(buf, "Cafe: Wrong password. Back on Home.") == 0, "message \"%s\"", buf);
    st.fallback_ssid[0] = '\0';
    st.failure = Failure::NOT_FOUND;
    wifi_text::attempt_message(st, buf, sizeof(buf));
    CHECK(strcmp(buf, "Cafe: Network not found.") == 0, "message \"%s\"", buf);
    st.attempt = Attempt::CONNECTING;
    wifi_text::attempt_message(st, buf, sizeof(buf));
    CHECK(strcmp(buf, "Connecting to Cafe") == 0, "message \"%s\"", buf);
    st.attempt = Attempt::NONE;
    wifi_text::attempt_message(st, buf, sizeof(buf));
    CHECK(buf[0] == '\0', "no attempt gives \"%s\"", buf);

    wifi_text::network_hint(home, st, true, buf, sizeof(buf));
    CHECK(strcmp(buf, "Connected") == 0, "hint \"%s\"", buf);
    wifi_text::network_hint(cafe, st, true, buf, sizeof(buf));
    CHECK(strcmp(buf, "Saved") == 0, "hint \"%s\"", buf);
    wifi_text::network_hint(guest, st, false, buf, sizeof(buf));
    CHECK(buf[0] == '\0', "hint \"%s\" for a network that is not saved", buf);
    CHECK(wifi_text::signal_bars(-45) == 4 && wifi_text::signal_bars(-50) == 4, "4 bars from -50 dBm");
    CHECK(wifi_text::signal_bars(-51) == 3 && wifi_text::signal_bars(-60) == 3, "3 bars from -60 dBm");
    CHECK(wifi_text::signal_bars(-61) == 2 && wifi_text::signal_bars(-70) == 2, "2 bars from -70 dBm");
    CHECK(wifi_text::signal_bars(-71) == 1 && wifi_text::signal_bars(-95) == 1, "1 bar below -70 dBm");
    st = status(Link::CONNECTING, "Cafe");
    wifi_text::network_hint(cafe, st, false, buf, sizeof(buf));
    CHECK(strcmp(buf, "Connecting") == 0, "hint \"%s\"", buf);
    CHECK(strcmp(wifi_text::status_word(st), "Connecting") == 0, "status word");
    Status old = status(Link::CONNECTED, "Home");
    old.attempt = Attempt::FAILED;
    old.attempt_id = 7;
    CHECK(wifi_text::message_is_old(old, true, 7), "a failure from before the page opened is shown again");
    CHECK(!wifi_text::message_is_old(old, false, 7), "coming back from the password page hides the message");
    old.attempt_id = 8;
    CHECK(!wifi_text::message_is_old(old, true, 7), "a connect made since the page opened is hidden");
    old.attempt_id = 7;
    old.attempt = Attempt::CONNECTING;
    CHECK(!wifi_text::message_is_old(old, true, 7), "a connect still running is hidden");
    printf("ok   Wi-Fi page: what a tap does, the connect message, the row hints and signal bars\n");
}

int main()
{
    test_dedupe_and_sort();
    test_scan_cap();
    test_remember_and_forget();
    test_candidates();
    test_boot_choice();
    test_failures();
    test_page_text();
    if (s_failures != 0) {
        printf("%d check(s) failed\n", s_failures);
        return 1;
    }
    return 0;
}
