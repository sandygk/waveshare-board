idf_component_register(
    SRCS "wifi_station.cpp"
    INCLUDE_DIRS "."
    REQUIRES esp_wifi esp_netif esp_event nvs_flash freertos log heap)

# The built in network: wifi.local is read into a header in the build folder only (never printed).
include("${CMAKE_SOURCE_DIR}/cmake/wifi_local.cmake")
wifi_local_generate_header("${CMAKE_BINARY_DIR}/generated")
target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_BINARY_DIR}/generated")
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-missing-field-initializers)
