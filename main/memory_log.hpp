#pragma once

#include "esp_heap_caps.h"
#include "esp_log.h"

inline void memory_log(const char *tag, const char *when)
{
    ESP_LOGI(tag, "Memory %s: internal free %u (largest block %u), internal DMA free %u (largest block %u), "
             "PSRAM free %u", when, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}
