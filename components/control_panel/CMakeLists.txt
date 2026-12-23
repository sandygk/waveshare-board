idf_component_register(
    SRCS "control_panel.cpp"
    INCLUDE_DIRS "."
    REQUIRES screen_idle display_brightness system_volume orientation battery brookesia_core lvgl__lvgl espressif__esp_lvgl_adapter
             waveshare__esp32_s3_touch_amoled_2_16 log heap)
