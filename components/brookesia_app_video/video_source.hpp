#pragma once

#include <cstddef>
#include <cstdint>

namespace esp_brookesia::apps::video {

class FrameSource {
public:
    static constexpr uint32_t DEFAULT_FRAME_US = 50000;
    // next() result at the end of a file opened with setLoop(false).
    static constexpr int END = -2;

    FrameSource() = default;
    ~FrameSource();

    FrameSource(const FrameSource &) = delete;
    FrameSource &operator=(const FrameSource &) = delete;

    bool openFile(const char *path);
    bool openMemory(const uint8_t *data, size_t len);
    void close();
    bool rewind()
    {
        return begin();
    }

    // Returns the frame length, 0 for a skipped frame, END at the end when not looping, or -1 when the
    // source has no frames at all.
    int next(uint8_t *dst, size_t cap);

    // Looping is on by default: at the end the source starts over.
    void setLoop(bool loop)
    {
        _loop = loop;
    }

    uint32_t frameUs() const
    {
        return _frame_us;
    }

    bool isAvi() const
    {
        return _avi;
    }

private:
    bool begin();
    bool refill();
    void seek(uint64_t pos);
    void skip(uint64_t n);
    bool readExact(uint8_t *dst, size_t n);
    uint64_t tell() const
    {
        return _base + _rpos;
    }
    bool parseAviHeader();
    int nextMjpeg(uint8_t *dst, size_t cap);
    int nextAvi(uint8_t *dst, size_t cap);

    int _fd = -1;
    const uint8_t *_mem = nullptr;
    size_t _mem_len = 0;
    uint8_t *_rbuf = nullptr;
    const uint8_t *_view = nullptr;
    size_t _rlen = 0;
    size_t _rpos = 0;
    uint64_t _base = 0;
    uint8_t _carry = 0;
    bool _avi = false;
    uint64_t _movi_start = 0;
    uint64_t _movi_end = 0;
    uint32_t _frame_us = DEFAULT_FRAME_US;
    bool _loop = true;
    bool _played_frame = false;
};

} // namespace esp_brookesia::apps::video
