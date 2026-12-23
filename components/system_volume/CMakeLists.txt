idf_component_register(
    SRCS "system_volume.cpp"
    INCLUDE_DIRS "."
    REQUIRES settings_store espressif__esp_codec_dev esp_driver_gpio log waveshare__esp32_s3_touch_amoled_2_16)
