// LVGL's heap (CONFIG_LV_USE_CUSTOM_MALLOC): every lv_malloc goes to PSRAM, and to internal RAM only when
// PSRAM is full. With the C library's malloc, LVGL's many small blocks (objects, styles, label text, draw
// tasks, radius mask caches) came out of internal RAM, which Wi-Fi and esp_timer need while a video plays.
// Display buffers are not affected: the LVGL adapter allocates those itself with DMA capable caps.

#include <stdlib.h>
#include "esp_heap_caps.h"
#include "lvgl.h"
#include "src/stdlib/lv_mem.h"

#define PSRAM_CAPS (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)

void lv_mem_init(void)
{
}

void lv_mem_deinit(void)
{
}

lv_mem_pool_t lv_mem_add_pool(void *mem, size_t bytes)
{
    LV_UNUSED(mem);
    LV_UNUSED(bytes);
    return NULL;
}

void lv_mem_remove_pool(lv_mem_pool_t pool)
{
    LV_UNUSED(pool);
}

void *lv_malloc_core(size_t size)
{
    void *p = heap_caps_malloc(size, PSRAM_CAPS);
    return (p != NULL) ? p : malloc(size);
}

void *lv_realloc_core(void *p, size_t new_size)
{
    if (p == NULL) {
        return lv_malloc_core(new_size);
    }
    void *q = heap_caps_realloc(p, new_size, PSRAM_CAPS);
    return (q != NULL) ? q : realloc(p, new_size);
}

void lv_free_core(void *p)
{
    heap_caps_free(p);
}

void lv_mem_monitor_core(lv_mem_monitor_t *mon_p)
{
    LV_UNUSED(mon_p);
}

lv_result_t lv_mem_test_core(void)
{
    return LV_RESULT_OK;
}
