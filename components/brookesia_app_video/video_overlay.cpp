#include "video_overlay.hpp"
#include <cstdint>
#include <cstring>
#include "esp_heap_caps.h"
#include "esp_timer.h"

namespace esp_brookesia::apps::video {

Overlay::Overlay()
{
    memset(_row_keep, OVERLAY_ALPHA_MAX, sizeof(_row_keep));
    _lock = xSemaphoreCreateMutex();
}

Overlay::~Overlay()
{
    for (auto &slot : _slots) {
        if (slot.lender < 0) {
            heap_caps_free(slot.block);
        }
    }
    if (_lock != nullptr) {
        vSemaphoreDelete(_lock);
    }
}

void Overlay::take_back_locked(int owner, size_t used)
{
    for (auto &slot : _slots) {
        if ((slot.lender == owner) && (slot.offset < used)) {
            slot.block = nullptr;
            slot.capacity = 0;
            slot.img = OverlayImage();
            slot.group = 0;
            slot.lender = -1;
            slot.offset = 0;
            slot.used = 0;
        }
    }
}

// A block the slot let go of: freed when it was the slot's own, never when it was a part of another's.
void Overlay::free_own(void *old_block, int old_lender)
{
    if (old_lender < 0) {
        heap_caps_free(old_block);
    }
}

bool Overlay::share(int owner, size_t offset, int id, size_t bytes)
{
    if ((owner < 0) || (owner >= MAX_IMAGES) || (id < 0) || (id >= MAX_IMAGES) || (owner == id) ||
            ((offset & 7) != 0) || (_lock == nullptr)) {
        return false;
    }
    Slot &own = _slots[owner];
    Slot &slot = _slots[id];
    if ((own.block == nullptr) || (own.lender >= 0) || (offset > own.capacity) || (bytes > own.capacity - offset)) {
        return false;
    }
    if ((slot.lender == owner) && (slot.offset == offset) && (slot.capacity >= bytes)) {
        return true;
    }
    xSemaphoreTake(_lock, portMAX_DELAY);
    // The part was the owner's picture or another slot's part: they lose it (the owner's picture is then empty).
    if (offset < own.used) {
        own.img = OverlayImage();
        own.group = 0;
        own.used = 0;
    }
    for (int i = 0; i < MAX_IMAGES; i++) {
        Slot &other = _slots[i];
        if ((i != id) && (other.lender == owner) && (other.offset < offset + bytes) &&
                (offset < other.offset + other.capacity)) {
            other.block = nullptr;
            other.capacity = 0;
            other.img = OverlayImage();
            other.group = 0;
            other.lender = -1;
            other.offset = 0;
            other.used = 0;
        }
    }
    void *old = slot.block;
    int old_lender = slot.lender;
    slot.block = (uint8_t *)own.block + offset;
    slot.capacity = bytes;
    slot.img = OverlayImage();
    slot.group = 0;
    slot.lender = owner;
    slot.offset = offset;
    slot.used = 0;
    xSemaphoreGive(_lock);
    free_own(old, old_lender);
    return true;
}

bool Overlay::set_image(int id, const uint8_t *argb, int stride_bytes, int x, int y, int w, int h)
{
    if ((id < 0) || (id >= MAX_IMAGES) || (w <= 0) || (h <= 0) || (_lock == nullptr)) {
        return false;
    }
    size_t bytes = overlay_block_bytes(w, h);
    Slot &slot = _slots[id];
    // The display task draws this slot under the lock, so the picture is rewritten under it too. Whether it
    // fits is read under the lock as well: a shared part can be taken back by another task until then.
    xSemaphoreTake(_lock, portMAX_DELAY);
    if ((slot.block != nullptr) && (bytes <= slot.capacity)) {
        take_back_locked(id, bytes);
        slot.used = bytes;
        slot.img = overlay_layout(slot.block, x, y, w, h);
        slot.group = 0;
        overlay_from_argb8888(argb, stride_bytes, &slot.img);
        xSemaphoreGive(_lock);
        return true;
    }
    xSemaphoreGive(_lock);
    uint8_t *block = (uint8_t *)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (block == nullptr) {
        return false;
    }
    OverlayImage img = overlay_layout(block, x, y, w, h);
    overlay_from_argb8888(argb, stride_bytes, &img);

    xSemaphoreTake(_lock, portMAX_DELAY);
    take_back_locked(id, SIZE_MAX);
    void *old = slot.block;
    int old_lender = slot.lender;
    slot.img = img;
    slot.group = 0;
    slot.block = block;
    slot.capacity = bytes;
    slot.lender = -1;
    slot.offset = 0;
    slot.used = bytes;
    xSemaphoreGive(_lock);
    free_own(old, old_lender);
    return true;
}

namespace {

void copy_pixels(const OverlayImage &src, OverlayImage *dst)
{
    size_t px = (size_t)src.w * src.h;
    memcpy(dst->color, src.color, px * sizeof(uint16_t));
    memcpy(dst->span, src.span, (size_t)src.h * 2 * sizeof(uint16_t));
    memcpy(dst->alpha, src.alpha, px);
}

} // namespace

bool Overlay::copy_image(int id, const OverlayImage &src)
{
    if ((id < 0) || (id >= MAX_IMAGES) || (src.w <= 0) || (src.h <= 0) || (src.color == nullptr) || (_lock == nullptr)) {
        return false;
    }
    size_t bytes = overlay_block_bytes(src.w, src.h);
    Slot &slot = _slots[id];
    int64_t t0 = esp_timer_get_time();
    xSemaphoreTake(_lock, portMAX_DELAY);
    int64_t t1 = esp_timer_get_time();
    if ((slot.block != nullptr) && (bytes <= slot.capacity)) {
        take_back_locked(id, bytes);
        slot.used = bytes;
        slot.img = overlay_layout(slot.block, src.x, src.y, src.w, src.h);
        slot.group = 0;
        copy_pixels(src, &slot.img);
        int64_t t2 = esp_timer_get_time();
        xSemaphoreGive(_lock);
        _copy_wait_us = (uint32_t)(t1 - t0);
        _copy_hold_us = (uint32_t)(t2 - t1);
        return true;
    }
    xSemaphoreGive(_lock);
    uint8_t *block = (uint8_t *)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (block == nullptr) {
        return false;
    }
    OverlayImage img = overlay_layout(block, src.x, src.y, src.w, src.h);
    copy_pixels(src, &img);

    xSemaphoreTake(_lock, portMAX_DELAY);
    take_back_locked(id, SIZE_MAX);
    void *old = slot.block;
    int old_lender = slot.lender;
    slot.img = img;
    slot.group = 0;
    slot.block = block;
    slot.capacity = bytes;
    slot.lender = -1;
    slot.offset = 0;
    slot.used = bytes;
    xSemaphoreGive(_lock);
    free_own(old, old_lender);
    return true;
}

bool Overlay::copy_group(int id, const OverlayImage *src, int n)
{
    if ((id < 0) || (id >= MAX_IMAGES) || (src == nullptr) || (n <= 0) || (_lock == nullptr)) {
        return false;
    }
    size_t bytes = overlay_group_bytes(src, n);
    Slot &slot = _slots[id];
    int64_t t0 = esp_timer_get_time();
    xSemaphoreTake(_lock, portMAX_DELAY);
    int64_t t1 = esp_timer_get_time();
    if ((slot.block != nullptr) && (bytes <= slot.capacity)) {
        take_back_locked(id, bytes);
        slot.used = bytes;
        overlay_group_copy(slot.block, src, n);
        slot.group = n;
        int64_t t2 = esp_timer_get_time();
        xSemaphoreGive(_lock);
        _copy_wait_us = (uint32_t)(t1 - t0);
        _copy_hold_us = (uint32_t)(t2 - t1);
        return true;
    }
    xSemaphoreGive(_lock);
    uint8_t *block = (uint8_t *)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (block == nullptr) {
        return false;
    }
    overlay_group_copy(block, src, n);

    xSemaphoreTake(_lock, portMAX_DELAY);
    take_back_locked(id, SIZE_MAX);
    void *old = slot.block;
    int old_lender = slot.lender;
    slot.img = OverlayImage();
    slot.group = n;
    slot.block = block;
    slot.capacity = bytes;
    slot.lender = -1;
    slot.offset = 0;
    slot.used = bytes;
    xSemaphoreGive(_lock);
    free_own(old, old_lender);
    return true;
}

bool Overlay::reserve(int id, size_t bytes)
{
    if ((id < 0) || (id >= MAX_IMAGES) || (_lock == nullptr)) {
        return false;
    }
    Slot &slot = _slots[id];
    if (slot.capacity >= bytes) {
        return true;
    }
    if (slot.block != nullptr) {
        return false;  // it holds a picture; set_image and copy_image grow it
    }
    void *block = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (block == nullptr) {
        return false;
    }
    xSemaphoreTake(_lock, portMAX_DELAY);
    slot.img = OverlayImage();
    slot.group = 0;
    slot.block = block;
    slot.capacity = bytes;
    xSemaphoreGive(_lock);
    return true;
}

void Overlay::clear_image(int id)
{
    if ((id < 0) || (id >= MAX_IMAGES) || (_lock == nullptr)) {
        return;
    }
    xSemaphoreTake(_lock, portMAX_DELAY);
    take_back_locked(id, SIZE_MAX);
    Slot &slot = _slots[id];
    void *old = slot.block;
    int old_lender = slot.lender;
    slot.block = nullptr;
    slot.capacity = 0;
    slot.img = OverlayImage();
    slot.group = 0;
    slot.lender = -1;
    slot.offset = 0;
    slot.used = 0;
    xSemaphoreGive(_lock);
    free_own(old, old_lender);
}

void Overlay::set_visible(int id, bool visible)
{
    if ((id >= 0) && (id < MAX_IMAGES)) {
        _slots[id].visible = visible;
    }
}

void Overlay::set_fade(int id, int fade)
{
    if ((id >= 0) && (id < MAX_IMAGES)) {
        _slots[id].fade = (fade < 0) ? 0 : ((fade > OVERLAY_ALPHA_MAX) ? OVERLAY_ALPHA_MAX : fade);
    }
}

void Overlay::set_row_keep(const uint8_t *keep)
{
    if (_lock == nullptr) {
        return;
    }
    bool shade = false;
    for (int i = 0; i < ROWS; i++) {
        shade |= (keep[i] < OVERLAY_ALPHA_MAX);
    }
    xSemaphoreTake(_lock, portMAX_DELAY);
    memcpy(_row_keep, keep, sizeof(_row_keep));
    _shade = shade;
    xSemaphoreGive(_lock);
}

void Overlay::compose(uint16_t *strip, int sx, int sy, int sw, int rows)
{
    if (_lock == nullptr) {
        return;
    }
    int64_t t0 = esp_timer_get_time();
    xSemaphoreTake(_lock, portMAX_DELAY);
    uint32_t waited = (uint32_t)(esp_timer_get_time() - t0);
    if (waited > _compose_wait_max_us) {
        _compose_wait_max_us = waited;
    }
    if (_shade) {
        for (int r = 0; r < rows; r++) {
            int y = sy + r;
            if ((y >= 0) && (y < ROWS)) {
                darken_be(strip + (size_t)r * sw, sw, _row_keep[y]);
            }
        }
    }
    for (auto &slot : _slots) {
        if (!slot.visible || (slot.block == nullptr)) {
            continue;
        }
        if (slot.group > 0) {
            const OverlayImage *group = (const OverlayImage *)slot.block;
            for (int i = 0; i < slot.group; i++) {
                blend_be(strip, sx, sy, sw, rows, group[i], slot.fade);
            }
        } else {
            blend_be(strip, sx, sy, sw, rows, slot.img, slot.fade);
        }
    }
    xSemaphoreGive(_lock);
}

Overlay::LockStats Overlay::take_lock_stats()
{
    LockStats st = {_copy_wait_us, _copy_hold_us, _compose_wait_max_us};
    _compose_wait_max_us = 0;
    return st;
}

} // namespace esp_brookesia::apps::video
