#pragma once

#include <cstddef>
#include <cstdint>

// Screen size in pixels; false when there is no display yet.
bool screen_strip_size(int *width, int *height);

// Renders screen rows y0 to y0 + rows - 1 as RGB565 (little endian), row after row with `*stride` bytes per
// row. Holds one strip at a time: call screen_strip_release() before the next one. nullptr on failure.
const uint8_t *screen_strip_take(int y0, int rows, size_t *stride);
void screen_strip_release(void);
