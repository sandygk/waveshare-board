set(PROJ_SRC ${CMAKE_CURRENT_LIST_DIR})

file(GLOB_RECURSE PROJ_SRCS_C ${PROJ_SRC}/*.c)
file(GLOB_RECURSE PROJ_SRCS_CPP ${PROJ_SRC}/*.cpp)

# The launcher icon: the one with Sandy's felt when it was made here (tools/make_poker_icon.py --felt, kept out of
# git until the picture may go in the repo), else the committed icon with the plain table.
set(POKER_ICON_FELT ${PROJ_SRC}/assets/poker_icon_felt_112.c)
if(EXISTS ${POKER_ICON_FELT})
    list(REMOVE_ITEM PROJ_SRCS_C ${PROJ_SRC}/assets/poker_icon_plain_112.c)
    message(STATUS "Poker: launcher icon with the felt (assets/poker_icon_felt_112.c)")
else()
    message(STATUS "Poker: launcher icon with the plain table (no assets/poker_icon_felt_112.c)")
endif()

idf_component_register(
    SRCS  ${PROJ_SRCS_C} ${PROJ_SRCS_CPP}
    INCLUDE_DIRS ${PROJ_SRC}
    REQUIRES brookesia_app_video brookesia_app_aerials control_panel espressif__esp_lvgl_adapter orientation screen_idle settings_store stack_watch fatfs esp_timer esp_driver_gpio
    WHOLE_ARCHIVE
)

set_source_files_properties(
    ${PROJ_SRCS_CPP}
    PROPERTIES
        COMPILE_FLAGS "-Wno-missing-field-initializers"
)
