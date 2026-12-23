#include <cstdio>
#include <cstring>
#include "brightness_level.hpp"
#include "settings_text.hpp"
#include "password_layout.hpp"

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void test_brightness_floor()
{
    CHECK(brightness_level::MIN_PERCENT == 20, "floor is %d", brightness_level::MIN_PERCENT);
    CHECK(brightness_level::clamp(0) == 20, "0 %% gives %d", brightness_level::clamp(0));
    CHECK(brightness_level::clamp(-5) == 20, "-5 %% gives %d", brightness_level::clamp(-5));
    CHECK(brightness_level::clamp(19) == 20, "19 %% gives %d", brightness_level::clamp(19));
    CHECK(brightness_level::clamp(20) == 20, "20 %% gives %d", brightness_level::clamp(20));
    CHECK(brightness_level::clamp(55) == 55, "55 %% gives %d", brightness_level::clamp(55));
    CHECK(brightness_level::clamp(100) == 100, "100 %% gives %d", brightness_level::clamp(100));
    CHECK(brightness_level::clamp(180) == 100, "180 %% gives %d", brightness_level::clamp(180));
    printf("ok   brightness: never below 20 %%, never above 100 %%\n");
}

static void test_brightness_from_saved()
{
    CHECK(brightness_level::from_saved(brightness_level::DEFAULT_PERCENT) == 100, "no saved value is not 100 %%");
    CHECK(brightness_level::from_saved(0) == 20, "a saved 0 gives %d", brightness_level::from_saved(0));
    CHECK(brightness_level::from_saved(255) == 100, "a saved 255 gives %d", brightness_level::from_saved(255));
    CHECK(brightness_level::from_saved(42) == 42, "a saved 42 gives %d", brightness_level::from_saved(42));
    printf("ok   brightness: a saved value out of range comes back inside it, none saved is 100 %%\n");
}

static void test_signal_word()
{
    CHECK(strcmp(settings_text::signal_word(-40), "Strong") == 0, "-40");
    CHECK(strcmp(settings_text::signal_word(-60), "Strong") == 0, "-60");
    CHECK(strcmp(settings_text::signal_word(-61), "Good") == 0, "-61");
    CHECK(strcmp(settings_text::signal_word(-70), "Good") == 0, "-70");
    CHECK(strcmp(settings_text::signal_word(-71), "Weak") == 0, "-71");
    CHECK(strcmp(settings_text::signal_word(-95), "Weak") == 0, "-95");
    printf("ok   signal: same steps as the status bar icon (-60, -70 dBm)\n");
}

static void test_format_size()
{
    char buf[32];
    settings_text::format_size(0, buf, sizeof(buf));
    CHECK(strcmp(buf, "0 KB") == 0, "0 bytes: %s", buf);
    settings_text::format_size(63488, buf, sizeof(buf));
    CHECK(strcmp(buf, "62 KB") == 0, "63488 bytes: %s", buf);
    settings_text::format_size(1024 * 1024 - 1, buf, sizeof(buf));
    CHECK(strcmp(buf, "1023 KB") == 0, "just under 1 MB: %s", buf);
    settings_text::format_size(1024 * 1024, buf, sizeof(buf));
    CHECK(strcmp(buf, "1.0 MB") == 0, "1 MB: %s", buf);
    settings_text::format_size((size_t)8 * 1024 * 1024, buf, sizeof(buf));
    CHECK(strcmp(buf, "8.0 MB") == 0, "8 MB: %s", buf);
    settings_text::format_size((size_t)(6.25 * 1024 * 1024), buf, sizeof(buf));
    CHECK(strcmp(buf, "6.2 MB") == 0, "6.25 MB: %s", buf);
    printf("ok   size: KB below 1 MB, MB with one decimal from there\n");
}

static void test_format_uptime()
{
    char buf[32];
    settings_text::format_uptime(45, buf, sizeof(buf));
    CHECK(strcmp(buf, "45 s") == 0, "45: %s", buf);
    settings_text::format_uptime(12 * 60 + 5, buf, sizeof(buf));
    CHECK(strcmp(buf, "12 min") == 0, "12 min: %s", buf);
    settings_text::format_uptime(3 * 3600 + 5 * 60, buf, sizeof(buf));
    CHECK(strcmp(buf, "3 h 05 min") == 0, "3 h 5 min: %s", buf);
    settings_text::format_uptime(2 * 86400 + 4 * 3600 + 30, buf, sizeof(buf));
    CHECK(strcmp(buf, "2 d 4 h") == 0, "2 d 4 h: %s", buf);
    settings_text::format_uptime(-3, buf, sizeof(buf));
    CHECK(strcmp(buf, "0 s") == 0, "negative: %s", buf);
    settings_text::format_revision(2, buf, sizeof(buf));
    CHECK(strcmp(buf, "v0.2") == 0, "revision 2: %s", buf);
    settings_text::format_revision(102, buf, sizeof(buf));
    CHECK(strcmp(buf, "v1.2") == 0, "revision 102: %s", buf);
    printf("ok   uptime and chip revision text\n");
}

static void test_password_keyboard_layout()
{
    using namespace password_layout;
    constexpr int SCREEN = 480;
    constexpr int R = SCREEN_CORNER_RADIUS;

    const Rect kb = keyboard_rect(SCREEN, SCREEN, 268);
    CHECK(kb.x == 32 && kb.w == 416, "sides: x %d w %d", kb.x, kb.w);
    CHECK(kb.y == 268, "top %d", kb.y);
    CHECK(kb.y + kb.h == SCREEN - BOTTOM_INSET, "bottom %d", kb.y + kb.h);
    CHECK(kb.h / 4 >= 40, "rows of %d px", kb.h / 4);
    constexpr int HOME_BAR_TOP = 462;
    CHECK(kb.y + kb.h <= HOME_BAR_TOP - 4, "the home bar at y %d covers the keyboard ending at %d", HOME_BAR_TOP, kb.y + kb.h);
    CHECK(rect_visible(kb, SCREEN, SCREEN, R), "a keyboard corner is under the round glass corner");

    const Rect low = keyboard_rect(SCREEN, SCREEN, 400);
    CHECK(low.h == MIN_HEIGHT, "short space keeps %d px, got %d", MIN_HEIGHT, low.h);
    CHECK(low.y + low.h <= SCREEN, "a late top runs past the bottom: %d", low.y + low.h);
    CHECK(rect_visible(low, SCREEN, SCREEN, R), "moved up keyboard is under a corner");

    CHECK(!point_visible(0, 0, SCREEN, SCREEN, R), "the very corner shows");
    CHECK(!point_visible(10, SCREEN - 10, SCREEN, SCREEN, R), "10 px from a corner shows");
    CHECK(point_visible(SCREEN / 2, SCREEN - 1, SCREEN, SCREEN, R), "the bottom middle is hidden");
    CHECK(point_visible(0, SCREEN / 2, SCREEN, SCREEN, R), "the left middle is hidden");
    CHECK(!point_visible(SCREEN, 10, SCREEN, SCREEN, R), "off the screen shows");
    printf("ok   password keyboard: on screen above the home bar, 4 rows of 40 px or more, clear of the round corners\n");
}

int main()
{
    test_brightness_floor();
    test_brightness_from_saved();
    test_signal_word();
    test_format_size();
    test_format_uptime();
    test_password_keyboard_layout();
    if (s_failures != 0) {
        printf("%d check(s) failed\n", s_failures);
        return 1;
    }
    printf("all settings tests passed\n");
    return 0;
}
