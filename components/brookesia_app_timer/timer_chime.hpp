#pragma once

#include <cmath>
#include <cstdint>

// The Timer's chime, made from the approved sound in the design (chime-two-note.wav): a soft bell note on
// E6, then C6 0.35 s later, every 2 s. Each note is a sine with its second harmonic (14.6 dB lower) that
// starts in 5 ms and dies away (time constants 0.55 s and 0.18 s, measured from the file). The whole chime
// starts 24.6 dB down and grows evenly in dB to full level over the first 10 s, then stays there. Mono, signed 16 bit, generated as it plays, so no sound file is stored.

namespace esp_brookesia::apps::timer {

class ChimeSynth {
public:
    static constexpr int RATE = 16000;
    static constexpr float CYCLE_S = 2.0f;
    static constexpr float SECOND_NOTE_S = 0.35f;
    static constexpr float E6_HZ = 1318.51f;
    static constexpr float C6_HZ = 1046.50f;
    static constexpr float PEAK = 0.323f * 32767.0f;  // a note's first peak at full level, matched to the file
    static constexpr float HARMONIC = 0.186f;        // second harmonic, -14.6 dB
    static constexpr float TAU_S = 0.545f;
    static constexpr float TAU_HARMONIC_S = 0.18f;
    static constexpr float ATTACK_S = 0.005f;
    static constexpr float START_DB = -24.6f;
    static constexpr float RAMP_S = 10.0f;

    ChimeSynth()
    {
        for (int v = 0; v < VOICES; v++) {
            _voices[v].active = false;
        }
    }

    // The level after t seconds of ringing, 0..1.
    static float level_at(float t)
    {
        float db = (t >= RAMP_S) ? 0.0f : START_DB * (1.0f - t / RAMP_S);
        return powf(10.0f, db / 20.0f);
    }

    // Writes the next n samples.
    void render(int16_t *out, int n)
    {
        for (int i = 0; i < n; i++) {
            int in_cycle = (int)(_sample % CYCLE_SAMPLES);
            if (in_cycle == 0) {
                trigger(E6_HZ);
            } else if (in_cycle == SECOND_NOTE_SAMPLE) {
                trigger(C6_HZ);
            }
            if ((_sample % LEVEL_STEP) == 0) {
                _level = level_at((float)_sample / RATE);
            }
            float acc = 0.0f;
            for (int v = 0; v < VOICES; v++) {
                Voice &vc = _voices[v];
                if (!vc.active) {
                    continue;
                }
                float env = (vc.age < ATTACK_SAMPLES) ? ((float)vc.age / ATTACK_SAMPLES) : 1.0f;
                acc += env * (vc.f.im + vc.h.im);
                vc.f.step();
                vc.h.step();
                if (++vc.age > LIFE_SAMPLES) {
                    vc.active = false;
                }
            }
            float s = acc * _level;
            if (s > 32767.0f) {
                s = 32767.0f;
            } else if (s < -32768.0f) {
                s = -32768.0f;
            }
            out[i] = (int16_t)lrintf(s);
            _sample++;
        }
    }

    uint64_t samples() const
    {
        return _sample;
    }

private:
    // A decaying sine as a turning complex number: one multiply per sample, no sinf.
    struct Phasor {
        float re = 0.0f;
        float im = 0.0f;
        float cr = 1.0f;
        float ci = 0.0f;

        void start(float amp, float hz, float tau_s)
        {
            float w = 2.0f * (float)M_PI * hz / RATE;
            float k = expf(-1.0f / (tau_s * RATE));
            cr = k * cosf(w);
            ci = k * sinf(w);
            re = amp;   // im is the output: sin from 0
            im = 0.0f;
        }

        void step()
        {
            float r = re * cr - im * ci;
            float i = re * ci + im * cr;
            re = r;
            im = i;
        }
    };

    struct Voice {
        bool active = false;
        int age = 0;
        Phasor f;
        Phasor h;
    };

    void trigger(float hz)
    {
        // The oldest voice goes: a voice lives two cycles, so the tail of the last note of each pitch fades out
        // on its own instead of being cut.
        int pick = 0;
        for (int v = 0; v < VOICES; v++) {
            if (!_voices[v].active) {
                pick = v;
                break;
            }
            if (_voices[v].age > _voices[pick].age) {
                pick = v;
            }
        }
        Voice &vc = _voices[pick];
        vc.active = true;
        vc.age = 0;
        vc.f.start(PEAK, hz, TAU_S);
        vc.h.start(PEAK * HARMONIC, 2.0f * hz, TAU_HARMONIC_S);
    }

    static constexpr int VOICES = 4;
    static constexpr int CYCLE_SAMPLES = (int)(CYCLE_S * RATE);
    static constexpr int SECOND_NOTE_SAMPLE = (int)(SECOND_NOTE_S * RATE);
    static constexpr int ATTACK_SAMPLES = (int)(ATTACK_S * RATE);
    static constexpr int LIFE_SAMPLES = 2 * CYCLE_SAMPLES - 1;
    static constexpr int LEVEL_STEP = 256;

    Voice _voices[VOICES];
    uint64_t _sample = 0;
    float _level = 0.0f;
};

// The last few milliseconds after a stop: the level falls to 0 over FADE_SAMPLES so the speaker does not
// click. Returns the gain for sample i of the fade.
constexpr int CHIME_FADE_SAMPLES = 320;  // 20 ms at 16 kHz

inline float chime_fade_gain(int i)
{
    if (i >= CHIME_FADE_SAMPLES) {
        return 0.0f;
    }
    return 1.0f - (float)i / CHIME_FADE_SAMPLES;
}

} // namespace esp_brookesia::apps::timer
