#pragma once

#include <cstdint>

// The display's panel IO as lcd_io.cpp sets it up at the link (see there).

// Transfers of the display that the SPI driver flagged as failed (a DMA underflow) since boot. esp_lcd was told they
// were done, so it keeps going; the rows they carried must be drawn again (lcd_flush.cpp does).
uint32_t lcd_io_failed_count(void);

// Color transfers finished on the display's IO since boot (one per esp_lcd_panel_draw_bitmap call), and when the
// n-th one ended (esp_timer microseconds, low 32 bits); false when it has not ended yet or is too long ago.
uint32_t lcd_io_color_done_count(void);
bool lcd_io_color_done_at(uint32_t n, uint32_t *us);
