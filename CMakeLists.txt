# For more information about build system see
# https://docs.espressif.com/projects/esp-idf/en/latest/api-guides/build-system.html
# The following five lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.5)

set(BROOKESIA_DEMO_DIR
    "${CMAKE_CURRENT_LIST_DIR}/../vendor/ESP32-S3-Touch-AMOLED-2.16/examples/esp-idf/03_esp-brookesia"
    CACHE PATH "Waveshare ESP32-S3-Touch-AMOLED-2.16 03_esp-brookesia example")
if(NOT EXISTS "${BROOKESIA_DEMO_DIR}/components/brookesia_core/CMakeLists.txt")
    message(FATAL_ERROR
        "brookesia_core not found in ${BROOKESIA_DEMO_DIR}. Clone "
        "https://github.com/waveshareteam/ESP32-S3-Touch-AMOLED-2.16 (commit e8e5d13) "
        "into ../vendor or pass -DBROOKESIA_DEMO_DIR=<path to 03_esp-brookesia>.")
endif()
set(EXTRA_COMPONENT_DIRS
    "${BROOKESIA_DEMO_DIR}/components/brookesia_core"
)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

add_compile_options(
    "$<$<AND:$<COMPILE_LANG_AND_ID:CXX,GNU>,$<VERSION_GREATER_EQUAL:$<CXX_COMPILER_VERSION>,15.0>>:-Wno-error=deprecated-variadic-comma-omission>"
)

project(waveshare_phone)
