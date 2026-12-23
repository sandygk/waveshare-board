#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

// MD5 (RFC 1321) for HTTP Digest auth with the NVR. Plain C++ so the host tests run the same code.
namespace cameras {

class Md5 {
public:
    Md5()
    {
        reset();
    }

    void reset()
    {
        _h[0] = 0x67452301u;
        _h[1] = 0xefcdab89u;
        _h[2] = 0x98badcfeu;
        _h[3] = 0x10325476u;
        _len = 0;
        _fill = 0;
    }

    void update(const void *data, size_t len)
    {
        const uint8_t *p = (const uint8_t *)data;
        _len += len;
        while (len > 0) {
            size_t n = 64 - _fill;
            if (n > len) {
                n = len;
            }
            memcpy(_buf + _fill, p, n);
            _fill += n;
            p += n;
            len -= n;
            if (_fill == 64) {
                block(_buf);
                _fill = 0;
            }
        }
    }

    void update(const char *text)
    {
        update(text, strlen(text));
    }

    void finish(uint8_t out[16])
    {
        uint64_t bits = _len * 8;
        uint8_t pad = 0x80;
        update(&pad, 1);
        uint8_t zero = 0;
        while (_fill != 56) {
            update(&zero, 1);
        }
        uint8_t len_le[8];
        for (int i = 0; i < 8; i++) {
            len_le[i] = (uint8_t)(bits >> (8 * i));
        }
        update(len_le, 8);
        for (int i = 0; i < 4; i++) {
            for (int j = 0; j < 4; j++) {
                out[i * 4 + j] = (uint8_t)(_h[i] >> (8 * j));
            }
        }
    }

    // 32 lower case hex digits and a terminating zero.
    void finish_hex(char out[33])
    {
        uint8_t d[16];
        finish(d);
        static const char *HEX = "0123456789abcdef";
        for (int i = 0; i < 16; i++) {
            out[2 * i] = HEX[d[i] >> 4];
            out[2 * i + 1] = HEX[d[i] & 15];
        }
        out[32] = 0;
    }

private:
    static uint32_t rol(uint32_t x, int c)
    {
        return (x << c) | (x >> (32 - c));
    }

    void block(const uint8_t *p)
    {
        static const uint32_t K[64] = {
            0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
            0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
            0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
            0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
            0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
            0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
            0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
            0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391,
        };
        static const int R[64] = {
            7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
            5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
            4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
            6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21,
        };
        uint32_t m[16];
        for (int i = 0; i < 16; i++) {
            m[i] = (uint32_t)p[4 * i] | ((uint32_t)p[4 * i + 1] << 8) | ((uint32_t)p[4 * i + 2] << 16) |
                   ((uint32_t)p[4 * i + 3] << 24);
        }
        uint32_t a = _h[0], b = _h[1], c = _h[2], d = _h[3];
        for (int i = 0; i < 64; i++) {
            uint32_t f;
            int g;
            if (i < 16) {
                f = (b & c) | (~b & d);
                g = i;
            } else if (i < 32) {
                f = (d & b) | (~d & c);
                g = (5 * i + 1) & 15;
            } else if (i < 48) {
                f = b ^ c ^ d;
                g = (3 * i + 5) & 15;
            } else {
                f = c ^ (b | ~d);
                g = (7 * i) & 15;
            }
            uint32_t t = d;
            d = c;
            c = b;
            b = b + rol(a + f + K[i] + m[g], R[i]);
            a = t;
        }
        _h[0] += a;
        _h[1] += b;
        _h[2] += c;
        _h[3] += d;
    }

    uint32_t _h[4];
    uint64_t _len;
    size_t _fill;
    uint8_t _buf[64];
};

} // namespace cameras
