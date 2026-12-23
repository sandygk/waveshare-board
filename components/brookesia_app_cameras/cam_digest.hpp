#pragma once

#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>
#include "cam_md5.hpp"

// HTTP Digest auth (RFC 2617, MD5) as the Lorex (Dahua) NVR asks for it, for HTTP and RTSP. The same
// rules as the TV app's DigestAuth.kt. Nothing here logs: the username and password never leave the
// header that is built.
namespace cameras {

struct Challenge {
    bool digest = false;  // false: no usable Digest challenge (Basic is never answered here)
    std::string realm;
    std::string nonce;
    std::string opaque;
    std::string algorithm;
    bool qop_auth = false;  // the server offered qop "auth"
    bool stale = false;
};

inline std::string lower(std::string s)
{
    for (char &c : s) {
        c = (char)tolower((unsigned char)c);
    }
    return s;
}

// The value of key in a `a="x, y", b=z` list ("" when missing). Keys compare without case.
inline bool auth_param(const std::string &text, const char *key, std::string *out)
{
    size_t i = 0;
    const size_t n = text.size();
    std::string want = lower(key);
    while (i < n) {
        while ((i < n) && ((text[i] == ',') || isspace((unsigned char)text[i]))) {
            i++;
        }
        size_t k0 = i;
        while ((i < n) && (text[i] != '=') && (text[i] != ',')) {
            i++;
        }
        std::string name = text.substr(k0, i - k0);
        while (!name.empty() && isspace((unsigned char)name.back())) {
            name.pop_back();
        }
        if ((i >= n) || (text[i] != '=')) {
            continue;
        }
        i++;
        while ((i < n) && isspace((unsigned char)text[i])) {
            i++;
        }
        std::string value;
        if ((i < n) && (text[i] == '"')) {
            i++;
            while ((i < n) && (text[i] != '"')) {
                if ((text[i] == '\\') && (i + 1 < n)) {
                    i++;
                }
                value += text[i++];
            }
            i++;
        } else {
            while ((i < n) && (text[i] != ',')) {
                value += text[i++];
            }
            while (!value.empty() && isspace((unsigned char)value.back())) {
                value.pop_back();
            }
        }
        if (lower(name) == want) {
            *out = value;
            return true;
        }
    }
    return false;
}

// Parses one WWW-Authenticate value. Only Digest counts.
inline Challenge parse_challenge(const std::string &header)
{
    Challenge c;
    size_t sp = header.find_first_of(" \t");
    std::string scheme = lower(header.substr(0, sp));
    if ((scheme != "digest") || (sp == std::string::npos)) {
        return c;
    }
    std::string params = header.substr(sp + 1);
    if (!auth_param(params, "realm", &c.realm) || !auth_param(params, "nonce", &c.nonce)) {
        return c;
    }
    auth_param(params, "opaque", &c.opaque);
    auth_param(params, "algorithm", &c.algorithm);
    std::string qop;
    if (auth_param(params, "qop", &qop)) {
        size_t start = 0;
        while (start <= qop.size()) {
            size_t comma = qop.find(',', start);
            std::string one = qop.substr(start, (comma == std::string::npos) ? std::string::npos : comma - start);
            while (!one.empty() && isspace((unsigned char)one.front())) {
                one.erase(0, 1);
            }
            while (!one.empty() && isspace((unsigned char)one.back())) {
                one.pop_back();
            }
            if (lower(one) == "auth") {
                c.qop_auth = true;
            }
            if (comma == std::string::npos) {
                break;
            }
            start = comma + 1;
        }
    }
    std::string stale;
    c.stale = auth_param(params, "stale", &stale) && (lower(stale) == "true");
    c.digest = true;
    return c;
}

inline std::string md5_hex(const std::string &text)
{
    Md5 m;
    m.update(text.data(), text.size());
    char out[33];
    m.finish_hex(out);
    return out;
}

inline std::string quote_value(const std::string &v)
{
    std::string out;
    for (char ch : v) {
        if ((ch == '\\') || (ch == '"')) {
            out += '\\';
        }
        out += ch;
    }
    return out;
}

// The Authorization header value for one request. nc counts the uses of this nonce (from 1).
inline std::string digest_authorization(const Challenge &c, const std::string &user, const std::string &pass,
                                        const char *method, const std::string &uri, unsigned nc,
                                        const std::string &cnonce)
{
    std::string ha1 = md5_hex(user + ":" + c.realm + ":" + pass);
    if (lower(c.algorithm) == "md5-sess") {
        ha1 = md5_hex(ha1 + ":" + c.nonce + ":" + cnonce);
    }
    std::string ha2 = md5_hex(std::string(method) + ":" + uri);
    char ncs[9];
    snprintf(ncs, sizeof(ncs), "%08x", nc);
    std::string response = c.qop_auth ? md5_hex(ha1 + ":" + c.nonce + ":" + ncs + ":" + cnonce + ":auth:" + ha2) :
                           md5_hex(ha1 + ":" + c.nonce + ":" + ha2);
    std::string h = "Digest username=\"" + quote_value(user) + "\", realm=\"" + quote_value(c.realm) +
                    "\", nonce=\"" + quote_value(c.nonce) + "\", uri=\"" + quote_value(uri) + "\"";
    if (!c.algorithm.empty()) {
        h += ", algorithm=" + c.algorithm;
    }
    h += ", response=\"" + response + "\"";
    if (c.qop_auth) {
        h += std::string(", qop=auth, nc=") + ncs + ", cnonce=\"" + cnonce + "\"";
    }
    if (!c.opaque.empty()) {
        h += ", opaque=\"" + quote_value(c.opaque) + "\"";
    }
    return h;
}

// The rule that keeps the NVR from locking the account: a request first goes out with no login (or with
// a nonce that worked before), a 401 brings a fresh challenge, the request is sent once more answering it,
// and a 401 to that answer is a refused login. After a refused login nothing is sent again until the app
// is opened anew (AuthGuard::refused stays true).
class AuthGuard {
public:
    // What to do after a 401 that carried challenge c, for a request that was sent with the nonce
    // sent_nonce ("" when it carried no login). True: answer c once (call answering_fresh first). False:
    // stop, the login was refused.
    bool on_401(const Challenge &c, const std::string &sent_nonce)
    {
        if (_refused) {
            return false;
        }
        bool answered_fresh = !sent_nonce.empty() && (sent_nonce == _fresh_nonce);
        bool same_nonce_again = !sent_nonce.empty() && (c.nonce == sent_nonce);
        if (!c.digest || answered_fresh || same_nonce_again) {
            _refused = true;
            return false;
        }
        return true;
    }

    // The request answering the fresh challenge with nonce n is going out.
    void answering_fresh(const std::string &n)
    {
        _fresh_nonce = n;
    }

    // Any answer other than 401: the nonce in use worked.
    void on_success()
    {
        _fresh_nonce.clear();
    }

    bool refused() const
    {
        return _refused;
    }

    void reset()
    {
        *this = AuthGuard();
    }

private:
    std::string _fresh_nonce;
    bool _refused = false;
};

} // namespace cameras
