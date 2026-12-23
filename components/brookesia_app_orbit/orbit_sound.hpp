#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

// Orbit Duet's sound, the part the host tests check (test/host/test_orbit.cpp): the clip format, its IMA ADPCM
// decoder (and the encoder tools/make_orbit_assets.py mirrors), a voice that plays a clip at a pitch, and the mix.
//
// The original plays song.mp3 on a loop from the start (menu and game), jump.wav whenever a ball starts a flip and
// death.wav whenever a ball bursts, each through its own mixer group: a new jump or death restarts that sound
// rather than adding another. Its mixer (Master Mixer.mixer) sets the music at -11.4 dB, the sound effects at
// -1.29 dB with jump at -6.99 dB and death at -14.22 dB under it, and each play picks a random pitch (jump 0.7 to
// 1.13, death 0.89 to 1.06). The board plays them the same way at 22050 Hz mono. The mute switch silences all of
// it, as the original's master volume at -80 dB did.
//
// The levels on the board (Sandy, 2026-12-04: louder, without clipping). The mix adds the music, one jump and one
// death at their gains and clamps to 16 bits. The decoded peaks (tools/make_orbit_assets.py's clips): the song
// 30967 (-30967 down, 30904 up), jump and death full scale (-32768). With all three at their peaks together the
// sum must stay 1 dB under full scale (29204), so the gains are the original's balance (the music 6 dB up, Sandy,
// 2026-12-04 morning) times 0.84: music -6.91 dB, jump -9.79 dB, death -17.03 dB (each 1.51 dB under the last
// build's, whose worst case reached 34762 and clipped). The loudness comes from the codec instead: CODEC_VOLUME 90
// (from 70) sets the ES8311's DAC volume to -1.5 dB (from -11.5), still under its 0 dB, so the speaker gets 10 dB
// more and the music and effects end up 8.5 dB louder than before.
//
// A clip file ("ODA1"): 4 bytes of magic, the sample rate and the sample count (32 bit little endian), then IMA
// ADPCM, two samples a byte (low nibble first), starting from a predictor of 0 and a step index of 0.
namespace orbit {

constexpr int AUDIO_RATE = 22050;
constexpr size_t CLIP_HEADER = 12;
constexpr float MUSIC_GAIN = 0.4512f;  // -6.91 dB (the original's -11.40 dB, 6 dB up, times 0.84)
constexpr float JUMP_GAIN = 0.3238f;   // -9.79 dB (-6.99 - 1.29 dB, times 0.84)
constexpr float DEATH_GAIN = 0.1408f;  // -17.03 dB (-14.22 - 1.29 dB, times 0.84)
constexpr int32_t SONG_PEAK = 30967;   // the song's decoded peak, down (its peak up is 30904)
constexpr int32_t CLIP_PEAK = 32768;   // jump's and death's, full scale down
constexpr int32_t MIX_LIMIT = 29204;   // 1 dB under full scale (32767)
constexpr int CODEC_VOLUME = 90;       // esp_codec_dev's 0..100 (-50 to 0 dB), orbit_audio.cpp's codec

// The ES8311 DAC volume register esp_codec_dev writes for a volume (es8311_set_vol): the volume's dB (-50 dB at 0,
// 0 dB at 100), less the board's hardware gain (20 log10(3.3 V / 5.0 V) = -3.61 dB), in 0.5 dB steps from -95.5 dB
// (0x00); 0xBF is 0 dB.
inline int es8311_volume_reg(int volume)
{
    float db = -50.0f + (float)volume * 0.5f;
    db -= 20.0f * std::log10(3.3f / 5.0f);
    if (db >= 32.0f) {
        return 0xFF;
    }
    if (db <= -95.5f) {
        return 0;
    }
    return (int)((db + 95.5f) * 2.0f);
}

inline float es8311_reg_db(int reg)
{
    return (float)reg * 0.5f - 95.5f;
}

// The mix's farthest reach from 0: the song, one jump and one death at their peaks together, through the same
// Q15 gains and shifts as MusicStream and Voice (an effect's resampling stays between two of its samples).
inline int32_t mix_worst_peak(float music_gain, float jump_gain, float death_gain)
{
    auto q15 = [](float g) { return (int32_t)(g * 32768.0f); };
    return -(((-SONG_PEAK) * q15(music_gain)) >> 15) - (((-CLIP_PEAK) * q15(jump_gain)) >> 15) -
           (((-CLIP_PEAK) * q15(death_gain)) >> 15);
}
constexpr float JUMP_PITCH_MIN = 0.7f;
constexpr float JUMP_PITCH_MAX = 1.13f;
constexpr float DEATH_PITCH_MIN = 0.89f;
constexpr float DEATH_PITCH_MAX = 1.06f;

inline uint32_t read_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

// The rate and sample count of a clip, or false when it is not one.
inline bool clip_header(const uint8_t *data, size_t len, uint32_t *rate, uint32_t *samples)
{
    if ((data == nullptr) || (len < CLIP_HEADER) || (memcmp(data, "ODA1", 4) != 0)) {
        return false;
    }
    *rate = read_le32(data + 4);
    *samples = read_le32(data + 8);
    return (*rate > 0) && ((size_t)(*samples + 1) / 2 <= len - CLIP_HEADER);
}

constexpr int16_t IMA_STEPS[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97,
    107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871,
    5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623,
    27086, 29794, 32767,
};
constexpr int8_t IMA_INDEX[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};

struct Adpcm {
    int pred = 0;
    int index = 0;

    int16_t decode(uint8_t nibble)
    {
        int step = IMA_STEPS[index];
        int diff = step >> 3;
        if (nibble & 4) {
            diff += step;
        }
        if (nibble & 2) {
            diff += step >> 1;
        }
        if (nibble & 1) {
            diff += step >> 2;
        }
        pred += (nibble & 8) ? -diff : diff;
        pred = (pred > 32767) ? 32767 : ((pred < -32768) ? -32768 : pred);
        index += IMA_INDEX[nibble & 15];
        index = (index < 0) ? 0 : ((index > 88) ? 88 : index);
        return (int16_t)pred;
    }

    // The encoder (the host tests, and the same steps as tools/make_orbit_assets.py).
    uint8_t encode(int16_t sample)
    {
        int step = IMA_STEPS[index];
        int diff = sample - pred;
        uint8_t nibble = 0;
        if (diff < 0) {
            nibble = 8;
            diff = -diff;
        }
        if (diff >= step) {
            nibble |= 4;
            diff -= step;
        }
        if (diff >= (step >> 1)) {
            nibble |= 2;
            diff -= step >> 1;
        }
        if (diff >= (step >> 2)) {
            nibble |= 1;
        }
        decode(nibble);
        return nibble;
    }
};

// Reads a clip's samples one by one from its ADPCM bytes.
class ClipReader {
public:
    void start(const uint8_t *adpcm, uint32_t samples)
    {
        _data = adpcm;
        _samples = samples;
        _pos = 0;
        _dec = Adpcm();
    }
    bool done() const
    {
        return _pos >= _samples;
    }
    int16_t next()
    {
        if (done()) {
            return 0;
        }
        uint8_t byte = _data[_pos >> 1];
        uint8_t nibble = (_pos & 1) ? (byte >> 4) : (byte & 15);
        _pos++;
        return _dec.decode(nibble);
    }

private:
    const uint8_t *_data = nullptr;
    uint32_t _samples = 0;
    uint32_t _pos = 0;
    Adpcm _dec;
};

// One sound effect playing at a pitch (Unity's AudioSource.pitch: faster and higher above 1), read from its clip
// and resampled with straight lines between samples. play() again restarts it, as the original's one source per
// mixer group did.
class Voice {
public:
    void play(const uint8_t *clip, size_t len, float pitch, float gain)
    {
        uint32_t rate = 0, samples = 0;
        if (!clip_header(clip, len, &rate, &samples) || (samples == 0)) {
            _on = false;
            return;
        }
        _reader.start(clip + CLIP_HEADER, samples);
        _step = (uint32_t)(pitch * (float)rate / (float)AUDIO_RATE * 65536.0f + 0.5f);
        _frac = 0;
        _a = _reader.next();
        _b = _reader.next();
        _gain = (int32_t)(gain * 32768.0f);
        _on = true;
    }

    void stop()
    {
        _on = false;
    }

    bool on() const
    {
        return _on;
    }

    // Adds n samples into a 32 bit mix (gain applied, Q15).
    void mix(int32_t *out, int n)
    {
        for (int i = 0; (i < n) && _on; i++) {
            int32_t s = _a + (int32_t)(((int64_t)(_b - _a) * (int32_t)_frac) >> 16);
            out[i] += (s * _gain) >> 15;
            _frac += _step;
            while (_frac >= 65536) {
                _frac -= 65536;
                if (_reader.done()) {
                    _on = false;
                    break;
                }
                _a = _b;
                _b = _reader.next();
            }
        }
    }

private:
    ClipReader _reader;
    uint32_t _step = 65536;
    uint32_t _frac = 0;
    int32_t _a = 0, _b = 0;
    int32_t _gain = 0;
    bool _on = false;
};

// The music, streamed: ADPCM bytes come in blocks from the card, and the stream starts over at the end (the
// original loops the song).
class MusicStream {
public:
    void restart()
    {
        _dec = Adpcm();
    }
    // Decodes the samples in bytes (two a byte) and adds them, at the music's gain, into out.
    void mix(const uint8_t *bytes, int count, int32_t *out)
    {
        constexpr int32_t gain = (int32_t)(MUSIC_GAIN * 32768.0f);
        for (int i = 0; i < count; i++) {
            out[2 * i] += ((int32_t)_dec.decode(bytes[i] & 15) * gain) >> 15;
            out[2 * i + 1] += ((int32_t)_dec.decode(bytes[i] >> 4) * gain) >> 15;
        }
    }
    Adpcm state() const
    {
        return _dec;
    }
    void set_state(const Adpcm &a)
    {
        _dec = a;
    }

private:
    Adpcm _dec;
};

// The mix down to 16 bit.
inline void mix_to_pcm(const int32_t *mix, int16_t *out, int n)
{
    for (int i = 0; i < n; i++) {
        int32_t s = mix[i];
        out[i] = (int16_t)((s > 32767) ? 32767 : ((s < -32768) ? -32768 : s));
    }
}

} // namespace orbit
