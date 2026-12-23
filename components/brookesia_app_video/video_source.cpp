#include "video_source.hpp"
#include <algorithm>
#include <cstring>
#include <fcntl.h>
#include <strings.h>
#include <unistd.h>
#include "esp_heap_caps.h"
#include "esp_log.h"

namespace esp_brookesia::apps::video {

namespace {

const char *TAG = "VideoSource";
constexpr size_t READ_CHUNK = 8 * 1024;
constexpr size_t AVI_HDRL_MAX = 16 * 1024;

uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

bool ends_with_avi(const char *path)
{
    size_t n = strlen(path);
    return (n > 4) && (strcasecmp(path + n - 4, ".avi") == 0);
}

} // namespace

FrameSource::~FrameSource()
{
    close();
}

bool FrameSource::openFile(const char *path)
{
    close();
    _rbuf = (uint8_t *)heap_caps_malloc(READ_CHUNK, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (_rbuf == nullptr) {
        _rbuf = (uint8_t *)heap_caps_malloc(READ_CHUNK, MALLOC_CAP_8BIT);
    }
    if (_rbuf == nullptr) {
        ESP_LOGE(TAG, "Alloc read buffer failed");
        return false;
    }
    _fd = ::open(path, O_RDONLY);
    if (_fd < 0) {
        ESP_LOGE(TAG, "Open %s failed", path);
        close();
        return false;
    }
    _avi = ends_with_avi(path);
    return begin();
}

bool FrameSource::openMemory(const uint8_t *data, size_t len)
{
    close();
    _mem = data;
    _mem_len = len;
    _avi = (len >= 12) && (memcmp(data, "RIFF", 4) == 0) && (memcmp(data + 8, "AVI ", 4) == 0);
    return begin();
}

bool FrameSource::begin()
{
    _frame_us = DEFAULT_FRAME_US;
    seek(0);
    if (_avi && !parseAviHeader()) {
        ESP_LOGE(TAG, "Not a playable MJPEG AVI (no movi list found)");
        close();
        return false;
    }
    return true;
}

void FrameSource::close()
{
    if (_fd >= 0) {
        ::close(_fd);
        _fd = -1;
    }
    if (_rbuf != nullptr) {
        heap_caps_free(_rbuf);
        _rbuf = nullptr;
    }
    _mem = nullptr;
    _mem_len = 0;
    _view = nullptr;
    _rlen = 0;
    _rpos = 0;
    _base = 0;
    _carry = 0;
    _avi = false;
    _played_frame = false;
}

bool FrameSource::refill()
{
    _base += _rlen;
    _rpos = 0;
    _rlen = 0;
    if (_mem != nullptr) {
        if (_base >= _mem_len) {
            return false;
        }
        _view = _mem + _base;
        _rlen = std::min(READ_CHUNK, (size_t)(_mem_len - _base));
        return true;
    }
    if (_fd < 0) {
        return false;
    }
    ssize_t n = ::read(_fd, _rbuf, READ_CHUNK);
    if (n <= 0) {
        return false;
    }
    _view = _rbuf;
    _rlen = (size_t)n;
    return true;
}

void FrameSource::seek(uint64_t pos)
{
    if (_fd >= 0) {
        ::lseek(_fd, (off_t)pos, SEEK_SET);
    }
    _base = pos;
    _rlen = 0;
    _rpos = 0;
    _carry = 0;
}

void FrameSource::skip(uint64_t n)
{
    if (_rpos + n <= _rlen) {
        _rpos += n;
        return;
    }
    seek(tell() + n);
}

bool FrameSource::readExact(uint8_t *dst, size_t n)
{
    while (n > 0) {
        if (_rpos >= _rlen && !refill()) {
            return false;
        }
        size_t k = std::min(n, _rlen - _rpos);
        memcpy(dst, _view + _rpos, k);
        _rpos += k;
        dst += k;
        n -= k;
    }
    return true;
}

bool FrameSource::parseAviHeader()
{
    uint8_t hdr[12];
    if (!readExact(hdr, 12) || memcmp(hdr, "RIFF", 4) != 0 || memcmp(hdr + 8, "AVI ", 4) != 0) {
        return false;
    }
    while (true) {
        uint8_t chunk[8];
        if (!readExact(chunk, 8)) {
            return false;
        }
        uint32_t size = le32(chunk + 4);
        if (memcmp(chunk, "LIST", 4) != 0) {
            skip((uint64_t)size + (size & 1));
            continue;
        }
        uint8_t type[4];
        if ((size < 4) || !readExact(type, 4)) {
            return false;
        }
        uint32_t body = size - 4;
        if (memcmp(type, "movi", 4) == 0) {
            _movi_start = tell();
            _movi_end = _movi_start + body;
            return true;
        }
        if ((memcmp(type, "hdrl", 4) == 0) && (body <= AVI_HDRL_MAX)) {
            uint8_t *hdrl = (uint8_t *)heap_caps_malloc(body, MALLOC_CAP_8BIT);
            if (hdrl == nullptr) {
                return false;
            }
            bool ok = readExact(hdrl, body);
            for (uint32_t i = 0; ok && (i + 12 <= body); i++) {
                if (memcmp(hdrl + i, "avih", 4) == 0) {
                    uint32_t us = le32(hdrl + i + 8);
                    if ((us >= 10000) && (us <= 1000000)) {
                        _frame_us = us;
                    }
                    break;
                }
            }
            heap_caps_free(hdrl);
            if (!ok) {
                return false;
            }
            skip(body & 1);
            continue;
        }
        skip((uint64_t)body + (size & 1));
    }
}

int FrameSource::next(uint8_t *dst, size_t cap)
{
    if ((_fd < 0) && (_mem == nullptr)) {
        return -1;
    }
    return _avi ? nextAvi(dst, cap) : nextMjpeg(dst, cap);
}

int FrameSource::nextMjpeg(uint8_t *dst, size_t cap)
{
    bool in_frame = false;
    bool overflow = false;
    bool wrapped = false;
    size_t len = 0;
    while (true) {
        if (_rpos >= _rlen) {
            if (!refill()) {
                if (wrapped) {
                    return -1;
                }
                if (!_loop && _played_frame) {
                    return END;
                }
                wrapped = true;
                in_frame = false;
                overflow = false;
                len = 0;
                seek(0);
                continue;
            }
        }
        const uint8_t *b = _view;
        size_t i = _rpos;
        size_t n = _rlen;
        if (!in_frame) {
            while (i < n) {
                const uint8_t *q = (const uint8_t *)memchr(b + i, 0xD8, n - i);
                if (q == nullptr) {
                    i = n;
                    break;
                }
                size_t k = q - b;
                uint8_t prev = (k > _rpos) ? b[k - 1] : _carry;
                i = k + 1;
                if (prev == 0xFF) {
                    in_frame = true;
                    dst[0] = 0xFF;
                    dst[1] = 0xD8;
                    len = 2;
                    break;
                }
            }
            if (i > _rpos) {
                _carry = b[i - 1];
                _rpos = i;
            }
            continue;
        }
        size_t end = SIZE_MAX;
        size_t j = i;
        while (j < n) {
            const uint8_t *q = (const uint8_t *)memchr(b + j, 0xD9, n - j);
            if (q == nullptr) {
                break;
            }
            size_t k = q - b;
            uint8_t prev = (k > _rpos) ? b[k - 1] : _carry;
            if (prev == 0xFF) {
                end = k + 1;
                break;
            }
            j = k + 1;
        }
        size_t stop = (end != SIZE_MAX) ? end : n;
        size_t chunk = stop - i;
        if (!overflow) {
            if (len + chunk <= cap) {
                memcpy(dst + len, b + i, chunk);
                len += chunk;
            } else {
                overflow = true;
            }
        }
        if (stop > _rpos) {
            _carry = b[stop - 1];
            _rpos = stop;
        }
        if (end != SIZE_MAX) {
            if (overflow) {
                ESP_LOGW(TAG, "Frame larger than %u bytes skipped", (unsigned)cap);
                return 0;
            }
            _played_frame = true;
            return (int)len;
        }
    }
}

int FrameSource::nextAvi(uint8_t *dst, size_t cap)
{
    bool wrapped = false;
    while (true) {
        uint8_t chunk[8];
        if ((tell() + 8 > _movi_end) || !readExact(chunk, 8)) {
            if (wrapped) {
                return -1;
            }
            if (!_loop && _played_frame) {
                return END;
            }
            wrapped = true;
            seek(_movi_start);
            continue;
        }
        uint32_t size = le32(chunk + 4);
        if (memcmp(chunk, "LIST", 4) == 0) {
            skip(4);
            continue;
        }
        bool video = (chunk[2] == 'd') && ((chunk[3] == 'c') || (chunk[3] == 'b'));
        if (video && (size > 0)) {
            if (size > cap) {
                ESP_LOGW(TAG, "Frame larger than %u bytes skipped", (unsigned)cap);
                skip((uint64_t)size + (size & 1));
                return 0;
            }
            if (!readExact(dst, size)) {
                continue;
            }
            skip(size & 1);
            _played_frame = true;
            return (int)size;
        }
        skip((uint64_t)size + (size & 1));
    }
}

} // namespace esp_brookesia::apps::video
