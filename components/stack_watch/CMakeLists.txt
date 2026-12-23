idf_component_register(
    SRCS "stack_watch.cpp"
    INCLUDE_DIRS "."
    REQUIRES freertos log lvgl__lvgl)
