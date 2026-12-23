#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include "cam_digest.hpp"
#include "cam_http.hpp"

// The NVR's HTTP over lwIP sockets, with Digest auth under AuthGuard's rule (one fresh challenge
// answered per request, a 401 to that answer stops everything). Nothing here logs the login or the
// Authorization header.
namespace cameras {

struct Login {
    std::string host;
    std::string user;
    std::string pass;
    int http_port = 80;
};

enum class NetResult { OK, AUTH_REFUSED, NET_ERROR, HTTP_ERROR, STOPPED };

const char *net_result_name(NetResult r);

class Conn {
public:
    ~Conn();
    bool connect_to(const std::string &host, int port, int timeout_ms);
    bool send_all(const std::string &data);
    // > 0 bytes read, 0 closed, -1 error, -2 timeout.
    int recv_some(uint8_t *buf, size_t cap, int timeout_ms);
    // Reads up to the end of a response head. Bytes after it stay in *extra. False on error or timeout.
    bool read_head(std::string *head, std::vector<uint8_t> *extra, int timeout_ms, const std::atomic<bool> &stop);
    void disconnect();
    bool is_open() const
    {
        return _fd >= 0;
    }

private:
    int _fd = -1;
};

struct HttpReply {
    int status = 0;
    Head head;
    int64_t first_byte_us = 0;  // authorized request sent to its first answer byte
    int64_t total_us = 0;       // first connect to the end of the body
    size_t body_bytes = 0;
};

// GET path with the Digest rule. body(data, len) gets the body as it arrives and returns false to stop
// reading (a stream). Answers other than 401 come back as OK with their status in reply->status.
NetResult http_get(const Login &login, AuthGuard &guard, const std::string &path, HttpReply *reply,
                   const std::function<bool(const uint8_t *, size_t)> &body, const std::atomic<bool> &stop,
                   int timeout_ms);

// One GET / with no login, to see that the NVR answers at all. *status gets the HTTP status.
bool http_ping(const Login &login, int timeout_ms, int *status);

} // namespace cameras
