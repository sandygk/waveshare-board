#pragma once

#include <cstdint>

// Orbit Duet's colors, exactly as the original Unity game has them (Sandy's rule, 2026-12-04): the same color set,
// the same palettes in the same groups and order, picked the same way (orbit_logic.hpp), except that the menu is always a stage 1 set (Sandy, 2026-12-04).
//
// From the Unity project (read only): Assets/Palettes/Color Set.asset (the 25 colors, Unity floats times 255,
// rounded; the project renders in gamma space, so these are the shown values), the palette assets under
// Assets/Palettes/Group N (each lists three colors and which one each item uses) and the PaletteSetter in
// Assets/Scenes/Main.unity (which palettes make each group, in its order). Host tested (test/host/test_orbit.cpp).
namespace orbit {

enum ColorId : uint8_t {
    LIGHT_RED, LIGHT_ORANGE, LIGHT_YELLOW, LIGHT_GREEN, LIGHT_BLUE, LIGHT_VIOLET, LIGHT_PINK,
    DARK_RED, DARK_ORANGE, DARK_YELLOW, DARK_GREEN, DARK_BLUE, DARK_VIOLET, DARK_PINK,
    NEON_RED, NEON_ORANGE, NEON_YELLOW, NEON_GREEN, NEON_BLUE, NEON_VIOLET, NEON_PINK,
    LIGHT_GREY, DARK_GREY, WHITE, BLACK,
    COLOR_COUNT
};

// RGB 0xRRGGBB, in ColorId order (ColorSet.cs).
constexpr uint32_t COLOR_SET[COLOR_COUNT] = {
    0xF28989,  // LightRed
    0xFFB37E,  // LightOrange
    0xFBFFBC,  // LightYellow
    0x8ED29C,  // LightGreen
    0x79B6E9,  // LightBlue
    0xB59BF6,  // LightViolet
    0xDE94DF,  // LightPink
    0x985353,  // DarkRed
    0xF6B048,  // DarkOrange
    0xC9BA45,  // DarkYellow
    0x568955,  // DarkGreen
    0x536A9F,  // DarkBlue
    0x7C5490,  // DarkViolet
    0x925489,  // DarkPink
    0xFF8181,  // NeonRed
    0xFFC174,  // NeonOrange
    0xF8FF76,  // NeonYellow
    0x99FF90,  // NeonGreen
    0x7ADEFF,  // NeonBlue
    0xB192FF,  // NeonViolet
    0xFFA1F9,  // NeonPink
    0x3E3E3E,  // LightGrey
    0x272727,  // DarkGrey
    0xFFFFFF,  // White
    0x000000,  // Black
};

// The things a palette colors (Palette.cs ItemId). The notches use the obstacle color, which every palette sets
// to its background color, so they read as cuts in the track.
enum class Item : uint8_t { PLAYER, OBSTACLE, BUTTON, BACKGROUND, TEXT, TRACK };

struct Palette {
    const char *name;
    uint8_t colors[3];
    uint8_t player, obstacle, button, background, text, track;  // indexes into colors

    uint32_t rgb(Item item) const
    {
        uint8_t i = 0;
        switch (item) {
        case Item::PLAYER: i = player; break;
        case Item::OBSTACLE: i = obstacle; break;
        case Item::BUTTON: i = button; break;
        case Item::BACKGROUND: i = background; break;
        case Item::TEXT: i = text; break;
        case Item::TRACK: i = track; break;
        }
        return COLOR_SET[colors[i]];
    }
};

// Groups 0 to 3 use one item layout, Neon another (button and text in the ball color), B&W and W&B a third.
#define ORBIT_PAL_A(n, a, b, c) {n, {a, b, c}, 2, 1, 0, 1, 0, 0}
#define ORBIT_PAL_NEON(n, a, b, c) {n, {a, b, c}, 2, 1, 2, 1, 2, 0}
#define ORBIT_PAL_BW(n, a, b, c) {n, {a, b, c}, 1, 1, 0, 1, 0, 0}

// One group per stage (the stage index picks the group), each in the scene's order.
constexpr Palette GROUP_0[] = {  // Light
    ORBIT_PAL_A("Light Pink", WHITE, LIGHT_PINK, LIGHT_GREEN),
    ORBIT_PAL_A("Light Blue", WHITE, LIGHT_BLUE, LIGHT_RED),
    ORBIT_PAL_A("Light Red", WHITE, LIGHT_RED, LIGHT_BLUE),
    ORBIT_PAL_A("Light Green", WHITE, LIGHT_GREEN, LIGHT_ORANGE),
    ORBIT_PAL_A("Light Violet", WHITE, LIGHT_VIOLET, LIGHT_GREEN),
};
constexpr Palette GROUP_1[] = {  // Dark
    ORBIT_PAL_A("Dark Violet", WHITE, DARK_VIOLET, DARK_GREEN),
    ORBIT_PAL_A("Dark Blue", WHITE, DARK_BLUE, DARK_RED),
    ORBIT_PAL_A("Dark Pink", WHITE, DARK_PINK, DARK_GREEN),
    ORBIT_PAL_A("Dark Red", WHITE, DARK_RED, DARK_BLUE),
    ORBIT_PAL_A("Dark Green", WHITE, DARK_GREEN, DARK_ORANGE),
};
constexpr Palette GROUP_2[] = {  // Dark Track
    ORBIT_PAL_A("Dark Track Pink", DARK_GREY, DARK_PINK, LIGHT_GREEN),
    ORBIT_PAL_A("Dark Track Blue", DARK_GREY, DARK_BLUE, LIGHT_RED),
    ORBIT_PAL_A("Dark Track Green", DARK_GREY, DARK_GREEN, LIGHT_ORANGE),
    ORBIT_PAL_A("Dark Track Red", DARK_GREY, DARK_RED, LIGHT_BLUE),
    ORBIT_PAL_A("Dark Track Violet", DARK_GREY, DARK_VIOLET, LIGHT_BLUE),
};
constexpr Palette GROUP_3[] = {  // Dark Background
    ORBIT_PAL_A("Dark Background Red", DARK_RED, DARK_GREY, LIGHT_BLUE),
    ORBIT_PAL_A("Dark Background Green", DARK_GREEN, DARK_GREY, LIGHT_ORANGE),
    ORBIT_PAL_A("Dark Background Pink", DARK_PINK, DARK_GREY, LIGHT_GREEN),
    ORBIT_PAL_A("Dark Background Blue", DARK_BLUE, DARK_GREY, LIGHT_RED),
    ORBIT_PAL_A("Dark Background Violet", DARK_VIOLET, DARK_GREY, LIGHT_GREEN),
};
constexpr Palette GROUP_4[] = {  // Neon
    ORBIT_PAL_NEON("Neon Blue", LIGHT_GREY, BLACK, NEON_BLUE),
    ORBIT_PAL_NEON("Neon Red", LIGHT_GREY, BLACK, NEON_RED),
    ORBIT_PAL_NEON("Neon Orange", LIGHT_GREY, BLACK, NEON_ORANGE),
    ORBIT_PAL_NEON("Neon Violet", LIGHT_GREY, BLACK, NEON_VIOLET),
    ORBIT_PAL_NEON("Neon Pink", LIGHT_GREY, BLACK, NEON_PINK),
    ORBIT_PAL_NEON("Neon Yellow", LIGHT_GREY, BLACK, NEON_YELLOW),
    ORBIT_PAL_NEON("Neon Green", LIGHT_GREY, BLACK, NEON_GREEN),
};
constexpr Palette GROUP_5[] = {  // B&W
    ORBIT_PAL_BW("Black And White", WHITE, BLACK, LIGHT_RED),
};
constexpr Palette GROUP_6[] = {  // W&B
    ORBIT_PAL_BW("White And Black", BLACK, WHITE, LIGHT_RED),
};

#undef ORBIT_PAL_A
#undef ORBIT_PAL_NEON
#undef ORBIT_PAL_BW

struct Group {
    const Palette *palettes;
    int count;
};

constexpr int GROUP_COUNT = 7;
constexpr Group GROUPS[GROUP_COUNT] = {
    {GROUP_0, 5}, {GROUP_1, 5}, {GROUP_2, 5}, {GROUP_3, 5}, {GROUP_4, 7}, {GROUP_5, 1}, {GROUP_6, 1},
};

// RGB565 for the panel.
constexpr uint16_t rgb565(uint32_t rgb)
{
    return (uint16_t)(((rgb >> 8) & 0xF800) | ((rgb >> 5) & 0x07E0) | ((rgb >> 3) & 0x001F));
}

} // namespace orbit
