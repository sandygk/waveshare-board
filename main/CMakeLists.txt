idf_component_register(
    SRCS "main.cpp" "board_sleep.cpp" "close_on_home.cpp" "home_bar.cpp" "launcher_folders.cpp" "lcd_flush.cpp" "lcd_io.cpp" "screen_strip.cpp" "sd_card.cpp" "usb_upload.cpp"
    INCLUDE_DIRS "."
    EMBED_FILES "assets/night_ridge.jpg")

target_compile_options(${COMPONENT_LIB} PUBLIC -Wno-missing-field-initializers)

# The board's time zone and name: board.local (in the board profile, else next to the repo) is read into a header in
# the build folder only.
include("${CMAKE_SOURCE_DIR}/cmake/board_local.cmake")
board_local_generate_header("${CMAKE_BINARY_DIR}/generated_board")
target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_BINARY_DIR}/generated_board")

# The display's panel IO, set up at the link (lcd_io.cpp): the color done callback goes through a trampoline that
# notes when each transfer ended, and a transfer of the display's SPI device that the driver flagged as failed comes
# back to esp_lcd as done (counted), so esp_lcd never waits forever for it. Its pixel clock and LVGL's draw strip
# height are set there too (display_tuning.hpp).
target_link_libraries(${COMPONENT_LIB} INTERFACE
    "-Wl,--wrap=esp_lcd_new_panel_io_spi"
    "-Wl,--wrap=esp_lcd_panel_io_register_event_callbacks"
    "-Wl,--wrap=spi_bus_add_device"
    "-Wl,--wrap=spi_device_get_trans_result"
    "-Wl,--wrap=esp_lv_adapter_register_display"
    "-Wl,-u,__wrap_esp_lcd_new_panel_io_spi"
    "-Wl,-u,__wrap_esp_lcd_panel_io_register_event_callbacks"
    "-Wl,-u,__wrap_spi_bus_add_device"
    "-Wl,-u,__wrap_spi_device_get_trans_result"
    "-Wl,-u,__wrap_esp_lv_adapter_register_display")

# Function to get component library
function(get_component_library component_name output_var)
    # Get the exact component name
    idf_build_get_property(build_components BUILD_COMPONENTS)
    set(TARGET_COMPONENT "")
    foreach(COMPONENT ${build_components})
        if(COMPONENT MATCHES "${component_name}" OR COMPONENT MATCHES "espressif__${component_name}")
            set(TARGET_COMPONENT ${COMPONENT})
            break()
        endif()
    endforeach()

    # Get the component library
    if(TARGET_COMPONENT STREQUAL "")
        message(FATAL_ERROR "Component '${component_name}' not found.")
    else()
        idf_component_get_property(COMPONENT_LIB ${TARGET_COMPONENT} COMPONENT_LIB)
        set(${output_var} ${COMPONENT_LIB} PARENT_SCOPE)
    endif()
endfunction()

get_component_library("lvgl" LVGL_LIB)
target_compile_options(
    ${LVGL_LIB}
    PUBLIC
        "-Wno-attributes"
)
