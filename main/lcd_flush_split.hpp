#pragma once

#include <algorithm>
#include <cstddef>

namespace lcd_flush {

constexpr size_t MAX_CHUNK_BYTES = 16 * 1024;
constexpr int MIN_ROWS = 2;
constexpr int MIN_ROW_RETRIES = 25;

inline int chunk_rows(int width, int bytes_per_px, size_t max_bytes)
{
    if (width <= 0 || bytes_per_px <= 0) {
        return MIN_ROWS;
    }
    size_t row_bytes = (size_t)width * (size_t)bytes_per_px;
    int rows = (int)(max_bytes / row_bytes) & ~1;
    return std::max(rows, MIN_ROWS);
}

struct ChunkResult {
    int error = 0;
    int calls = 0;
    int rows_lost = 0;
};

template <typename Draw, typename WaitRetry>
ChunkResult draw_in_chunks(int y_start, int y_end, int width, int bytes_per_px, size_t max_bytes, Draw draw,
                           WaitRetry wait_retry)
{
    ChunkResult result;
    int rows = chunk_rows(width, bytes_per_px, max_bytes);
    int retries = 0;
    int y = y_start;
    while (y < y_end) {
        int n = std::min(rows, y_end - y);
        int err = draw(y, n);
        result.calls++;
        if (err == 0) {
            y += n;
            retries = 0;
            continue;
        }
        if (n > MIN_ROWS) {
            rows = std::max(MIN_ROWS, (n / 2) & ~1);
            continue;
        }
        if (retries < MIN_ROW_RETRIES) {
            retries++;
            wait_retry();
            continue;
        }
        if (result.error == 0) {
            result.error = err;
        }
        result.rows_lost += n;
        y += n;
        retries = 0;
    }
    return result;
}

} // namespace lcd_flush
