idf_component_register(
    SRCS "screen_idle.cpp"
    INCLUDE_DIRS "."
    REQUIRES display_brightness system_volume esp_driver_gpio log lvgl__lvgl espressif__esp_lvgl_adapter waveshare__esp32_s3_touch_amoled_2_16)
