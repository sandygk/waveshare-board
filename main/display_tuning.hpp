#pragma once

#include <cstddef>
#include <cstdint>

// The display's speed settings, each set at the link in main/lcd_io.cpp (the BSP that makes the display is a managed
// component the component manager overwrites). Each one can be changed on its own. Host tested
// (test/host/test_lcd_flush.cpp, and test_control_panel.cpp's wiring checks).
namespace display_tuning {

// The QSPI pixel clock. The BSP's CO5300_PANEL_IO_QSPI_CONFIG sets 40 MHz. The S3's SPI clock divides 80 MHz, so it
// can only be 80, 40 or 26.7 MHz; the CO5300 datasheet's shortest write clock period is 20 ns (50 MHz). Set back to
// 40000000 for the BSP's speed.
constexpr uint32_t QSPI_HZ = 40000000;

// The height of LVGL's two draw strips (PSRAM). The BSP sets 50. Taller strips mean fewer strips per frame, so less
// time per frame spent starting each one (and on the control panel drawn over each). Each strip is a block of
// 480 x DRAW_ROWS x 2 bytes. Set back to 50 for the BSP's size.
constexpr int DRAW_ROWS = 50;

constexpr uint32_t APB_SPI_SOURCE_HZ = 80000000;
constexpr int BSP_DRAW_ROWS = 50;
constexpr size_t draw_strip_bytes(int rows)
{
    return (size_t)480 * (size_t)rows * 2;
}

} // namespace display_tuning
