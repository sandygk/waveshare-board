#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include "brightness_level.hpp"
#include "flashlight_logic.hpp"
#include "screen_idle_logic.hpp"

using flashlight::Light;
using flashlight::Mode;

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void test_open_at_100_white()
{
    Light l;
    CHECK(l.open(40) == 100, "opens at 100 %%");
    CHECK(l.mode() == Mode::WHITE, "opens White");
    l.raise();
    l.next();
    l.leave();
    CHECK(l.open(40) == 100, "each open starts at 100 %% again");
    CHECK(l.mode() == Mode::WHITE, "and White again");
}

static void test_steps_and_clamp()
{
    Light l;
    l.open(30);
    CHECK(l.lower() == 90, "First lowers 10 %%");
    CHECK(l.lower() == 80, "to 80");
    CHECK(l.lower() == 70, "to 70");
    CHECK(l.lower() == 60, "to 60");
    CHECK(l.lower() == 50, "to 50");
    CHECK(l.lower() == 50, "50 is the floor");
    CHECK(l.lower() == 50, "still 50");
    CHECK(l.raise() == 60, "Last raises 10 %%");
    for (int i = 0; i < 10; i++) {
        l.raise();
    }
    CHECK(l.level() == 100, "100 is the top");
    CHECK(l.raise() == 100, "still 100");
    CHECK(flashlight::clamp_light(45) == 50 && flashlight::clamp_light(130) == 100, "clamp at both ends");
}

static void test_restore_users_level()
{
    Light l;
    l.open(40);
    l.raise();
    CHECK(l.leave() == 40, "leaving sets back the user's 40 %%, not the light's level");
    CHECK(l.leave() == -1, "the close right after the home pause sets nothing again");
    Light p;
    p.open(60);
    p.lower();
    CHECK(p.leave() == 60, "pause restores");
    CHECK(p.resume(60) == 90, "resume keeps the light's level");
    CHECK(p.leave() == 60, "close restores the same level");
    Light twice;
    twice.open(30);
    CHECK(twice.resume(80) == 100, "a resume while on stays at the light's level");
    CHECK(twice.leave() == 30, "the user's 30 %% is kept, not the light's 100 %%");
    Light odd;
    odd.open(5);
    CHECK(odd.leave() == brightness_level::MIN_PERCENT, "an out of range user level comes back clamped");
    Light low;
    low.open(brightness_level::MIN_PERCENT);
    CHECK(low.leave() == brightness_level::MIN_PERCENT, "the lowest Settings level comes back exactly");
}

static void test_mode_cycle()
{
    Light l;
    l.open(50);
    CHECK(l.next() == Mode::WARM, "Middle: Warm light");
    CHECK(l.next() == Mode::BLUE_AQUA, "then Blue and aqua");
    CHECK(l.next() == Mode::PURPLE_PINK, "then Purple and pink");
    CHECK(l.next() == Mode::WHITE, "then White again");
    CHECK(l.next() == Mode::WARM, "and round again");
}

static void test_colors()
{
    CHECK(flashlight::color_at(Mode::WHITE, 0) == 0xFFFFFF, "White is plain white");
    CHECK(flashlight::color_at(Mode::WHITE, 3333) == 0xFFFFFF, "and never changes");
    CHECK(flashlight::color_at(Mode::WARM, 0) == 0xFFE68A, "Warm light is #FFE68A");
    CHECK(flashlight::color_at(Mode::WARM, 7777) == 0xFFE68A, "and never changes");
    CHECK(!flashlight::cycles(Mode::WHITE) && !flashlight::cycles(Mode::WARM), "the plain modes do not cycle");
    CHECK(flashlight::cycles(Mode::BLUE_AQUA) && flashlight::cycles(Mode::PURPLE_PINK), "the two color modes cycle");
    CHECK(flashlight::color_at(Mode::BLUE_AQUA, 0) == 0x2D5DEB, "the loop starts blue");
    CHECK(flashlight::color_at(Mode::BLUE_AQUA, 5000) == 0x14B4CC, "aqua halfway, at 5 s");
    CHECK(flashlight::color_at(Mode::BLUE_AQUA, 10000) == 0x2D5DEB, "blue again at 10 s");
    CHECK(flashlight::color_at(Mode::PURPLE_PINK, 0) == 0x7C3AED, "the loop starts purple");
    CHECK(flashlight::color_at(Mode::PURPLE_PINK, 5000) == 0xB955DD, "pink halfway");
    CHECK(flashlight::color_at(Mode::PURPLE_PINK, 20000) == 0x7C3AED, "purple after two loops");
    CHECK(flashlight::color_at(Mode::BLUE_AQUA, 2500) == flashlight::color_at(Mode::BLUE_AQUA, 7500),
          "the way back mirrors the way there");
}

static void test_ease()
{
    CHECK(flashlight::half_ease(0.0f) == 0.0f, "the ease starts at 0");
    CHECK(std::fabs(flashlight::half_ease(1.0f) - 1.0f) < 1e-5f, "and ends at 1");
    CHECK(std::fabs(flashlight::half_ease(0.5f) - 0.5f) < 1e-5f, "it is halfway at half time");
    // 30 % sine and 70 % smootherstep at x = 0.25: 0.3 * 0.146447 + 0.7 * 0.103516 = 0.116395.
    CHECK(std::fabs(flashlight::half_ease(0.25f) - 0.116395f) < 1e-4f, "the blend is 30 %% sine, 70 %% smootherstep");
    float last = -1.0f;
    bool rising = true;
    for (int i = 0; i <= 100; i++) {
        float e = flashlight::half_ease(i / 100.0f);
        rising = rising && (e >= last);
        last = e;
    }
    CHECK(rising, "the ease never goes back");
    // It lingers at each color: the first and last 5 % of a half loop move less than a linear blend's 5 %.
    CHECK(flashlight::half_ease(0.05f) < 0.01f, "slow out of the first color");
    CHECK(1.0f - flashlight::half_ease(0.95f) < 0.01f, "slow into the second color");
}

static void test_smooth_steps()
{
    // At about 30 updates a second, no update moves any channel by more than a few levels: no visible jump.
    int worst = 0;
    for (Mode m : {Mode::BLUE_AQUA, Mode::PURPLE_PINK}) {
        uint32_t prev = flashlight::color_at(m, 0);
        for (uint32_t t = flashlight::CYCLE_UPDATE_MS; t <= 2 * flashlight::CYCLE_MS; t += flashlight::CYCLE_UPDATE_MS) {
            uint32_t c = flashlight::color_at(m, t);
            for (int shift = 0; shift <= 16; shift += 8) {
                int d = std::abs((int)((c >> shift) & 0xFF) - (int)((prev >> shift) & 0xFF));
                worst = (d > worst) ? d : worst;
            }
            prev = c;
        }
    }
    CHECK(worst <= 3, "largest step between two updates is %d levels of 255", worst);
    CHECK(flashlight::CYCLE_UPDATE_MS <= 34, "about 30 updates a second");
    CHECK(flashlight::rgb565(0xFFFFFF) == 0xFFFF && flashlight::rgb565(0x000000) == 0, "RGB565 ends");
    CHECK(flashlight::rgb565(0xFF0000) == 0xF800 && flashlight::rgb565(0x00FF00) == 0x07E0, "RGB565 channels");
}

static void test_bar()
{
    CHECK(flashlight::bar_fill_px(50) == flashlight::BAR_WIDTH / 6, "50 %% fills one step of six");
    CHECK(flashlight::bar_fill_px(80) == flashlight::BAR_WIDTH * 4 / 6, "80 %% fills four");
    CHECK(flashlight::bar_fill_px(100) == flashlight::BAR_WIDTH, "100 %% fills the track");
    CHECK(flashlight::bar_opa(0) == 255 && flashlight::bar_opa(1000) == 255, "shown at full for 1 s");
    CHECK(flashlight::bar_opa(1150) > 0 && flashlight::bar_opa(1150) < 255, "then fading");
    CHECK(flashlight::bar_opa(1300) == 0 && flashlight::bar_opa(5000) == 0, "gone after the fade");
    CHECK(flashlight::BAR_BOTTOM_MARGIN >= 32, "the bar keeps 32 px from the bottom edge");
}

static void test_stays_awake()
{
    screen_idle::Screen s = screen_idle::classify("Flashlight", false);
    CHECK(!screen_idle::may_turn_off(s), "the screen never turns off on its own while the Flashlight is open");
    CHECK(!screen_idle::middle_sleeps(s), "a short Middle press changes the mode, it does not power the board off");
}

int main()
{
    test_open_at_100_white();
    test_steps_and_clamp();
    test_restore_users_level();
    test_mode_cycle();
    test_colors();
    test_ease();
    test_smooth_steps();
    test_bar();
    test_stays_awake();
    if (s_failures != 0) {
        printf("test_flashlight: %d failures\n", s_failures);
        return 1;
    }
    printf("test_flashlight: all passed\n");
    return 0;
}
