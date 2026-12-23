// Just enough of LVGL's font and image types to build the Timer's generated font file (and LVGL's Montserrat 20 and
// Brookesia's battery images) for the Mac.
#pragma once
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LV_ATTRIBUTE_LARGE_CONST
#define LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY 0
#define LV_FONT_SUBPX_NONE 0

typedef struct {
    uint32_t bitmap_index;
    uint32_t adv_w;
    uint16_t box_w;
    uint16_t box_h;
    int16_t ofs_x;
    int16_t ofs_y;
} lv_font_fmt_txt_glyph_dsc_t;

typedef struct {
    uint32_t range_start;
    uint16_t range_length;
    uint16_t glyph_id_start;
    const void *unicode_list;
    const void *glyph_id_ofs_list;
    uint16_t list_length;
    int type;
} lv_font_fmt_txt_cmap_t;

typedef struct {
    const uint8_t *glyph_bitmap;
    const lv_font_fmt_txt_glyph_dsc_t *glyph_dsc;
    const lv_font_fmt_txt_cmap_t *cmaps;
    const void *kern_dsc;
    uint16_t kern_scale;
    uint16_t cmap_num;
    uint16_t bpp;
    uint16_t kern_classes;
    uint16_t bitmap_format;
} lv_font_fmt_txt_dsc_t;

typedef struct lv_font_t {
    void *get_glyph_dsc;
    void *get_glyph_bitmap;
    int32_t line_height;
    int32_t base_line;
    int subpx;
    int8_t underline_position;
    int8_t underline_thickness;
    const void *dsc;
    const struct lv_font_t *fallback;
    void *user_data;
} lv_font_t;

// LVGL's own Montserrat 20 (the status bar's font, test_control_panel) also needs its kerning classes.
#define LV_FONT_FMT_TXT_CMAP_SPARSE_TINY 2
#define LV_VERSION_CHECK(x, y, z) 0

typedef struct {
    const int8_t *class_pair_values;
    const uint8_t *left_class_mapping;
    const uint8_t *right_class_mapping;
    uint8_t left_class_cnt;
    uint8_t right_class_cnt;
} lv_font_fmt_txt_kern_classes_t;

// Brookesia's status bar images (ARGB8888 arrays, test_control_panel).
#define LV_IMAGE_HEADER_MAGIC 0x19
#define LV_COLOR_FORMAT_ARGB8888 0x10

typedef struct {
    uint32_t magic;
    uint32_t cf;
    uint32_t flags;
    uint32_t w;
    uint32_t h;
    uint32_t stride;
} lv_image_header_t;

typedef struct {
    lv_image_header_t header;
    uint32_t data_size;
    const uint8_t *data;
} lv_image_dsc_t;

#define lv_font_get_glyph_dsc_fmt_txt ((void *)0)
#define lv_font_get_bitmap_fmt_txt ((void *)0)

#ifdef __cplusplus
}
#endif
