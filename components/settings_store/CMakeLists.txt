idf_component_register(
    SRCS "settings_store.cpp"
    INCLUDE_DIRS "."
    REQUIRES nvs_flash esp_timer log)
