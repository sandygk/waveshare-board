#pragma once

#include <cstdint>
#include <cstdlib>
#include <sys/statvfs.h>
#include "esp_err.h"

inline esp_err_t esp_vfs_fat_info(const char *base_path, uint64_t *total, uint64_t *free_bytes)
{
    struct statvfs st;
    if (statvfs(base_path, &st) != 0) {
        return ESP_FAIL;
    }
    *total = (uint64_t)st.f_blocks * st.f_frsize;
    *free_bytes = (uint64_t)st.f_bavail * st.f_frsize;
    const char *limit = getenv("SIM_FREE_BYTES");
    if (limit != nullptr) {
        *free_bytes = strtoull(limit, nullptr, 10);
    }
    return ESP_OK;
}
