#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <termios.h>
#include <thread>
#include <unistd.h>
#include "driver/usb_serial_jtag.h"
#include "../../main/screen_strip.hpp"
#include "../../main/usb_upload.hpp"

static int s_master = -1;
static const char *s_mount = nullptr;
static int s_corrupt_every = 0;
static std::atomic<int> s_reads{0};

const char *sim_mount_point(void)
{
    return s_mount;
}

// Stands in for the video player: it "plays" any file named busy.mjpeg.
static bool sim_in_use(const char *path)
{
    size_t n = strlen(path);
    const char *busy = "/busy.mjpeg";
    return (n >= strlen(busy)) && (strcmp(path + n - strlen(busy), busy) == 0);
}

esp_err_t usb_serial_jtag_driver_install(usb_serial_jtag_driver_config_t *cfg)
{
    (void)cfg;
    return ESP_OK;
}

int usb_serial_jtag_read_bytes(void *buf, uint32_t length, TickType_t ticks_to_wait)
{
    struct pollfd pfd = {s_master, POLLIN, 0};
    int timeout = (ticks_to_wait == portMAX_DELAY) ? -1 : (int)ticks_to_wait;
    int r = poll(&pfd, 1, timeout);
    if (r <= 0) {
        return 0;
    }
    ssize_t n = read(s_master, buf, length);
    if (n <= 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        return 0;
    }
    if ((s_corrupt_every > 0) && (n >= 64) && ((++s_reads % s_corrupt_every) == 0)) {
        ((uint8_t *)buf)[n / 2] ^= 0x55;
    }
    return (int)n;
}

// A fake screen for the screenshot command: SIM_SCREEN_W x SIM_SCREEN_H (default 480 x 480) with a known
// RGB565 pattern that test_sd_upload.py recomputes.
static int s_screen_w = 480;
static int s_screen_h = 480;
static uint8_t *s_strip = nullptr;

static uint16_t sim_pixel(int x, int y)
{
    return (uint16_t)(((x * 31 / (s_screen_w - 1)) << 11) | ((y * 63 / (s_screen_h - 1)) << 5) | ((x + y) & 31));
}

bool screen_strip_size(int *width, int *height)
{
    *width = s_screen_w;
    *height = s_screen_h;
    return true;
}

const uint8_t *screen_strip_take(int y0, int rows, size_t *stride)
{
    if (s_strip != nullptr) {
        return nullptr;
    }
    // A stride wider than the row, as LVGL may align it, so the sender must not assume packed rows.
    *stride = (size_t)s_screen_w * 2 + 64;
    s_strip = (uint8_t *)calloc((size_t)rows, *stride);
    for (int r = 0; r < rows; r++) {
        for (int x = 0; x < s_screen_w; x++) {
            uint16_t v = sim_pixel(x, y0 + r);
            s_strip[r * *stride + x * 2] = (uint8_t)(v & 0xFF);
            s_strip[r * *stride + x * 2 + 1] = (uint8_t)(v >> 8);
        }
    }
    return s_strip;
}

void screen_strip_release(void)
{
    free(s_strip);
    s_strip = nullptr;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: upload_sim <mount dir>\n");
        return 2;
    }
    s_mount = argv[1];
    const char *corrupt = getenv("SIM_CORRUPT_EVERY");
    s_corrupt_every = (corrupt != nullptr) ? atoi(corrupt) : 0;
    if (getenv("SIM_SCREEN_W") != nullptr) {
        s_screen_w = atoi(getenv("SIM_SCREEN_W"));
    }
    if (getenv("SIM_SCREEN_H") != nullptr) {
        s_screen_h = atoi(getenv("SIM_SCREEN_H"));
    }

    s_master = posix_openpt(O_RDWR | O_NOCTTY);
    if ((s_master < 0) || (grantpt(s_master) != 0) || (unlockpt(s_master) != 0)) {
        perror("pty");
        return 1;
    }
    const char *slave_name = ptsname(s_master);
    int slave = open(slave_name, O_RDWR | O_NOCTTY);
    struct termios t;
    tcgetattr(slave, &t);
    cfmakeraw(&t);
    tcsetattr(slave, TCSANOW, &t);

    dup2(s_master, STDOUT_FILENO);
    fprintf(stderr, "%s\n", slave_name);
    fflush(stderr);

    usb_upload_set_in_use_check(sim_in_use);
    usb_upload_start();
    int tick = 0;
    while (true) {
        printf("I (%d) Noise: background log line %d\n", tick * 7, tick);
        fflush(stdout);
        tick++;
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
}
