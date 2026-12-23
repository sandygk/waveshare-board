#include "settings_store.hpp"
#include <cstring>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "nvs.h"

namespace {

const char *TAG = "Settings";

struct Pending {
    const char *ns;
    const char *key;
    uint8_t value;
};

struct PendingStr {
    const char *ns;
    const char *key;
    char value[SETTINGS_STR_MAX];
};

constexpr int MAX_PENDING = 8;
Pending s_pending[MAX_PENDING];
int s_count = 0;
// Strings are few (one pin per app); each waits in internal RAM, so the write never reads PSRAM.
constexpr int MAX_PENDING_STR = 2;
PendingStr s_pending_str[MAX_PENDING_STR];
int s_count_str = 0;
portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
esp_timer_handle_t s_timer = nullptr;

void write_one(const Pending &p)
{
    nvs_handle_t h;
    if (nvs_open(p.ns, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGW(TAG, "Could not open NVS to save %s/%s", p.ns, p.key);
        return;
    }
    esp_err_t ret = nvs_set_u8(h, p.key, p.value);
    if (ret == ESP_OK) {
        ret = nvs_commit(h);
    }
    nvs_close(h);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Saving %s/%s failed: %s", p.ns, p.key, esp_err_to_name(ret));
    }
}

void write_str(const PendingStr &p)
{
    nvs_handle_t h;
    if (nvs_open(p.ns, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGW(TAG, "Could not open NVS to save %s/%s", p.ns, p.key);
        return;
    }
    esp_err_t ret = ESP_OK;
    if (p.value[0] == '\0') {
        ret = nvs_erase_key(h, p.key);
        if (ret == ESP_ERR_NVS_NOT_FOUND) {
            ret = ESP_OK;
        }
    } else {
        ret = nvs_set_str(h, p.key, p.value);
    }
    if (ret == ESP_OK) {
        ret = nvs_commit(h);
    }
    nvs_close(h);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Saving %s/%s failed: %s", p.ns, p.key, esp_err_to_name(ret));
    }
}

void flush_strings(void)
{
    while (true) {
        PendingStr p;
        portENTER_CRITICAL(&s_lock);
        if (s_count_str == 0) {
            portEXIT_CRITICAL(&s_lock);
            return;
        }
        p = s_pending_str[0];
        memmove(&s_pending_str[0], &s_pending_str[1], sizeof(PendingStr) * (size_t)(s_count_str - 1));
        s_count_str--;
        portEXIT_CRITICAL(&s_lock);
        write_str(p);
    }
}

void flush_cb(void *arg);

bool timer_ready(const char *ns, const char *key)
{
    if (s_timer != nullptr) {
        return true;
    }
    esp_timer_create_args_t args = {};
    args.callback = flush_cb;
    args.name = "settings";
    if (esp_timer_create(&args, &s_timer) != ESP_OK) {
        ESP_LOGW(TAG, "No timer to save %s/%s", ns, key);
        s_timer = nullptr;
        return false;
    }
    return true;
}

void flush_cb(void *arg)
{
    (void)arg;
    flush_strings();
    while (true) {
        Pending p;
        portENTER_CRITICAL(&s_lock);
        if (s_count == 0) {
            portEXIT_CRITICAL(&s_lock);
            return;
        }
        p = s_pending[0];
        memmove(&s_pending[0], &s_pending[1], sizeof(Pending) * (size_t)(s_count - 1));
        s_count--;
        portEXIT_CRITICAL(&s_lock);
        write_one(p);
    }
}

} // namespace

uint8_t settings_get_u8(const char *ns, const char *key, uint8_t def)
{
    nvs_handle_t h;
    uint8_t value = def;
    if (nvs_open(ns, NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_u8(h, key, &value) != ESP_OK) {
            value = def;
        }
        nvs_close(h);
    }
    return value;
}

void settings_save_u8_later(const char *ns, const char *key, uint8_t value)
{
    if (s_timer == nullptr) {
        esp_timer_create_args_t args = {};
        args.callback = flush_cb;
        args.name = "settings";
        if (esp_timer_create(&args, &s_timer) != ESP_OK) {
            ESP_LOGW(TAG, "No timer to save %s/%s", ns, key);
            s_timer = nullptr;
            return;
        }
    }
    bool queued = false;
    portENTER_CRITICAL(&s_lock);
    for (int i = 0; i < s_count; i++) {
        if ((strcmp(s_pending[i].ns, ns) == 0) && (strcmp(s_pending[i].key, key) == 0)) {
            s_pending[i].value = value;
            queued = true;
            break;
        }
    }
    if (!queued && (s_count < MAX_PENDING)) {
        s_pending[s_count++] = {ns, key, value};
        queued = true;
    }
    portEXIT_CRITICAL(&s_lock);
    if (!queued) {
        ESP_LOGW(TAG, "Too many settings waiting, %s/%s not saved", ns, key);
        return;
    }
    esp_timer_stop(s_timer);
    esp_timer_start_once(s_timer, 1000);
}

void settings_get_str(const char *ns, const char *key, char *out, size_t len)
{
    if ((out == nullptr) || (len == 0)) {
        return;
    }
    out[0] = '\0';
    nvs_handle_t h;
    if (nvs_open(ns, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    size_t n = len;
    if (nvs_get_str(h, key, out, &n) != ESP_OK) {
        out[0] = '\0';
    }
    nvs_close(h);
}

bool settings_save_str_later(const char *ns, const char *key, const char *value)
{
    size_t n = strlen(value);
    if (n >= SETTINGS_STR_MAX) {
        ESP_LOGW(TAG, "%s/%s not saved: %u bytes is too long", ns, key, (unsigned)n);
        return false;
    }
    if (!timer_ready(ns, key)) {
        return false;
    }
    bool queued = false;
    portENTER_CRITICAL(&s_lock);
    PendingStr *slot = nullptr;
    for (int i = 0; i < s_count_str; i++) {
        if ((strcmp(s_pending_str[i].ns, ns) == 0) && (strcmp(s_pending_str[i].key, key) == 0)) {
            slot = &s_pending_str[i];
            break;
        }
    }
    if ((slot == nullptr) && (s_count_str < MAX_PENDING_STR)) {
        slot = &s_pending_str[s_count_str++];
        slot->ns = ns;
        slot->key = key;
    }
    if (slot != nullptr) {
        memcpy(slot->value, value, n + 1);
        queued = true;
    }
    portEXIT_CRITICAL(&s_lock);
    if (!queued) {
        ESP_LOGW(TAG, "Too many strings waiting, %s/%s not saved", ns, key);
        return false;
    }
    esp_timer_stop(s_timer);
    esp_timer_start_once(s_timer, 1000);
    return true;
}
