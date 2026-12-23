#include "cam_net.hpp"
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"

namespace cameras {

namespace {

const char *TAG = "CamNet";

std::string new_cnonce()
{
    char buf[17];
    snprintf(buf, sizeof(buf), "%08lx%08lx", (unsigned long)esp_random(), (unsigned long)esp_random());
    return buf;
}

int64_t now_us()
{
    return esp_timer_get_time();
}

} // namespace

const char *net_result_name(NetResult r)
{
    switch (r) {
    case NetResult::OK: return "ok";
    case NetResult::AUTH_REFUSED: return "login refused";
    case NetResult::NET_ERROR: return "network error";
    case NetResult::HTTP_ERROR: return "bad answer";
    case NetResult::STOPPED: return "stopped";
    }
    return "?";
}

Conn::~Conn()
{
    disconnect();
}

bool Conn::connect_to(const std::string &host, int port, int timeout_ms)
{
    disconnect();
    struct sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1) {
        ESP_LOGE(TAG, "Not an IPv4 address: %s", host.c_str());
        return false;
    }
    _fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (_fd < 0) {
        ESP_LOGE(TAG, "socket() failed: errno %d", errno);
        return false;
    }
    struct timeval tv = {timeout_ms / 1000, (timeout_ms % 1000) * 1000};
    setsockopt(_fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    int one = 1;
    setsockopt(_fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    // A bigger receive window lets the NVR send a whole snapshot or I frame without waiting on us.
    int rcvbuf = 32 * 1024;
    setsockopt(_fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
    // Non blocking connect, so an NVR that does not answer costs timeout_ms and not the TCP retry time.
    int flags = fcntl(_fd, F_GETFL, 0);
    fcntl(_fd, F_SETFL, flags | O_NONBLOCK);
    int rc = connect(_fd, (struct sockaddr *)&addr, sizeof(addr));
    if ((rc != 0) && (errno != EINPROGRESS)) {
        ESP_LOGW(TAG, "connect to %s:%d failed: errno %d", host.c_str(), port, errno);
        disconnect();
        return false;
    }
    if (rc != 0) {
        fd_set wr;
        FD_ZERO(&wr);
        FD_SET(_fd, &wr);
        struct timeval ctv = {timeout_ms / 1000, (timeout_ms % 1000) * 1000};
        int sel = select(_fd + 1, nullptr, &wr, nullptr, &ctv);
        int soerr = 0;
        socklen_t len = sizeof(soerr);
        if ((sel <= 0) || (getsockopt(_fd, SOL_SOCKET, SO_ERROR, &soerr, &len) != 0) || (soerr != 0)) {
            ESP_LOGW(TAG, "connect to %s:%d failed: %s", host.c_str(), port, (sel == 0) ? "timeout" : "refused or error");
            disconnect();
            return false;
        }
    }
    fcntl(_fd, F_SETFL, flags & ~O_NONBLOCK);
    return true;
}

bool Conn::send_all(const std::string &data)
{
    size_t off = 0;
    while (off < data.size()) {
        int n = send(_fd, data.data() + off, data.size() - off, 0);
        if (n <= 0) {
            ESP_LOGW(TAG, "send failed: errno %d", errno);
            return false;
        }
        off += (size_t)n;
    }
    return true;
}

int Conn::recv_some(uint8_t *buf, size_t cap, int timeout_ms)
{
    if (_fd < 0) {
        return -1;
    }
    fd_set rd;
    FD_ZERO(&rd);
    FD_SET(_fd, &rd);
    struct timeval tv = {timeout_ms / 1000, (timeout_ms % 1000) * 1000};
    int s = select(_fd + 1, &rd, nullptr, nullptr, &tv);
    if (s == 0) {
        return -2;
    }
    if (s < 0) {
        return -1;
    }
    int n = recv(_fd, buf, cap, 0);
    return (n < 0) ? -1 : n;
}

bool Conn::read_head(std::string *head, std::vector<uint8_t> *extra, int timeout_ms, const std::atomic<bool> &stop)
{
    head->clear();
    extra->clear();
    uint8_t buf[1024];
    int64_t deadline = now_us() + (int64_t)timeout_ms * 1000;
    while (now_us() < deadline) {
        if (stop.load()) {
            return false;
        }
        int n = recv_some(buf, sizeof(buf), 200);
        if (n == -2) {
            continue;
        }
        if (n <= 0) {
            return false;
        }
        head->append((const char *)buf, (size_t)n);
        size_t end = head_end(head->data(), head->size());
        if (end > 0) {
            extra->assign((const uint8_t *)head->data() + end, (const uint8_t *)head->data() + head->size());
            head->resize(end);
            return true;
        }
        if (head->size() > 16384) {
            return false;
        }
    }
    return false;
}

void Conn::disconnect()
{
    if (_fd >= 0) {
        ::shutdown(_fd, SHUT_RDWR);
        ::close(_fd);
        _fd = -1;
    }
}

// ---------- HTTP ----------

static std::string get_request(const Login &login, const std::string &path, const std::string &auth)
{
    std::string r = "GET " + path + " HTTP/1.1\r\nHost: " + login.host + "\r\nUser-Agent: waveshare-cameras\r\n"
                    "Connection: close\r\n";
    if (!auth.empty()) {
        r += "Authorization: " + auth + "\r\n";
    }
    r += "\r\n";
    return r;
}

NetResult http_get(const Login &login, AuthGuard &guard, const std::string &path, HttpReply *reply,
                   const std::function<bool(const uint8_t *, size_t)> &body, const std::atomic<bool> &stop,
                   int timeout_ms)
{
    if (guard.refused()) {
        return NetResult::AUTH_REFUSED;
    }
    int64_t t0 = now_us();
    Conn conn;
    std::string head;
    std::vector<uint8_t> extra;
    if (!conn.connect_to(login.host, login.http_port, timeout_ms) || !conn.send_all(get_request(login, path, ""))) {
        return NetResult::NET_ERROR;
    }
    int64_t sent = now_us();
    if (!conn.read_head(&head, &extra, timeout_ms, stop)) {
        return stop.load() ? NetResult::STOPPED : NetResult::NET_ERROR;
    }
    Head h = parse_head(head.data(), head.size());
    if (h.status == 401) {
        Challenge c;
        for (const std::string &v : h.all("WWW-Authenticate")) {
            c = parse_challenge(v);
            if (c.digest) {
                break;
            }
        }
        if (!guard.on_401(c, "")) {
            ESP_LOGE(TAG, "No Digest challenge from the NVR (status 401: unauthorized); nothing more is sent");
            return NetResult::AUTH_REFUSED;
        }
        conn.disconnect();
        std::string auth = digest_authorization(c, login.user, login.pass, "GET", path, 1, new_cnonce());
        guard.answering_fresh(c.nonce);
        if (!conn.connect_to(login.host, login.http_port, timeout_ms) || !conn.send_all(get_request(login, path, auth))) {
            return NetResult::NET_ERROR;
        }
        sent = now_us();
        if (!conn.read_head(&head, &extra, timeout_ms, stop)) {
            return stop.load() ? NetResult::STOPPED : NetResult::NET_ERROR;
        }
        h = parse_head(head.data(), head.size());
        if (h.status == 401) {
            Challenge again;
            for (const std::string &v : h.all("WWW-Authenticate")) {
                again = parse_challenge(v);
                if (again.digest) {
                    break;
                }
            }
            guard.on_401(again, c.nonce);
            ESP_LOGE(TAG, "The NVR refused the login (401: unauthorized, after a fresh challenge); the Cameras "
                     "app sends nothing more until it is opened again");
            return NetResult::AUTH_REFUSED;
        }
    }
    guard.on_success();
    reply->status = h.status;
    reply->head = h;
    reply->first_byte_us = now_us() - sent;
    if (h.status == 0) {
        return NetResult::HTTP_ERROR;
    }
    long want = h.content_length();
    size_t got = 0;
    bool more = true;
    if (!extra.empty()) {
        size_t n = extra.size();
        if ((want >= 0) && (n > (size_t)want)) {
            n = (size_t)want;
        }
        got += n;
        more = body(extra.data(), n);
    }
    static constexpr size_t CHUNK = 4096;
    uint8_t *buf = (uint8_t *)malloc(CHUNK);
    if (buf == nullptr) {
        return NetResult::NET_ERROR;
    }
    NetResult result = NetResult::OK;
    int64_t deadline = now_us() + (int64_t)timeout_ms * 1000;
    while (more && ((want < 0) || (got < (size_t)want))) {
        if (stop.load()) {
            result = NetResult::STOPPED;
            break;
        }
        int n = conn.recv_some(buf, CHUNK, 200);
        if (n == -2) {
            if (now_us() > deadline) {
                result = NetResult::NET_ERROR;
                break;
            }
            continue;
        }
        if (n <= 0) {
            if ((want >= 0) && (got < (size_t)want)) {
                result = NetResult::NET_ERROR;
            }
            break;
        }
        deadline = now_us() + (int64_t)timeout_ms * 1000;
        size_t take = (size_t)n;
        if ((want >= 0) && (got + take > (size_t)want)) {
            take = (size_t)want - got;
        }
        got += take;
        more = body(buf, take);
    }
    free(buf);
    reply->body_bytes = got;
    reply->total_us = now_us() - t0;
    return result;
}

bool http_ping(const Login &login, int timeout_ms, int *status)
{
    Conn conn;
    std::atomic<bool> never{false};
    std::string head;
    std::vector<uint8_t> extra;
    if (!conn.connect_to(login.host, login.http_port, timeout_ms) || !conn.send_all(get_request(login, "/", "")) ||
            !conn.read_head(&head, &extra, timeout_ms, never)) {
        return false;
    }
    *status = parse_head(head.data(), head.size()).status;
    return *status > 0;
}

} // namespace cameras
