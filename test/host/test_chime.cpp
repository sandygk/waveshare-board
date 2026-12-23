#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "timer_chime.hpp"

using namespace esp_brookesia::apps::timer;

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

constexpr int R = ChimeSynth::RATE;

static std::vector<int16_t> render_seconds(float seconds)
{
    ChimeSynth synth;
    std::vector<int16_t> out((size_t)(seconds * R));
    // In blocks of 256, as the chime task writes it.
    for (size_t i = 0; i < out.size(); i += 256) {
        int n = (int)std::min<size_t>(256, out.size() - i);
        synth.render(out.data() + i, n);
    }
    return out;
}

// The size of one frequency in a stretch of samples (Goertzel), as a 0..32767 amplitude.
static double tone(const std::vector<int16_t> &s, float from_s, float to_s, double hz)
{
    size_t a = (size_t)(from_s * R);
    size_t b = (size_t)(to_s * R);
    double c = 0;
    double d = 0;
    for (size_t i = a; i < b; i++) {
        double ph = 2 * M_PI * hz * (double)(i - a) / R;
        c += s[i] * cos(ph);
        d += s[i] * sin(ph);
    }
    return 2 * hypot(c, d) / (double)(b - a);
}

static int peak(const std::vector<int16_t> &s, float from_s, float to_s)
{
    int p = 0;
    for (size_t i = (size_t)(from_s * R); i < (size_t)(to_s * R); i++) {
        p = std::max(p, abs((int)s[i]));
    }
    return p;
}

static void test_two_notes()
{
    std::vector<int16_t> s = render_seconds(4.0f);
    // Late in the ramp the level is low; compare tones relative to each other.
    double e_first = tone(s, 0.02f, 0.32f, ChimeSynth::E6_HZ);
    double c_first = tone(s, 0.02f, 0.32f, ChimeSynth::C6_HZ);
    double c_second = tone(s, 0.37f, 0.67f, ChimeSynth::C6_HZ);
    CHECK(e_first > 20 * c_first, "the first note is E6: E %f, C %f", e_first, c_first);
    CHECK(c_second > 0.5 * e_first, "C6 comes in at 0.35 s: C %f vs E %f", c_second, e_first);
    CHECK(peak(s, 0.0f, 0.34f) > 0 && peak(s, 0.0f, 0.0001f) == 0, "it starts from silence");
    // The second harmonic is there, well under the fundamental.
    double h = tone(s, 0.02f, 0.12f, 2 * ChimeSynth::E6_HZ);
    double f = tone(s, 0.02f, 0.12f, ChimeSynth::E6_HZ);
    CHECK(h > 0.05 * f && h < 0.25 * f, "second harmonic about 15 dB down: %f of %f", h, f);
    // Each 2 s the pair comes again.
    CHECK(tone(s, 2.02f, 2.32f, ChimeSynth::E6_HZ) > 10 * tone(s, 1.6f, 1.9f, ChimeSynth::E6_HZ),
          "E6 strikes again at 2 s");
    printf("ok   the chime: E6, then C6 0.35 s later, every 2 s, a bell with a soft second harmonic\n");
}

static void test_decay_and_attack()
{
    std::vector<int16_t> s = render_seconds(2.0f);
    // A note dies away with about a 0.55 s time constant: after 0.3 s it is near e^-0.55 of its start.
    double early = tone(s, 0.010f, 0.060f, ChimeSynth::E6_HZ);
    double later = tone(s, 0.270f, 0.320f, ChimeSynth::E6_HZ);
    double ratio = (later / early) * ChimeSynth::level_at(0.040f) / ChimeSynth::level_at(0.295f);
    CHECK(ratio > 0.5 && ratio < 0.65, "E6 falls to about 58 %% after 0.26 s, got %f", ratio);
    // A soft start: within the first millisecond the sound is still small.
    CHECK(peak(s, 0.0f, 0.001f) < peak(s, 0.005f, 0.010f) / 3, "a 5 ms attack, no click");
    printf("ok   each note starts in 5 ms and dies away like the approved sound\n");
}

static void test_level_grows_then_holds()
{
    CHECK(std::fabs(ChimeSynth::level_at(0) - powf(10, -24.6f / 20)) < 1e-4, "starts 24.6 dB down");
    CHECK(std::fabs(ChimeSynth::level_at(10) - 1.0f) < 1e-6, "full level at 10 s");
    CHECK(ChimeSynth::level_at(40) == 1.0f, "and stays there");
    float last = 0;
    for (int t = 0; t <= 10; t++) {
        float l = ChimeSynth::level_at((float)t);
        CHECK(l > last, "louder every second: %f at %d s", l, t);
        last = l;
    }
    std::vector<int16_t> s = render_seconds(30.0f);
    int first = peak(s, 0.0f, 0.3f);
    int full = peak(s, 24.0f, 24.3f);
    CHECK(full > 14 * first && full < 20 * first, "the 24th second is about 17 times the first: %d vs %d", full, first);
    int loudest = peak(s, 0.0f, 30.0f);
    CHECK(loudest < 20000 && loudest > 12000, "loudest peak about half scale, no clipping: %d", loudest);
    CHECK(std::abs(peak(s, 26.0f, 26.3f) - full) < full / 50, "steady after 10 s");
    printf("ok   the chime starts quiet, grows evenly for 10 s, then holds, without clipping\n");
}

static void test_fade()
{
    CHECK(chime_fade_gain(0) == 1.0f, "a stop fades from full");
    CHECK(chime_fade_gain(CHIME_FADE_SAMPLES / 2) == 0.5f, "half way at 10 ms");
    CHECK(chime_fade_gain(CHIME_FADE_SAMPLES) == 0.0f && chime_fade_gain(100000) == 0.0f, "silent after 20 ms");
    printf("ok   a stop fades out over 20 ms\n");
}

int main()
{
    test_two_notes();
    test_decay_and_attack();
    test_level_grows_then_holds();
    test_fade();
    if (s_failures != 0) {
        printf("%d failure(s)\n", s_failures);
        return 1;
    }
    printf("all chime tests passed\n");
    return 0;
}
