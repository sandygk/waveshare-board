#pragma once

#include <cstdint>

// Where the launcher's folders draw, in screen pixels (480 x 480, the status bar's 40 px on top), and their
// colors. Pure code shared by main/launcher_folders.cpp (LVGL) and the host test's render of the same screens
// (test/host/test_launcher.cpp, which also checks every box against the glass's rounded corners).
//
// The tiles keep Brookesia's launcher look: a 98 px icon in a 140 px wide cell with its name under it in
// Brookesia's 16 px font, white on black. The highlighted tile (keys or touch) grows to 106 px and gets a soft
// white ring 12 px out from the 98 px icon. A folder tile is a dark grey rounded square holding its apps' icons
// at 36 px, two by two. An open folder shows its name over a dark panel holding its apps as full tiles.
namespace launcher_layout {

constexpr int SCREEN = 480;
constexpr int STATUS_BAR = 40;

constexpr int CELL_W = 140;
constexpr int COLUMNS = 3;
constexpr int ICON = 98;               // Brookesia's launcher icon size
constexpr int ICON_PRESSED = 88;       // Brookesia's, while a finger is on it
constexpr int ICON_SELECTED = 106;     // the highlighted tile
constexpr int RING = ICON + 24;        // the highlight ring's outer size, centered on the icon
constexpr int RING_WIDTH = 3;
constexpr int RING_RADIUS = 34;
constexpr uint32_t RING_COLOR = 0xFFFFFF;
constexpr uint8_t RING_OPA = 200;      // of 255
constexpr int LABEL_GAP = 16;          // from the 98 px icon's bottom to the name's line top
constexpr int LABEL_LINE = 19;         // Brookesia's 16 px font's line height

// Folder tiles.
constexpr int TILE_RADIUS = 24;
constexpr uint32_t TILE_COLOR = 0x3A3A3C;
constexpr uint8_t TILE_OPA = 190;      // over the wallpaper
constexpr uint32_t TILE_PRESSED_COLOR = 0x545458;
constexpr int MINI = 36;               // an app's icon inside a folder tile (at ICON)
constexpr int MINI_PAD = 9;
constexpr int MINI_GAP = 8;
constexpr int MINI_MAX = 4;            // the first four apps show

// The launcher: the folders in one row, a little under the middle of the space under the status bar.
constexpr int HOME_ICON_Y = 176;       // the 98 px icons' top
constexpr int HOME_PER_PAGE = COLUMNS;

// An open folder: its name over the panel, the two centered together in the space under the status bar (for two
// rows of apps they fill it, the name 62 px down).
constexpr int TITLE_MIN_Y = 62;        // the name's line top at the highest (Brookesia's 24 px font)
constexpr int TITLE_LINE = 27;
constexpr int TITLE_TO_PANEL = 48;     // the name's line top to the panel top
constexpr int PANEL_X = 20;
constexpr int PANEL_W = SCREEN - 2 * PANEL_X;
constexpr int PANEL_RADIUS = 36;
constexpr uint32_t PANEL_COLOR = 0x1C1C1E;
constexpr uint8_t PANEL_OPA = 215;     // over the wallpaper
constexpr int PANEL_PAD_TOP = 26;      // panel top to the first row's 98 px icon top
constexpr int PANEL_PAD_BOTTOM = 22;   // the last name's line bottom to the panel bottom
constexpr int ROW_GAP = 16;
constexpr int ROW_H = ICON + LABEL_GAP + LABEL_LINE;
constexpr int FOLDER_ROWS = 2;
constexpr int FOLDER_PER_PAGE = FOLDER_ROWS * COLUMNS;

struct Box {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
};

inline Box centered(int cx, int cy, int size)
{
    return {cx - size / 2, cy - size / 2, size, size};
}

// The 98 px icon box of the tile at place i (0 based on its page) of count tiles on that page, in rows of three
// from the first icon top at top, each row centered.
inline Box grid_icon(int i, int count, int top)
{
    int row = i / COLUMNS;
    int col = i % COLUMNS;
    int in_row = count - row * COLUMNS;
    if (in_row > COLUMNS) {
        in_row = COLUMNS;
    }
    // Centers 140 px apart, the row centered on the screen.
    int cx2 = SCREEN + (2 * col - (in_row - 1)) * CELL_W;  // twice the center x
    int y = top + row * (ROW_H + ROW_GAP);
    return {cx2 / 2 - ICON / 2, y, ICON, ICON};
}

inline Box home_icon(int i, int count)
{
    return grid_icon(i, count, HOME_ICON_Y);
}

inline int folder_rows(int count)
{
    int rows = (count + COLUMNS - 1) / COLUMNS;
    return (rows < 1) ? 1 : ((rows > FOLDER_ROWS) ? FOLDER_ROWS : rows);
}

inline int panel_height(int count)
{
    int rows = folder_rows(count);
    return PANEL_PAD_TOP + rows * ROW_H + (rows - 1) * ROW_GAP + PANEL_PAD_BOTTOM;
}

// The name's line, for a folder page of count apps.
inline Box title(int count)
{
    int block = TITLE_TO_PANEL + panel_height(count);
    int y = STATUS_BAR + (SCREEN - 32 - STATUS_BAR - block) / 2;
    return {0, (y < TITLE_MIN_Y) ? TITLE_MIN_Y : y, SCREEN, TITLE_LINE};
}

inline Box panel(int count)
{
    return {PANEL_X, title(count).y + TITLE_TO_PANEL, PANEL_W, panel_height(count)};
}

inline Box folder_icon(int i, int count)
{
    return grid_icon(i, count, panel(count).y + PANEL_PAD_TOP);
}

// The tile as drawn: ICON, ICON_SELECTED when highlighted, ICON_PRESSED under a finger, around the same center.
inline Box shown(const Box &icon, bool selected, bool pressed)
{
    int size = pressed ? ICON_PRESSED : (selected ? ICON_SELECTED : ICON);
    return centered(icon.x + icon.w / 2, icon.y + icon.h / 2, size);
}

inline Box ring(const Box &icon)
{
    return centered(icon.x + icon.w / 2, icon.y + icon.h / 2, RING);
}

// The name's line under the 98 px icon box (the label is centered in the cell).
inline Box label(const Box &icon)
{
    return {icon.x + icon.w / 2 - CELL_W / 2, icon.y + ICON + LABEL_GAP, CELL_W, LABEL_LINE};
}

// App k (0 to 3) inside a folder tile drawn in box tile (any size: scaled from the 98 px layout).
inline Box mini_icon(const Box &tile, int k)
{
    int size = tile.w;
    int pad = MINI_PAD * size / ICON;
    int mini = MINI * size / ICON;
    int gap = size - 2 * pad - 2 * mini;
    int col = k % 2;
    int row = k / 2;
    return {tile.x + pad + col * (mini + gap), tile.y + pad + row * (mini + gap), mini, mini};
}

inline int tile_radius(const Box &tile)
{
    return TILE_RADIUS * tile.w / ICON;
}

// LVGL's image scale (256 is 1:1) that draws a src px square image at size px.
inline int scale_for(int size, int src)
{
    return (size * 256 + src / 2) / src;
}

} // namespace launcher_layout
