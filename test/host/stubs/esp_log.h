#pragma once

#include <cstdio>
#include "esp_err.h"

#define SIM_LOG(level, tag, fmt, ...) do { printf(level " (sim) %s: " fmt "\n", tag, ##__VA_ARGS__); fflush(stdout); } while (0)
#define ESP_LOGE(tag, fmt, ...) SIM_LOG("E", tag, fmt, ##__VA_ARGS__)
#define ESP_LOGW(tag, fmt, ...) SIM_LOG("W", tag, fmt, ##__VA_ARGS__)
#define ESP_LOGI(tag, fmt, ...) SIM_LOG("I", tag, fmt, ##__VA_ARGS__)
