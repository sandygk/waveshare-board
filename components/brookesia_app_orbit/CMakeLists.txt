set(PROJ_SRC ${CMAKE_CURRENT_LIST_DIR})

file(GLOB_RECURSE PROJ_SRCS_C ${PROJ_SRC}/*.c)
file(GLOB_RECURSE PROJ_SRCS_CPP ${PROJ_SRC}/*.cpp)
# The generated fonts in fonts/ are added below, from fonts/ or from media/orbit-duet, never both.
list(FILTER PROJ_SRCS_C EXCLUDE REGEX "/fonts/[^/]*\\.c$")

# Sandy's own assets from the original game (the Score font, the jump and death sounds) never go in git: they are
# made by tools/make_orbit_assets.py into media/orbit-duet next to the repo (the folder the videos live in, which is
# never committed) and taken from there when present. Without them the score uses the Aerials clock digits and the
# flips and bursts are silent. After adding or removing them, run idf.py reconfigure.
idf_build_get_property(ORBIT_PROJECT_DIR PROJECT_DIR)
set(ORBIT_MEDIA "${ORBIT_PROJECT_DIR}/../media/orbit-duet")
# The fonts: the Score font at three sizes and Now Medium at two. Without them every number and label falls back to
# stand in fonts, which Sandy noticed on the board, so the build stops unless that is asked for on purpose with
# -DORBIT_ALLOW_STAND_IN_FONTS=ON (idf.py -DORBIT_ALLOW_STAND_IN_FONTS=ON build).
set(ORBIT_FONT_NAMES orbit_font_score_69 orbit_font_score_21 orbit_font_score_16 orbit_font_label_medium_14
    orbit_font_label_medium_12)
set(ORBIT_JUMP "${ORBIT_MEDIA}/jump.oda")
set(ORBIT_DEATH "${ORBIT_MEDIA}/death.oda")
# The fonts are looked for in this component's fonts/ folder first (they are in the repo), then in media/orbit-duet.
set(ORBIT_FONTS_MISSING "")
set(ORBIT_FONT_DIR "")
foreach(dir "${PROJ_SRC}/fonts" "${ORBIT_MEDIA}")
    set(ORBIT_DIR_MISSING "")
    foreach(name ${ORBIT_FONT_NAMES})
        if(NOT EXISTS "${dir}/${name}.c")
            list(APPEND ORBIT_DIR_MISSING "${name}.c")
        endif()
    endforeach()
    if(NOT ORBIT_DIR_MISSING)
        set(ORBIT_FONT_DIR "${dir}")
        break()
    endif()
    set(ORBIT_FONTS_MISSING ${ORBIT_DIR_MISSING})
endforeach()
if(ORBIT_FONT_DIR)
    set(ORBIT_FONTS_MISSING "")
endif()
set(ORBIT_HAVE_SCORE_FONT 0)
if(ORBIT_FONTS_MISSING)
    # IDF's first pass over the components (CMAKE_BUILD_EARLY_EXPANSION) only collects REQUIRES and does not see
    # -DORBIT_ALLOW_STAND_IN_FONTS, so the fonts are checked in the real configure only.
    if(CMAKE_BUILD_EARLY_EXPANSION)
    elseif(ORBIT_ALLOW_STAND_IN_FONTS)
        message(WARNING "Orbit Duet: ${ORBIT_FONTS_MISSING} missing from ${ORBIT_MEDIA}: the score and labels use "
                        "STAND IN fonts (ORBIT_ALLOW_STAND_IN_FONTS). Run tools/make_orbit_assets.py.")
    else()
        message(FATAL_ERROR "Orbit Duet: ${ORBIT_FONTS_MISSING} missing from fonts/ and from ${ORBIT_MEDIA}. Run "
                            "tools/make_orbit_assets.py (or build with -DORBIT_ALLOW_STAND_IN_FONTS=ON for stand in "
                            "fonts on purpose).")
    endif()
else()
    foreach(name ${ORBIT_FONT_NAMES})
        list(APPEND PROJ_SRCS_C "${ORBIT_FONT_DIR}/${name}.c")
    endforeach()
    set(ORBIT_HAVE_SCORE_FONT 1)
endif()
set(ORBIT_HAVE_SFX 0)
if(EXISTS ${ORBIT_JUMP} AND EXISTS ${ORBIT_DEATH})
    set(ORBIT_HAVE_SFX 1)
else()
    message(WARNING "Orbit Duet: jump.oda or death.oda missing from ${ORBIT_MEDIA}: flips and bursts are silent. "
                    "Run tools/make_orbit_assets.py.")
endif()
message(STATUS "Orbit Duet: Score and Now Medium fonts ${ORBIT_HAVE_SCORE_FONT}, sound effects ${ORBIT_HAVE_SFX} (from ${ORBIT_MEDIA})")

idf_component_register(
    SRCS  ${PROJ_SRCS_C} ${PROJ_SRCS_CPP}
    INCLUDE_DIRS ${PROJ_SRC}
    REQUIRES brookesia_app_aerials brookesia_app_video control_panel orientation screen_idle system_volume settings_store fatfs esp_timer esp_driver_gpio esp_driver_i2s
    WHOLE_ARCHIVE
)

target_compile_definitions(${COMPONENT_LIB} PRIVATE ORBIT_HAVE_SCORE_FONT=${ORBIT_HAVE_SCORE_FONT}
                           ORBIT_HAVE_SFX=${ORBIT_HAVE_SFX})
if(ORBIT_HAVE_SFX)
    target_add_binary_data(${COMPONENT_LIB} ${ORBIT_JUMP} BINARY)
    target_add_binary_data(${COMPONENT_LIB} ${ORBIT_DEATH} BINARY)
endif()

set_source_files_properties(
    ${PROJ_SRCS_CPP}
    PROPERTIES
        COMPILE_FLAGS "-Wno-missing-field-initializers"
)
