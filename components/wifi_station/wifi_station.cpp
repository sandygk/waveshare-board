#include "wifi_station.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_wifi.h"
#include "nvs.h"
#include "esp_brookesia.hpp"
#include "wifi_config.h"

using namespace esp_brookesia::gui;
using namespace esp_brookesia::systems::phone;
using namespace wifi_networks;
using wifi_station::Attempt;
using wifi_station::Link;

static const char *TAG = "WiFi";

// No network name or password goes to the log: lines say what happened and the reason code only.

namespace {

constexpr EventBits_t GOT_IP_BIT = BIT0;
constexpr EventBits_t DISCONNECTED_BIT = BIT1;
constexpr EventBits_t COMMAND_BIT = BIT2;
constexpr uint32_t RETRY_MIN_MS = 1000;
constexpr uint32_t RETRY_MAX_MS = 60000;
constexpr uint32_t CONNECT_TIMEOUT_MS = 20000;
constexpr uint32_t DISCONNECT_WAIT_MS = 1500;
constexpr uint32_t SETTLE_WAIT_MS = 300;
constexpr uint32_t SIGNAL_POLL_MS = 10000;
constexpr size_t AUTO_TRIES = 3;
constexpr size_t FORGET_QUEUE = 4;
constexpr uint32_t TASK_STACK = 6144;
constexpr const char *NVS_NAMESPACE = "wifi_saved";

#if WIFI_STATION_CONFIGURED
const char *const BUILTIN_SSID = WIFI_STATION_SSID;
const char *const BUILTIN_PASSWORD = WIFI_STATION_PASSWORD;
#else
const char *const BUILTIN_SSID = "";
const char *const BUILTIN_PASSWORD = "";
#endif

// Everything shared between the Wi-Fi task and the callers, in PSRAM (about 5 KB). The mutex guards it.
struct Shared {
    wifi_station::Status status;
    Network networks[SCAN_CAP];
    size_t network_count;
    Saved saved[SAVED_CAP];

    bool scan_requested;
    bool connect_requested;
    bool connect_use_saved;
    uint8_t connect_authmode;
    char connect_ssid[SSID_MAX + 1];
    char connect_password[PASSWORD_MAX + 1];
    char forget_ssid[FORGET_QUEUE][SSID_MAX + 1];
    size_t forget_count;

    // The Wi-Fi task's own, outside the mutex.
    Network raw[SCAN_RAW_CAP];
    Saved cands[CANDIDATE_CAP];
};

Shared *g = nullptr;
SemaphoreHandle_t s_mutex = nullptr;
EventGroupHandle_t s_events = nullptr;
Phone *s_phone = nullptr;
int s_icon_state = -1;
bool s_sntp_started = false;
volatile int s_last_reason = 0;
volatile uint32_t s_ip = 0;
TickType_t s_next_auto = 0;

struct Lock {
    Lock()
    {
        xSemaphoreTake(s_mutex, portMAX_DELAY);
    }
    ~Lock()
    {
        xSemaphoreGive(s_mutex);
    }
};

void wipe(void *p, size_t n)
{
    volatile uint8_t *b = static_cast<volatile uint8_t *>(p);
    while (n--) {
        *b++ = 0;
    }
}

void log_memory(const char *when)
{
    ESP_LOGI(TAG, "Memory %s: internal free %u (largest block %u), PSRAM free %u, Wi-Fi task stack left %u",
             when, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)uxTaskGetStackHighWaterMark(nullptr));
}

void sntp_synced(struct timeval *tv)
{
    time_t now = tv->tv_sec;
    struct tm t = {};
    localtime_r(&now, &t);
    ESP_LOGI(TAG, "Clock set by SNTP: %04d-%02d-%02d %02d:%02d:%02d %s", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday,
             t.tm_hour, t.tm_min, t.tm_sec, t.tm_isdst ? "EDT" : "EST");
}

// Starts SNTP once, after the first IP address. It keeps the clock in sync from then on.
void sntp_start_once(void)
{
    if (s_sntp_started) {
        return;
    }
    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    config.sync_cb = sntp_synced;
    esp_err_t ret = esp_netif_sntp_init(&config);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "SNTP did not start: %s", esp_err_to_name(ret));
        return;
    }
    s_sntp_started = true;
}

void set_icon(StatusBar::WifiState state)
{
    if ((s_phone == nullptr) || (static_cast<int>(state) == s_icon_state)) {
        return;
    }
    LvLockGuard gui_guard;
    StatusBar *status_bar = s_phone->getDisplay().getStatusBar();
    if ((status_bar != nullptr) && status_bar->setWifiIconState(state)) {
        s_icon_state = static_cast<int>(state);
    }
}

StatusBar::WifiState signal_state(int8_t rssi)
{
    if (rssi >= -60) {
        return StatusBar::WifiState::SIGNAL_3;
    }
    if (rssi >= -70) {
        return StatusBar::WifiState::SIGNAL_2;
    }
    return StatusBar::WifiState::SIGNAL_1;
}

void event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if ((base == WIFI_EVENT) && (id == WIFI_EVENT_STA_DISCONNECTED)) {
        auto *event = static_cast<wifi_event_sta_disconnected_t *>(data);
        s_last_reason = event->reason;
        ESP_LOGW(TAG, "Disconnected (reason %d)", event->reason);
        xEventGroupClearBits(s_events, GOT_IP_BIT);
        xEventGroupSetBits(s_events, DISCONNECTED_BIT);
    } else if ((base == IP_EVENT) && (id == IP_EVENT_STA_GOT_IP)) {
        auto *event = static_cast<ip_event_got_ip_t *>(data);
        s_ip = event->ip_info.ip.addr;
        ESP_LOGI(TAG, "Connected, IP address " IPSTR, IP2STR(&event->ip_info.ip));
        xEventGroupClearBits(s_events, DISCONNECTED_BIT);
        xEventGroupSetBits(s_events, GOT_IP_BIT);
    }
}

bool check(esp_err_t ret, const char *what)
{
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "%s failed: %s (0x%x), Wi-Fi stays off", what, esp_err_to_name(ret), ret);
        return false;
    }
    return true;
}

bool wifi_init(void)
{
    if (!check(esp_netif_init(), "esp_netif_init")) {
        return false;
    }
    esp_err_t ret = esp_event_loop_create_default();
    if ((ret != ESP_ERR_INVALID_STATE) && !check(ret, "esp_event_loop_create_default")) {
        return false;
    }
    if (esp_netif_create_default_wifi_sta() == nullptr) {
        ESP_LOGE(TAG, "esp_netif_create_default_wifi_sta failed, Wi-Fi stays off");
        return false;
    }
    wifi_init_config_t init_config = WIFI_INIT_CONFIG_DEFAULT();
    if (!check(esp_wifi_init(&init_config), "esp_wifi_init")) {
        return false;
    }
    if (!check(esp_event_handler_instance_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, event_handler, nullptr,
               nullptr), "Register Wi-Fi event handler") ||
            !check(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, event_handler, nullptr,
                   nullptr), "Register IP event handler")) {
        return false;
    }
    return check(esp_wifi_set_storage(WIFI_STORAGE_RAM), "esp_wifi_set_storage") &&
           check(esp_wifi_set_mode(WIFI_MODE_STA), "esp_wifi_set_mode") &&
           check(esp_wifi_start(), "esp_wifi_start");
}

// NVS: one blob per slot, "net0" to "net7", in the "wifi_saved" namespace. Written from this task only
// (its stack is in internal RAM, which a flash write needs).

void slot_key(int slot, char *key, size_t n)
{
    snprintf(key, n, "net%d", slot);
}

void nvs_load(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) {
        return; // nothing saved yet
    }
    int count = 0;
    for (int i = 0; i < (int)SAVED_CAP; ++i) {
        char key[8];
        slot_key(i, key, sizeof(key));
        Saved entry = {};
        size_t size = sizeof(entry);
        if ((nvs_get_blob(h, key, &entry, &size) == ESP_OK) && (size == sizeof(entry)) &&
                (entry.version == SAVED_VERSION)) {
            entry.ssid[SSID_MAX] = '\0';
            entry.password[PASSWORD_MAX] = '\0';
            entry.builtin = 0;
            Lock lock;
            g->saved[i] = entry;
            count += slot_used(entry) ? 1 : 0;
        }
        wipe(&entry, sizeof(entry));
    }
    nvs_close(h);
    ESP_LOGI(TAG, "%d saved network(s) in NVS", count);
}

void nvs_store(int slot)
{
    if ((slot < 0) || (slot >= (int)SAVED_CAP)) {
        return;
    }
    Saved entry;
    {
        Lock lock;
        entry = g->saved[slot];
    }
    char key[8];
    slot_key(slot, key, sizeof(key));
    nvs_handle_t h;
    esp_err_t ret = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (ret == ESP_OK) {
        if (slot_used(entry)) {
            ret = nvs_set_blob(h, key, &entry, sizeof(entry));
        } else {
            ret = nvs_erase_key(h, key);
            if (ret == ESP_ERR_NVS_NOT_FOUND) {
                ret = ESP_OK;
            }
        }
        if (ret == ESP_OK) {
            ret = nvs_commit(h);
        }
        nvs_close(h);
    }
    wipe(&entry, sizeof(entry));
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Saving network slot %d failed: %s", slot, esp_err_to_name(ret));
    }
    log_memory("after saving a network");
}

void set_link(Link link, const char *ssid)
{
    Lock lock;
    g->status.link = link;
    if (ssid != nullptr) {
        copy_ssid(g->status.ssid, ssid);
    }
    if (link != Link::CONNECTED) {
        g->status.ip = 0;
        g->status.rssi = 0;
    }
    if (link == Link::NOT_CONNECTED) {
        g->status.ssid[0] = '\0';
    }
}

bool command_pending(void)
{
    Lock lock;
    return g->scan_requested || g->connect_requested || (g->forget_count > 0);
}

wifi_auth_mode_t threshold_for(const Saved &net)
{
    if (net.password[0] == '\0') {
        return (net.authmode == AUTH_OWE) ? WIFI_AUTH_OWE : WIFI_AUTH_OPEN;
    }
    if (net.authmode == WIFI_AUTH_WEP) {
        return WIFI_AUTH_WEP;
    }
    if (net.authmode == WIFI_AUTH_WPA_PSK) {
        return WIFI_AUTH_WPA_PSK;
    }
    return WIFI_AUTH_WPA2_PSK;
}

bool associated(void)
{
    wifi_ap_record_t ap = {};
    return esp_wifi_sta_get_ap_info(&ap) == ESP_OK;
}

// Leaves the current network (or stops a connect in progress) and waits for the driver to say so.
void leave_network(void)
{
    // A connect still in progress can also answer with a late disconnect event; the short wait keeps it
    // from being read as the result of the next connect.
    bool was_associated = associated();
    xEventGroupClearBits(s_events, DISCONNECTED_BIT);
    esp_wifi_disconnect();
    xEventGroupWaitBits(s_events, DISCONNECTED_BIT, pdFALSE, pdFALSE,
                        pdMS_TO_TICKS(was_associated ? DISCONNECT_WAIT_MS : SETTLE_WAIT_MS));
    xEventGroupClearBits(s_events, DISCONNECTED_BIT | GOT_IP_BIT);
}

Failure try_connect(const Saved &net)
{
    set_link(Link::CONNECTING, net.ssid);
    set_icon(StatusBar::WifiState::DISCONNECTED);
    leave_network();

    wifi_config_t config = {};
    memcpy(config.sta.ssid, net.ssid, strnlen(net.ssid, SSID_MAX));
    memcpy(config.sta.password, net.password, strnlen(net.password, PASSWORD_MAX));
    config.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    config.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    config.sta.threshold.authmode = threshold_for(net);
    config.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    const bool password_given = net.password[0] != '\0';

    s_last_reason = 0;
    xEventGroupClearBits(s_events, DISCONNECTED_BIT | GOT_IP_BIT);
    esp_err_t ret = esp_wifi_set_config(WIFI_IF_STA, &config);
    wipe(&config, sizeof(config));
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "Connecting (2.4 GHz station, %s)", password_given ? "secured" : "open");
        ret = esp_wifi_connect();
    }
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Connect did not start: %s (0x%x)", esp_err_to_name(ret), ret);
        return Failure::OTHER;
    }
    EventBits_t bits = xEventGroupWaitBits(s_events, GOT_IP_BIT | DISCONNECTED_BIT, pdFALSE, pdFALSE,
                                           pdMS_TO_TICKS(CONNECT_TIMEOUT_MS));
    if (bits & GOT_IP_BIT) {
        return Failure::NONE;
    }
    if (bits & DISCONNECTED_BIT) {
        Failure f = failure_from_reason(s_last_reason, password_given);
        ESP_LOGW(TAG, "Connect failed: %s (reason %d)", failure_text(f), s_last_reason);
        return f;
    }
    ESP_LOGW(TAG, "Connect failed: no IP address after %u ms", (unsigned)CONNECT_TIMEOUT_MS);
    leave_network();
    return Failure::TIMEOUT;
}

// After a connect worked: status, icon, SNTP, and the saved list (typed is true for a password typed on
// the board, which is remembered; a saved network only gets its last use bumped).
void on_connected(const Saved &net, bool typed)
{
    wifi_ap_record_t ap = {};
    int8_t rssi = (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) ? ap.rssi : 0;
    {
        Lock lock;
        g->status.link = Link::CONNECTED;
        copy_ssid(g->status.ssid, net.ssid);
        g->status.ip = s_ip;
        g->status.rssi = rssi;
    }
    set_icon(signal_state(rssi));
    sntp_start_once();
    log_memory("after Wi-Fi connected");

    int slot = -1;
    {
        Lock lock;
        const bool same_as_builtin = same_ssid(net.ssid, BUILTIN_SSID) &&
                                     (strncmp(net.password, BUILTIN_PASSWORD, PASSWORD_MAX) == 0);
        int existing = find_saved(g->saved, SAVED_CAP, net.ssid);
        if (typed && !same_as_builtin) {
            slot = remember(g->saved, SAVED_CAP, net.ssid, net.password, net.authmode);
        } else if ((existing >= 0) && (g->saved[existing].last_used + 1 != next_use(g->saved, SAVED_CAP))) {
            g->saved[existing].last_used = next_use(g->saved, SAVED_CAP);
            slot = existing;
        }
        if (slot >= 0) {
            g->status.saved_gen++;
        }
    }
    if (slot >= 0) {
        nvs_store(slot);
    }
}

wifi_networks::Security security_of(wifi_auth_mode_t mode)
{
    switch (mode) {
    case WIFI_AUTH_OPEN:
    case WIFI_AUTH_OWE:
        return Security::OPEN;
    case WIFI_AUTH_ENTERPRISE:
    case WIFI_AUTH_WPA3_ENT_192:
    case WIFI_AUTH_WPA3_ENTERPRISE:
    case WIFI_AUTH_WPA2_WPA3_ENTERPRISE:
    case WIFI_AUTH_WPA_ENTERPRISE:
        return Security::ENTERPRISE;
    default:
        return Security::PASSWORD;
    }
}

// A blocking scan of all channels. The driver's records are read one at a time into the PSRAM list
// (at most SCAN_RAW_CAP, the strongest kept), then deduped, sorted and capped for the page.
void do_scan(void)
{
    {
        Lock lock;
        g->status.scanning = true;
    }
    wifi_scan_config_t config = {};
    config.show_hidden = false;
    config.scan_type = WIFI_SCAN_TYPE_ACTIVE;
    esp_err_t ret = esp_wifi_scan_start(&config, true);
    if (ret == ESP_ERR_WIFI_STATE) {
        // The driver is still busy with a connect; give it a moment once.
        vTaskDelay(pdMS_TO_TICKS(500));
        ret = esp_wifi_scan_start(&config, true);
    }
    uint16_t found = 0;
    size_t n = 0;
    if (ret == ESP_OK) {
        esp_wifi_scan_get_ap_num(&found);
        for (uint16_t i = 0; i < found; ++i) {
            wifi_ap_record_t rec = {};
            if (esp_wifi_scan_get_ap_record(&rec) != ESP_OK) {
                break;
            }
            Network x = {};
            copy_ssid(x.ssid, reinterpret_cast<const char *>(rec.ssid));
            x.rssi = rec.rssi;
            x.authmode = static_cast<uint8_t>(rec.authmode);
            x.security = security_of(rec.authmode);
            add_scan_result(g->raw, n, SCAN_RAW_CAP, x);
        }
        n = sort_and_dedupe(g->raw, n, SCAN_CAP);
    } else {
        ESP_LOGW(TAG, "Scan failed: %s (0x%x)", esp_err_to_name(ret), ret);
    }
    esp_wifi_clear_ap_list();
    {
        Lock lock;
        if (ret == ESP_OK) {
            memcpy(g->networks, g->raw, sizeof(Network) * n);
            g->network_count = n;
        }
        g->status.scanning = false;
        g->status.scan_gen++;
    }
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "Scan saw %u access points, listing %u networks", (unsigned)found, (unsigned)n);
        log_memory("after a scan");
    }
}

size_t load_candidates(void)
{
    Lock lock;
    return build_candidates(g->saved, SAVED_CAP, BUILTIN_SSID, BUILTIN_PASSWORD, g->cands, CANDIDATE_CAP);
}

// Scans, then tries the remembered networks the scan saw, strongest first (up to AUTO_TRIES); with none
// seen, tries the most recently used one once. Stops early when the person asks for something.
bool auto_connect_round(void)
{
    size_t n = load_candidates();
    if (n == 0) {
        set_link(Link::NOT_CONNECTED, nullptr);
        ESP_LOGI(TAG, "No saved network, waiting for one to be picked in Settings");
        return false;
    }
    do_scan();
    uint8_t order[CANDIDATE_CAP];
    size_t visible = 0;
    {
        Lock lock;
        rank_candidates(g->cands, n, g->networks, g->network_count, order, visible);
    }
    size_t tries = (visible > 0) ? std::min(visible, AUTO_TRIES) : 1;
    for (size_t t = 0; t < tries; ++t) {
        if (command_pending()) {
            break;
        }
        const Saved &net = g->cands[order[t]];
        if (try_connect(net) == Failure::NONE) {
            on_connected(net, false);
            return true;
        }
    }
    set_link(Link::NOT_CONNECTED, nullptr);
    return false;
}

void handle_connect(void)
{
    Saved target = {};
    bool use_saved = false;
    {
        Lock lock;
        if (!g->connect_requested) {
            return;
        }
        g->connect_requested = false;
        use_saved = g->connect_use_saved;
        copy_ssid(target.ssid, g->connect_ssid);
        target.authmode = g->connect_authmode;
        target.version = SAVED_VERSION;
        memcpy(target.password, g->connect_password, strnlen(g->connect_password, PASSWORD_MAX));
        wipe(g->connect_password, sizeof(g->connect_password));
    }

    size_t n = load_candidates();
    if (use_saved) {
        int i = find_saved(g->cands, n, target.ssid);
        if (i >= 0) {
            target = g->cands[i];
        }
    }
    Saved previous = {};
    bool had_previous = false;
    {
        Lock lock;
        if ((g->status.link == Link::CONNECTED) && !same_ssid(g->status.ssid, target.ssid)) {
            int i = find_saved(g->cands, n, g->status.ssid);
            if (i >= 0) {
                previous = g->cands[i];
                had_previous = true;
            }
        }
    }

    Failure f = try_connect(target);
    if (f == Failure::OTHER) {
        f = try_connect(target);
    }
    if (f == Failure::NONE) {
        on_connected(target, !use_saved);
        Lock lock;
        g->status.attempt = Attempt::CONNECTED;
        g->status.failure = Failure::NONE;
    } else {
        {
            Lock lock;
            g->status.attempt = Attempt::FAILED;
            g->status.failure = f;
        }
        if (had_previous && (try_connect(previous) == Failure::NONE)) {
            on_connected(previous, false);
            Lock lock;
            copy_ssid(g->status.fallback_ssid, previous.ssid);
        } else {
            set_link(Link::NOT_CONNECTED, nullptr);
            s_next_auto = xTaskGetTickCount() + pdMS_TO_TICKS(RETRY_MIN_MS);
        }
    }
    wipe(&target, sizeof(target));
    wipe(&previous, sizeof(previous));
}

void handle_forgets(void)
{
    while (true) {
        char ssid[SSID_MAX + 1];
        int slot = -1;
        bool current = false;
        {
            Lock lock;
            if (g->forget_count == 0) {
                return;
            }
            copy_ssid(ssid, g->forget_ssid[0]);
            memmove(g->forget_ssid[0], g->forget_ssid[1], sizeof(g->forget_ssid[0]) * (FORGET_QUEUE - 1));
            g->forget_count--;
            slot = forget(g->saved, SAVED_CAP, ssid);
            if (slot >= 0) {
                g->status.saved_gen++;
                current = (g->status.link == Link::CONNECTED) && same_ssid(g->status.ssid, ssid) &&
                          !same_ssid(ssid, BUILTIN_SSID);
            }
        }
        if (slot >= 0) {
            ESP_LOGI(TAG, "Forgot network slot %d", slot);
            nvs_store(slot);
        }
        if (current) {
            leave_network();
            set_link(Link::NOT_CONNECTED, nullptr);
            set_icon(StatusBar::WifiState::DISCONNECTED);
            s_next_auto = xTaskGetTickCount();
        }
        wipe(ssid, sizeof(ssid));
    }
}

void handle_commands(void)
{
    xEventGroupClearBits(s_events, COMMAND_BIT);
    handle_forgets();
    handle_connect();
    bool scan = false;
    {
        Lock lock;
        scan = g->scan_requested;
        g->scan_requested = false;
    }
    if (scan) {
        do_scan();
    }
}

void wifi_task(void *arg)
{
    (void)arg;
    if (!wifi_init()) {
        set_link(Link::OFF, nullptr);
        vTaskDelete(nullptr);
        return;
    }
    nvs_load();
    set_link(Link::NOT_CONNECTED, nullptr);

    uint32_t retry_ms = RETRY_MIN_MS;
    s_next_auto = xTaskGetTickCount();
    while (true) {
        handle_commands();

        Link link;
        {
            Lock lock;
            link = g->status.link;
        }
        if (link == Link::CONNECTED) {
            if (xEventGroupGetBits(s_events) & DISCONNECTED_BIT) {
                set_link(Link::NOT_CONNECTED, nullptr);
                set_icon(StatusBar::WifiState::DISCONNECTED);
                retry_ms = RETRY_MIN_MS;
                s_next_auto = xTaskGetTickCount() + pdMS_TO_TICKS(RETRY_MIN_MS);
                continue;
            }
            wifi_ap_record_t ap = {};
            if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
                {
                    Lock lock;
                    g->status.rssi = ap.rssi;
                }
                set_icon(signal_state(ap.rssi));
            }
            xEventGroupWaitBits(s_events, DISCONNECTED_BIT | COMMAND_BIT, pdFALSE, pdFALSE,
                                pdMS_TO_TICKS(SIGNAL_POLL_MS));
            continue;
        }

        TickType_t now = xTaskGetTickCount();
        if ((int32_t)(now - s_next_auto) >= 0) {
            if (auto_connect_round()) {
                retry_ms = RETRY_MIN_MS;
                continue;
            }
            set_icon(StatusBar::WifiState::DISCONNECTED);
            ESP_LOGI(TAG, "Retrying in %u ms", (unsigned)retry_ms);
            s_next_auto = xTaskGetTickCount() + pdMS_TO_TICKS(retry_ms);
            retry_ms = std::min(retry_ms * 2, RETRY_MAX_MS);
        }
        TickType_t wait = s_next_auto - xTaskGetTickCount();
        if ((int32_t)wait < 1) {
            wait = 1;
        }
        xEventGroupWaitBits(s_events, COMMAND_BIT, pdFALSE, pdFALSE, std::min(wait, pdMS_TO_TICKS(SIGNAL_POLL_MS)));
    }
}

bool running(void)
{
    if ((g == nullptr) || (s_mutex == nullptr)) {
        return false;
    }
    Lock lock;
    return g->status.link != Link::OFF;
}

void notify(void)
{
    xEventGroupSetBits(s_events, COMMAND_BIT);
}

} // namespace

void wifi_station_start(Phone *phone)
{
    s_phone = phone;
    g = static_cast<Shared *>(heap_caps_calloc(1, sizeof(Shared), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    s_mutex = xSemaphoreCreateMutex();
    s_events = xEventGroupCreate();
    if ((g == nullptr) || (s_mutex == nullptr) || (s_events == nullptr)) {
        ESP_LOGE(TAG, "Wi-Fi state allocation failed, Wi-Fi stays off");
        return;
    }
    g->status.link = Link::NOT_CONNECTED;
#if !WIFI_STATION_CONFIGURED
    ESP_LOGW(TAG, "No built in network (wifi.local has no SSID or PASSWORD); pick one in Settings");
#endif
    if (xTaskCreate(wifi_task, "wifi_station", TASK_STACK, nullptr, 2, nullptr) != pdPASS) {
        ESP_LOGE(TAG, "Create Wi-Fi task failed, Wi-Fi stays off");
        g->status.link = Link::OFF;
    }
}

namespace wifi_station {

void get_status(Status *out)
{
    if ((g == nullptr) || (s_mutex == nullptr)) {
        *out = {};
        out->link = Link::OFF;
        return;
    }
    Lock lock;
    *out = g->status;
}

size_t get_networks(Network *out, size_t cap)
{
    if ((g == nullptr) || (s_mutex == nullptr)) {
        return 0;
    }
    Lock lock;
    size_t n = std::min(cap, g->network_count);
    memcpy(out, g->networks, sizeof(Network) * n);
    return n;
}

size_t get_saved(SavedName *out, size_t cap)
{
    if ((g == nullptr) || (s_mutex == nullptr)) {
        return 0;
    }
    Lock lock;
    size_t count = 0;
    bool taken[SAVED_CAP] = {};
    while (count < cap) {
        int best = -1;
        for (size_t i = 0; i < SAVED_CAP; ++i) {
            if (!taken[i] && slot_used(g->saved[i]) &&
                    ((best < 0) || (g->saved[i].last_used > g->saved[best].last_used))) {
                best = (int)i;
            }
        }
        if (best < 0) {
            break;
        }
        taken[best] = true;
        copy_ssid(out[count].ssid, g->saved[best].ssid);
        out[count].builtin = false;
        count++;
    }
    if ((count < cap) && (BUILTIN_SSID[0] != '\0') && (find_saved(g->saved, SAVED_CAP, BUILTIN_SSID) < 0)) {
        copy_ssid(out[count].ssid, BUILTIN_SSID);
        out[count].builtin = true;
        count++;
    }
    return count;
}

bool is_saved(const char *ssid)
{
    if ((g == nullptr) || (s_mutex == nullptr) || (ssid == nullptr)) {
        return false;
    }
    if ((BUILTIN_SSID[0] != '\0') && same_ssid(ssid, BUILTIN_SSID)) {
        return true;
    }
    Lock lock;
    return find_saved(g->saved, SAVED_CAP, ssid) >= 0;
}

bool request_scan(void)
{
    if (!running()) {
        return false;
    }
    {
        Lock lock;
        g->scan_requested = true;
        g->status.scanning = true;
    }
    notify();
    return true;
}

bool request_connect(const char *ssid, const char *password, uint8_t authmode)
{
    if (!running() || (ssid == nullptr) || (ssid[0] == '\0')) {
        return false;
    }
    {
        Lock lock;
        g->connect_requested = true;
        g->connect_use_saved = (password == nullptr);
        g->connect_authmode = authmode;
        copy_ssid(g->connect_ssid, ssid);
        wipe(g->connect_password, sizeof(g->connect_password));
        if (password != nullptr) {
            memcpy(g->connect_password, password, strnlen(password, PASSWORD_MAX));
        }
        g->status.attempt_id++;
        g->status.attempt = Attempt::CONNECTING;
        g->status.failure = Failure::NONE;
        copy_ssid(g->status.attempt_ssid, ssid);
        g->status.fallback_ssid[0] = '\0';
    }
    notify();
    return true;
}

bool request_forget(const char *ssid)
{
    if (!running() || (ssid == nullptr) || (ssid[0] == '\0')) {
        return false;
    }
    {
        Lock lock;
        if (g->forget_count >= FORGET_QUEUE) {
            return false;
        }
        copy_ssid(g->forget_ssid[g->forget_count++], ssid);
    }
    notify();
    return true;
}

} // namespace wifi_station
