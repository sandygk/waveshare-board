#pragma once

#include <cctype>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

// Response heads of HTTP/1.x and RTSP/1.0 (the same shape), and the multipart/x-mixed-replace parts an
// MJPEG stream sends. Pure code, host tested.
namespace cameras {

struct Head {
    int status = 0;  // 0: not a status line
    std::vector<std::pair<std::string, std::string>> headers;

    // The first header named name (no case), or nullptr.
    const std::string *get(const char *name) const
    {
        for (const auto &h : headers) {
            if (strcasecmp(h.first.c_str(), name) == 0) {
                return &h.second;
            }
        }
        return nullptr;
    }

    // Every header named name, in order (WWW-Authenticate can come more than once).
    std::vector<std::string> all(const char *name) const
    {
        std::vector<std::string> out;
        for (const auto &h : headers) {
            if (strcasecmp(h.first.c_str(), name) == 0) {
                out.push_back(h.second);
            }
        }
        return out;
    }

    long content_length() const
    {
        const std::string *v = get("Content-Length");
        return (v != nullptr) ? strtol(v->c_str(), nullptr, 10) : -1;
    }
};

// Where the head ends (the index just past the blank line), or 0 while it is not complete.
inline size_t head_end(const char *buf, size_t len)
{
    for (size_t i = 0; i + 1 < len; i++) {
        if ((buf[i] == '\n') && (buf[i + 1] == '\n')) {
            return i + 2;
        }
        if ((i + 3 < len) && (buf[i] == '\r') && (buf[i + 1] == '\n') && (buf[i + 2] == '\r') &&
                (buf[i + 3] == '\n')) {
            return i + 4;
        }
    }
    return 0;
}

inline std::string trim(const std::string &s)
{
    size_t a = 0;
    size_t b = s.size();
    while ((a < b) && isspace((unsigned char)s[a])) {
        a++;
    }
    while ((b > a) && isspace((unsigned char)s[b - 1])) {
        b--;
    }
    return s.substr(a, b - a);
}

// Parses a head (status line and headers). want_status false: a part head with headers only.
inline Head parse_head(const char *buf, size_t len, bool want_status = true)
{
    Head h;
    size_t i = 0;
    bool first = want_status;
    while (i < len) {
        size_t e = i;
        while ((e < len) && (buf[e] != '\n')) {
            e++;
        }
        std::string line(buf + i, e - i);
        if (!line.empty() && (line.back() == '\r')) {
            line.pop_back();
        }
        i = e + 1;
        if (first) {
            first = false;
            // "HTTP/1.1 401 Unauthorized" or "RTSP/1.0 200 OK"
            size_t sp = line.find(' ');
            if ((sp != std::string::npos) && ((line.rfind("HTTP/", 0) == 0) || (line.rfind("RTSP/", 0) == 0))) {
                h.status = atoi(line.c_str() + sp + 1);
            }
            continue;
        }
        if (line.empty()) {
            break;
        }
        size_t colon = line.find(':');
        if (colon == std::string::npos) {
            continue;
        }
        h.headers.emplace_back(trim(line.substr(0, colon)), trim(line.substr(colon + 1)));
    }
    return h;
}

// The boundary of a multipart Content-Type ("multipart/x-mixed-replace; boundary=myboundary"), "" if none.
inline std::string multipart_boundary(const std::string &content_type)
{
    std::string lower_ct = content_type;
    for (char &c : lower_ct) {
        c = (char)tolower((unsigned char)c);
    }
    size_t at = lower_ct.find("boundary=");
    if (at == std::string::npos) {
        return "";
    }
    std::string b = content_type.substr(at + 9);
    size_t semi = b.find(';');
    if (semi != std::string::npos) {
        b = b.substr(0, semi);
    }
    b = trim(b);
    if ((b.size() >= 2) && (b.front() == '"') && (b.back() == '"')) {
        b = b.substr(1, b.size() - 2);
    }
    if (b.rfind("--", 0) == 0) {
        b = b.substr(2);
    }
    return b;
}

// Splits a stream of multipart/x-mixed-replace parts into JPEG frames. Feed bytes as they arrive; each
// complete part body comes out through on_part(data, len). A part is framed by its Content-Length when it
// has one, else it runs to the next boundary line. Bodies larger than max_body are skipped (counted).
class MultipartReader {
public:
    MultipartReader(std::string boundary, size_t max_body) : _boundary("--" + boundary), _max(max_body) {}

    template <typename OnPart>
    void feed(const uint8_t *data, size_t len, OnPart on_part)
    {
        _buf.insert(_buf.end(), data, data + len);
        for (;;) {
            if (_state == State::HEAD) {
                size_t start = find(_boundary, 0);
                if (start == npos) {
                    keep_tail(_boundary.size() + 4);
                    return;
                }
                size_t end = head_end((const char *)_buf.data() + start, _buf.size() - start);
                if (end == 0) {
                    if (start > 0) {
                        _buf.erase(_buf.begin(), _buf.begin() + start);
                    }
                    if (_buf.size() > 4096) {
                        _buf.clear();  // a part head this long is not one
                    }
                    return;
                }
                // The boundary line is the head's first line; the headers follow it.
                Head h = parse_head((const char *)_buf.data() + start, end, true);
                _want = h.content_length();
                _buf.erase(_buf.begin(), _buf.begin() + start + end);
                _state = State::BODY;
            }
            if (_state == State::BODY) {
                size_t body_len;
                size_t skip;
                if (_want >= 0) {
                    if (_buf.size() < (size_t)_want) {
                        if ((size_t)_want > _max) {
                            // too large: drop what came and count it once it is all through
                            _dropping += _buf.size();
                            _buf.clear();
                            if (_dropping >= (size_t)_want) {
                                skipped++;
                                _dropping = 0;
                                _state = State::HEAD;
                            }
                        }
                        return;
                    }
                    body_len = (size_t)_want;
                    skip = body_len;
                } else {
                    size_t next = find(_boundary, 0);
                    if (next == npos) {
                        if (_buf.size() > _max + _boundary.size()) {
                            skipped++;
                            _buf.clear();
                            _state = State::HEAD;
                        }
                        return;
                    }
                    body_len = next;
                    while ((body_len > 0) && ((_buf[body_len - 1] == '\n') || (_buf[body_len - 1] == '\r'))) {
                        body_len--;
                    }
                    skip = next;
                }
                if (body_len <= _max) {
                    on_part(_buf.data(), body_len);
                    parts++;
                } else {
                    skipped++;
                }
                _buf.erase(_buf.begin(), _buf.begin() + skip);
                _state = State::HEAD;
            }
        }
    }

    unsigned parts = 0;
    unsigned skipped = 0;

private:
    enum class State { HEAD, BODY };
    static constexpr size_t npos = (size_t) -1;

    size_t find(const std::string &needle, size_t from) const
    {
        if (_buf.size() < needle.size()) {
            return npos;
        }
        for (size_t i = from; i + needle.size() <= _buf.size(); i++) {
            if (memcmp(_buf.data() + i, needle.data(), needle.size()) == 0) {
                return i;
            }
        }
        return npos;
    }

    void keep_tail(size_t n)
    {
        if (_buf.size() > n) {
            _buf.erase(_buf.begin(), _buf.end() - n);
        }
    }

    std::string _boundary;
    size_t _max;
    std::vector<uint8_t> _buf;
    State _state = State::HEAD;
    long _want = -1;
    size_t _dropping = 0;
};

} // namespace cameras
