#include "usb_upload.hpp"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include "bsp/esp-bsp.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "screen_strip.hpp"

static const char *UP_TAG = "SDUpload";

static constexpr uint8_t UP_MAGIC[4] = {0xA5, 'S', 'D', 'U'};
static constexpr uint32_t UP_PROTOCOL = 1;
static constexpr size_t UP_CHUNK_MAX = 16384;
static constexpr size_t UP_SMALL_MAX = 255;
static constexpr int UP_FRAME_TIMEOUT_MS = 2000;
static constexpr int64_t UP_IDLE_ABORT_US = 30LL * 1000 * 1000;
static constexpr uint64_t UP_FREE_MARGIN = 1024 * 1024;
static constexpr size_t UP_NAME_MAX = 80;
static constexpr size_t UP_PATH_MAX = 300;
static constexpr size_t UP_DIR_MAX = 32;
static constexpr uint32_t UP_RX_RING = 8192;
static constexpr uint32_t UP_TX_RING = 2048;
static constexpr int UP_SHOT_ROWS_MAX = 32;

struct UpRx {
    uint8_t buf[256];
    size_t len;
    size_t pos;
};

struct UpXfer {
    bool active;
    int fd;
    uint8_t *buf;
    uint32_t size;
    uint32_t crc_expected;
    uint32_t crc_running;
    uint32_t received;
    uint32_t next_seq;
    int64_t start_us;
    int64_t last_us;
    char tmp_path[UP_PATH_MAX];
    char final_path[UP_PATH_MAX];
};

static UpRx s_rx;
static UpXfer s_xfer = {false, -1};
static uint8_t s_small[UP_SMALL_MAX + 1];
static bool (*s_in_use)(const char *path) = nullptr;
static constexpr int64_t UP_BUSY_US = 5LL * 1000 * 1000;
static std::atomic<int64_t> s_last_frame_us{INT64_MIN / 2};

static uint32_t up_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void up_reply(const char *fmt, ...)
{
    char line[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    printf("@SDU %s\n", line);
    fflush(stdout);
}

static bool up_byte(uint8_t *out, TickType_t wait)
{
    if (s_rx.pos >= s_rx.len) {
        int n = usb_serial_jtag_read_bytes(s_rx.buf, sizeof(s_rx.buf), wait);
        if (n <= 0) {
            return false;
        }
        s_rx.len = (size_t)n;
        s_rx.pos = 0;
    }
    *out = s_rx.buf[s_rx.pos++];
    return true;
}

static bool up_read(uint8_t *dst, size_t n, int timeout_ms)
{
    int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    while (n > 0) {
        if (s_rx.pos < s_rx.len) {
            size_t k = std::min(n, s_rx.len - s_rx.pos);
            memcpy(dst, s_rx.buf + s_rx.pos, k);
            s_rx.pos += k;
            dst += k;
            n -= k;
            continue;
        }
        int64_t left_us = deadline - esp_timer_get_time();
        if (left_us <= 0) {
            return false;
        }
        int r = usb_serial_jtag_read_bytes(dst, n, pdMS_TO_TICKS(left_us / 1000) + 1);
        if (r > 0) {
            dst += r;
            n -= (size_t)r;
        }
    }
    return true;
}

static bool up_sd_info(uint64_t *total, uint64_t *free_bytes)
{
    return esp_vfs_fat_info(BSP_SD_MOUNT_POINT, total, free_bytes) == ESP_OK;
}

static bool up_folder_ok(const char *folder)
{
    return (strcmp(folder, "videos") == 0) || (strcmp(folder, "pictures") == 0) || (strcmp(folder, "compare") == 0) ||
           (strcmp(folder, "poker") == 0) || (strcmp(folder, "orbit") == 0);
}

static bool up_name_ok(const char *name)
{
    size_t n = strlen(name);
    if ((n == 0) || (n > UP_NAME_MAX) || (name[0] == '.')) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)name[i];
        if (!isalnum(c) && (c != '.') && (c != '_') && (c != '-') && (c != '+')) {
            return false;
        }
    }
    return true;
}

static void up_xfer_reset(bool remove_tmp)
{
    if (s_xfer.fd >= 0) {
        close(s_xfer.fd);
    }
    if (remove_tmp && s_xfer.active) {
        unlink(s_xfer.tmp_path);
    }
    if (s_xfer.buf != nullptr) {
        heap_caps_free(s_xfer.buf);
    }
    memset(&s_xfer, 0, sizeof(s_xfer));
    s_xfer.fd = -1;
}

static void up_abort(const char *reason)
{
    if (s_xfer.active) {
        ESP_LOGW(UP_TAG, "Upload of %s aborted: %s", s_xfer.final_path, reason);
    }
    up_xfer_reset(true);
}

static void up_handle_hello(void)
{
    uint64_t total = 0;
    uint64_t free_bytes = 0;
    bool mounted = up_sd_info(&total, &free_bytes);
    up_reply("HELLO %u %d %u %u", (unsigned)UP_PROTOCOL, mounted ? 1 : 0, (unsigned)UP_CHUNK_MAX,
             (unsigned)(free_bytes / 1024));
}

static void up_handle_list(const char *folder)
{
    if (!up_folder_ok(folder)) {
        up_reply("ERR badfolder");
        return;
    }
    uint64_t total = 0;
    uint64_t free_bytes = 0;
    if (!up_sd_info(&total, &free_bytes)) {
        up_reply("ERR nosd");
        return;
    }
    char path[UP_DIR_MAX];
    if (snprintf(path, sizeof(path), "%s/%s", BSP_SD_MOUNT_POINT, folder) >= (int)sizeof(path)) {
        up_reply("ERR badfolder");
        return;
    }
    DIR *dir = opendir(path);
    if (dir == nullptr) {
        up_reply("ERR nofolder");
        return;
    }
    unsigned count = 0;
    struct dirent *de = nullptr;
    while ((de = readdir(dir)) != nullptr) {
        char file[UP_PATH_MAX];
        snprintf(file, sizeof(file), "%s/%s", path, de->d_name);
        struct stat st = {};
        if ((stat(file, &st) != 0) || !S_ISREG(st.st_mode)) {
            continue;
        }
        up_reply("FILE %lu %s", (unsigned long)st.st_size, de->d_name);
        count++;
    }
    closedir(dir);
    up_reply("LISTEND %u %u", count, (unsigned)(free_bytes / 1024));
}

static void up_handle_put(char *payload)
{
    if (s_xfer.active) {
        up_abort("replaced by a new upload");
    }
    char folder[16] = "";
    char name[UP_NAME_MAX + 2] = "";
    unsigned long size = 0;
    unsigned long crc = 0;
    if (sscanf(payload, "%15[^/]/%81s %lu %lx", folder, name, &size, &crc) != 4) {
        up_reply("ERR badheader");
        return;
    }
    if (!up_folder_ok(folder)) {
        up_reply("ERR badfolder");
        return;
    }
    if (!up_name_ok(name)) {
        up_reply("ERR badname");
        return;
    }
    if (size > 0xFFFFFFFFUL) {
        up_reply("ERR toolarge");
        return;
    }
    uint64_t total = 0;
    uint64_t free_bytes = 0;
    if (!up_sd_info(&total, &free_bytes)) {
        up_reply("ERR nosd");
        return;
    }
    if (free_bytes < (uint64_t)size + UP_FREE_MARGIN) {
        up_reply("ERR nospace %u", (unsigned)(free_bytes / 1024));
        return;
    }
    char dir_path[UP_DIR_MAX];
    snprintf(dir_path, sizeof(dir_path), "%s/%s", BSP_SD_MOUNT_POINT, folder);
    if ((mkdir(dir_path, 0775) != 0) && (errno != EEXIST)) {
        up_reply("ERR mkdir %d", errno);
        return;
    }

    s_xfer.buf = (uint8_t *)heap_caps_malloc(UP_CHUNK_MAX, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (s_xfer.buf == nullptr) {
        s_xfer.buf = (uint8_t *)heap_caps_malloc(UP_CHUNK_MAX, MALLOC_CAP_8BIT);
    }
    if (s_xfer.buf == nullptr) {
        up_reply("ERR nomem");
        return;
    }
    snprintf(s_xfer.final_path, sizeof(s_xfer.final_path), "%s/%s", dir_path, name);
    snprintf(s_xfer.tmp_path, sizeof(s_xfer.tmp_path), "%s/%s.part", dir_path, name);
    s_xfer.fd = open(s_xfer.tmp_path, O_WRONLY | O_CREAT | O_TRUNC, 0664);
    if (s_xfer.fd < 0) {
        int err = errno;
        up_xfer_reset(false);
        up_reply("ERR open %d", err);
        return;
    }
    s_xfer.active = true;
    s_xfer.size = (uint32_t)size;
    s_xfer.crc_expected = (uint32_t)crc;
    s_xfer.start_us = esp_timer_get_time();
    s_xfer.last_us = s_xfer.start_us;
    ESP_LOGI(UP_TAG, "Receiving %s (%lu bytes)", s_xfer.final_path, size);
    up_reply("READY %u", (unsigned)UP_CHUNK_MAX);
}

// Removes one regular file from an allowed folder: no wildcards (the name check allows only letters,
// digits and . _ + -), no paths and no folders.
static void up_handle_rm(const char *payload)
{
    if (s_xfer.active) {
        up_reply("ERR busy");
        return;
    }
    char folder[16] = "";
    char name[UP_NAME_MAX + 2] = "";
    char extra = 0;
    if (sscanf(payload, "%15[^/]/%81s%c", folder, name, &extra) != 2) {
        up_reply("ERR badheader");
        return;
    }
    if (!up_folder_ok(folder)) {
        up_reply("ERR badfolder");
        return;
    }
    if (!up_name_ok(name)) {
        up_reply("ERR badname");
        return;
    }
    uint64_t total = 0;
    uint64_t free_bytes = 0;
    if (!up_sd_info(&total, &free_bytes)) {
        up_reply("ERR nosd");
        return;
    }
    char path[UP_PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s/%s", BSP_SD_MOUNT_POINT, folder, name);
    struct stat st = {};
    if (stat(path, &st) != 0) {
        up_reply("ERR nofile");
        return;
    }
    if (!S_ISREG(st.st_mode)) {
        up_reply("ERR notfile");
        return;
    }
    if ((s_in_use != nullptr) && s_in_use(path)) {
        up_reply("ERR inuse");
        return;
    }
    if (unlink(path) != 0) {
        up_reply("ERR unlink %d", errno);
        return;
    }
    ESP_LOGI(UP_TAG, "Removed %s (%lu bytes)", path, (unsigned long)st.st_size);
    up_reply("REMOVED %lu %s", (unsigned long)st.st_size, name);
}

static void up_handle_data(uint32_t seq, const uint8_t *data, uint32_t n)
{
    if ((seq + 1) == s_xfer.next_seq) {
        up_reply("ACK %u %u", (unsigned)seq, (unsigned)s_xfer.received);
        return;
    }
    if (seq != s_xfer.next_seq) {
        up_reply("NAK %u order %u", (unsigned)seq, (unsigned)s_xfer.next_seq);
        return;
    }
    if ((uint64_t)s_xfer.received + n > s_xfer.size) {
        up_reply("NAK %u toolong", (unsigned)seq);
        return;
    }
    size_t done = 0;
    while (done < n) {
        ssize_t w = write(s_xfer.fd, data + done, n - done);
        if (w <= 0) {
            int err = errno;
            up_abort("SD write failed");
            up_reply("ERR write %d", err);
            return;
        }
        done += (size_t)w;
    }
    s_xfer.crc_running = esp_rom_crc32_le(s_xfer.crc_running, data, n);
    s_xfer.received += n;
    s_xfer.next_seq++;
    up_reply("ACK %u %u", (unsigned)seq, (unsigned)s_xfer.received);
}

static bool up_crc_of_file(const char *path, uint8_t *buf, uint32_t *crc_out, uint32_t *size_out)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        return false;
    }
    uint32_t crc = 0;
    uint32_t size = 0;
    while (true) {
        ssize_t r = read(fd, buf, UP_CHUNK_MAX);
        if (r < 0) {
            close(fd);
            return false;
        }
        if (r == 0) {
            break;
        }
        crc = esp_rom_crc32_le(crc, buf, (uint32_t)r);
        size += (uint32_t)r;
    }
    close(fd);
    *crc_out = crc;
    *size_out = size;
    return true;
}

static void up_handle_end(void)
{
    if (s_xfer.received != s_xfer.size) {
        up_reply("ERR short %u", (unsigned)s_xfer.received);
        up_abort("ended early");
        return;
    }
    if (s_xfer.crc_running != s_xfer.crc_expected) {
        up_reply("ERR crc %08x", (unsigned)s_xfer.crc_running);
        up_abort("received data CRC mismatch");
        return;
    }
    fsync(s_xfer.fd);
    close(s_xfer.fd);
    s_xfer.fd = -1;
    up_reply("VERIFY");
    uint32_t crc = 0;
    uint32_t size = 0;
    if (!up_crc_of_file(s_xfer.tmp_path, s_xfer.buf, &crc, &size)) {
        up_reply("ERR readback");
        up_abort("read back failed");
        return;
    }
    if ((size != s_xfer.size) || (crc != s_xfer.crc_expected)) {
        up_reply("ERR verify %u %08x", (unsigned)size, (unsigned)crc);
        up_abort("CRC of the file on the card does not match");
        return;
    }
    struct stat st = {};
    if (stat(s_xfer.final_path, &st) == 0) {
        unlink(s_xfer.final_path);
    }
    if (rename(s_xfer.tmp_path, s_xfer.final_path) != 0) {
        int err = errno;
        up_reply("ERR rename %d", err);
        up_abort("rename failed");
        return;
    }
    int64_t us = esp_timer_get_time() - s_xfer.start_us;
    ESP_LOGI(UP_TAG, "Saved %s (%u bytes, CRC %08x) in %.1f s, %.0f KB/s", s_xfer.final_path,
             (unsigned)size, (unsigned)crc, us / 1e6, (us > 0) ? (size / 1024.0) / (us / 1e6) : 0.0);
    up_reply("DONE %u %08x", (unsigned)size, (unsigned)crc);
    up_xfer_reset(false);
}

static const char UP_B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static size_t up_base64(const uint8_t *src, size_t n, char *out)
{
    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)src[i] << 16;
        if (i + 1 < n) {
            v |= (uint32_t)src[i + 1] << 8;
        }
        if (i + 2 < n) {
            v |= src[i + 2];
        }
        out[o++] = UP_B64[(v >> 18) & 63];
        out[o++] = UP_B64[(v >> 12) & 63];
        out[o++] = (i + 1 < n) ? UP_B64[(v >> 6) & 63] : '=';
        out[o++] = (i + 2 < n) ? UP_B64[v & 63] : '=';
    }
    out[o] = '\0';
    return o;
}

// "y0 rows": sends those screen rows as RGB565 (little endian), one "PX y crc32 base64" line per row.
// screen_strip holds one strip of at most 32 rows at a time (30 KB for 480 px), so a full screen goes strip by strip.
static void up_handle_shot(const char *payload)
{
    if (s_xfer.active) {
        up_reply("ERR busy");
        return;
    }
    int y0 = 0;
    int rows = 0;
    if (sscanf(payload, "%d %d", &y0, &rows) != 2) {
        up_reply("ERR badheader");
        return;
    }
    int width = 0;
    int height = 0;
    if (!screen_strip_size(&width, &height)) {
        up_reply("ERR nodisplay");
        return;
    }
    if ((y0 < 0) || (rows < 0) || (rows > UP_SHOT_ROWS_MAX) || (y0 + rows > height)) {
        up_reply("ERR badrange %d %d", width, height);
        return;
    }
    up_reply("SHOT %d %d %d %d", width, height, y0, rows);
    if (rows == 0) {
        up_reply("SHOTEND %d 0", y0);
        return;
    }
    size_t row_bytes = (size_t)width * 2;
    char *line = (char *)heap_caps_malloc((row_bytes + 2) / 3 * 4 + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (line == nullptr) {
        line = (char *)heap_caps_malloc((row_bytes + 2) / 3 * 4 + 1, MALLOC_CAP_8BIT);
    }
    if (line == nullptr) {
        up_reply("ERR nomem");
        return;
    }
    size_t stride = 0;
    const uint8_t *strip = screen_strip_take(y0, rows, &stride);
    if (strip == nullptr) {
        heap_caps_free(line);
        up_reply("ERR nomem");
        return;
    }
    for (int r = 0; r < rows; r++) {
        const uint8_t *row = strip + (size_t)r * stride;
        uint32_t crc = esp_rom_crc32_le(0, row, row_bytes);
        up_base64(row, row_bytes, line);
        printf("@SDU PX %d %08x %s\n", y0 + r, (unsigned)crc, line);
    }
    fflush(stdout);
    screen_strip_release();
    heap_caps_free(line);
    up_reply("SHOTEND %d %d", y0, rows);
}

static void up_handle_frame(void)
{
    uint8_t hdr[5];
    if (!up_read(hdr, sizeof(hdr), UP_FRAME_TIMEOUT_MS)) {
        return;
    }
    uint8_t type = hdr[0];
    uint32_t len = up_le32(hdr + 1);
    uint8_t *payload = s_small;
    if (type == 'D') {
        if (!s_xfer.active) {
            up_reply("ERR noxfer");
            return;
        }
        if ((len < 4) || (len > UP_CHUNK_MAX + 4)) {
            up_reply("NAK - badlen");
            return;
        }
        payload = s_xfer.buf;
    } else if (len > UP_SMALL_MAX) {
        up_reply("NAK - badlen");
        return;
    }
    uint8_t *dst = payload;
    uint8_t seq_bytes[4];
    uint32_t body = len;
    if (type == 'D') {
        if (!up_read(seq_bytes, 4, UP_FRAME_TIMEOUT_MS)) {
            return;
        }
        body = len - 4;
    }
    uint8_t crc_bytes[4];
    if (!up_read(dst, body, UP_FRAME_TIMEOUT_MS) || !up_read(crc_bytes, 4, UP_FRAME_TIMEOUT_MS)) {
        up_reply("NAK - timeout");
        return;
    }
    uint32_t crc = esp_rom_crc32_le(0, hdr, sizeof(hdr));
    if (type == 'D') {
        crc = esp_rom_crc32_le(crc, seq_bytes, 4);
    }
    crc = esp_rom_crc32_le(crc, dst, body);
    if (crc != up_le32(crc_bytes)) {
        up_reply("NAK - crc");
        return;
    }
    if (s_xfer.active) {
        s_xfer.last_us = esp_timer_get_time();
    }

    switch (type) {
    case 'I':
        up_handle_hello();
        break;
    case 'L':
        s_small[body] = '\0';
        up_handle_list((char *)s_small);
        break;
    case 'P':
        s_small[body] = '\0';
        up_handle_put((char *)s_small);
        break;
    case 'R':
        s_small[body] = '\0';
        up_handle_rm((char *)s_small);
        break;
    case 'G':
        s_small[body] = '\0';
        up_handle_shot((char *)s_small);
        break;
    case 'D':
        up_handle_data(up_le32(seq_bytes), payload, body);
        break;
    case 'E':
        if (!s_xfer.active) {
            up_reply("ERR noxfer");
        } else {
            up_handle_end();
        }
        break;
    case 'A':
        up_abort("cancelled by the host");
        up_reply("ABORTED");
        break;
    default:
        up_reply("ERR badtype");
        break;
    }
}

static void up_task(void *arg)
{
    (void)arg;
    size_t match = 0;
    while (true) {
        TickType_t wait = s_xfer.active ? pdMS_TO_TICKS(1000) : portMAX_DELAY;
        uint8_t b = 0;
        if (!up_byte(&b, wait)) {
            if (s_xfer.active && (esp_timer_get_time() - s_xfer.last_us > UP_IDLE_ABORT_US)) {
                up_abort("no data for 30 s");
            }
            continue;
        }
        if (b == UP_MAGIC[match]) {
            match++;
        } else {
            match = (b == UP_MAGIC[0]) ? 1 : 0;
        }
        if (match < sizeof(UP_MAGIC)) {
            continue;
        }
        match = 0;
        s_last_frame_us.store(esp_timer_get_time());
        up_handle_frame();
    }
}

bool usb_upload_busy(void)
{
    return (esp_timer_get_time() - s_last_frame_us.load()) < UP_BUSY_US;
}

void usb_upload_set_in_use_check(bool (*in_use)(const char *path))
{
    s_in_use = in_use;
}

void usb_upload_start(void)
{
    usb_serial_jtag_driver_config_t cfg = {};
    cfg.rx_buffer_size = UP_RX_RING;
    cfg.tx_buffer_size = UP_TX_RING;
    esp_err_t ret = usb_serial_jtag_driver_install(&cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(UP_TAG, "USB Serial/JTAG driver install failed: %s, SD upload off", esp_err_to_name(ret));
        return;
    }
    usb_serial_jtag_vfs_use_driver();
    if (xTaskCreate(up_task, "sd_upload", 4096, nullptr, 3, nullptr) != pdPASS) {
        ESP_LOGE(UP_TAG, "Create SD upload task failed, SD upload off");
        return;
    }
    ESP_LOGI(UP_TAG, "SD upload over USB ready (tools/sd_upload.py)");
}
