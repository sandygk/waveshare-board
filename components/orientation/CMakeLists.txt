idf_component_register(
    SRCS "orientation.cpp"
    INCLUDE_DIRS "."
    REQUIRES esp_driver_i2c esp_timer freertos log lvgl__lvgl espressif__esp_lvgl_adapter waveshare__esp32_s3_touch_amoled_2_16)
