idf_component_register(
    SRCS "battery.cpp"
    INCLUDE_DIRS "."
    REQUIRES esp_driver_i2c freertos log waveshare__esp32_s3_touch_amoled_2_16)
