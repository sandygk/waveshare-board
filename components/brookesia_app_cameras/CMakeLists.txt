set(PROJ_SRC ${CMAKE_CURRENT_LIST_DIR})

file(GLOB_RECURSE PROJ_SRCS_C ${PROJ_SRC}/*.c)
file(GLOB_RECURSE PROJ_SRCS_CPP ${PROJ_SRC}/*.cpp)

idf_component_register(
    SRCS ${PROJ_SRCS_C} ${PROJ_SRCS_CPP}
    INCLUDE_DIRS ${PROJ_SRC}
    REQUIRES brookesia_app_video brookesia_app_aerials control_panel display_brightness screen_idle lwip esp_netif esp_timer esp_driver_gpio esp_lcd
             espressif__esp_lcd_touch espressif__esp_lvgl_adapter waveshare__esp32_s3_touch_amoled_2_16
    WHOLE_ARCHIVE
)

# The NVR login: nvr.local next to the repo is read into a header in the build folder only (never printed).
include("${CMAKE_SOURCE_DIR}/cmake/nvr_local.cmake")
nvr_local_generate_header("${CMAKE_BINARY_DIR}/generated_nvr")
target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_BINARY_DIR}/generated_nvr")

# The camera order and hidden channels: CAMERA_ORDER= and CAMERA_HIDE= in board.local, into a header in the build
# folder only (cmake/board_local.cmake; with neither key, the built in order).
include("${CMAKE_SOURCE_DIR}/cmake/board_local.cmake")
board_local_generate_camera_header("${CMAKE_BINARY_DIR}/generated_cameras")
target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_BINARY_DIR}/generated_cameras")

set_source_files_properties(
    ${PROJ_SRCS_CPP}
    PROPERTIES
        COMPILE_FLAGS "-Wno-missing-field-initializers"
)
