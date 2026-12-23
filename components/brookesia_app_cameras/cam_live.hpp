#pragma once

#include <cstdint>

// Which live stream the Cameras app plays (Sandy, 2026-12-03: live MJPEG video only). The NVR is asked for
// MJPEG on the substream, then on the second substream. A stream that answers but cannot be played is not
// asked again until the board restarts; the one that played is asked first from then on, for every camera,
// so a switch or a new open goes straight to it. (H.264 was dropped: every camera on Sandy's NVR sends Main
// profile with CABAC, which the S3's software decoder cannot read.) Pure code, host tested.
namespace cameras {

enum class Source { MJPEG_1, MJPEG_2 };
constexpr int SOURCE_COUNT = 2;

inline const char *source_name(Source s)
{
    switch (s) {
    case Source::MJPEG_1: return "MJPEG";
    case Source::MJPEG_2: return "MJPEG stream 2";
    }
    return "?";
}

inline int subtype_of(Source s)
{
    return (s == Source::MJPEG_1) ? 1 : 2;
}

// How one try of a stream ended.
enum class Outcome {
    PLAYED,        // pictures were shown, then the stream ended (or stalled)
    UNPLAYABLE,    // it answered, but not with anything the board can show
    NO_ANSWER,     // no connection or no answer: the network, not the stream
    LOGIN_REFUSED,
    CHANNEL_OFFLINE,  // this camera is not connected to the NVR: says nothing about the stream
    STOPPED,       // the app closed or the camera changed
};

class LivePlan {
public:
    // The stream to try next, or -1 when none is left (every one answered and could not be played).
    int next() const
    {
        if ((_played >= 0) && !_bad[_played]) {
            return _played;
        }
        for (int i = 0; i < SOURCE_COUNT; i++) {
            if (!_bad[i]) {
                return i;
            }
        }
        return -1;
    }

    void result(int source, Outcome o)
    {
        if ((source < 0) || (source >= SOURCE_COUNT)) {
            return;
        }
        if (o == Outcome::PLAYED) {
            _played = source;
        } else if (o == Outcome::UNPLAYABLE) {
            _bad[source] = true;
            if (_played == source) {
                _played = -1;
            }
        }
    }

    bool bad(int source) const
    {
        return (source >= 0) && (source < SOURCE_COUNT) && _bad[source];
    }

    int played() const
    {
        return _played;
    }

private:
    bool _bad[SOURCE_COUNT] = {};
    int _played = -1;
};

// The time to the first picture of a camera, from the press (or the app opening) to the picture on the panel,
// split where it goes: waiting for Wi-Fi, connecting and the login (to the stream's answer), the stream's
// first frame after its answer, the decode and the panel.
struct FirstFrame {
    int64_t start_us = 0;
    int64_t network_up_us = 0;  // 0: Wi-Fi was already up
    int64_t answer_us = 0;      // the stream answered (HTTP 200)
    int64_t data_us = 0;        // its first frame arrived
    int64_t shown_us = 0;

    // ms from start to each step; -1 for a step that did not happen.
    static int ms(int64_t from, int64_t to)
    {
        return ((from > 0) && (to >= from)) ? (int)((to - from) / 1000) : -1;
    }
};

} // namespace cameras
