idf_component_register(
    SRCS "lvgl_psram_heap.c"
    REQUIRES heap lvgl__lvgl
    WHOLE_ARCHIVE)
