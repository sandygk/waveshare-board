# Reads TZ= and BOARD_NAME= from board.local (in the board profile, else next to the repo: board_profile.cmake) and
# writes them to a header in the build folder only. Nothing in it is secret, but it differs by person, so it stays
# out of git like wifi.local.
#   TZ=          the POSIX time zone for the status bar and the Aerials clock (default New York, EST5EDT,...)
#   BOARD_NAME=  optional, logged once at boot
include("${CMAKE_CURRENT_LIST_DIR}/board_profile.cmake")
set(BOARD_LOCAL_FILE "" CACHE FILEPATH "Board settings (TZ=..., BOARD_NAME=...); empty: board.local in the board profile, else next to the repo")
set(BOARD_TZ_DEFAULT "EST5EDT,M3.2.0,M11.1.0")

function(board_local_escape input output_var)
    string(REPLACE "\\" "\\\\" escaped "${input}")
    string(REPLACE "\"" "\\\"" escaped "${escaped}")
    set(${output_var} "${escaped}" PARENT_SCOPE)
endfunction()

function(board_local_generate_header output_dir)
    set(board_tz "")
    set(board_name "")
    board_profile_file(board.local "${BOARD_LOCAL_FILE}" board_local_file)
    if(EXISTS "${board_local_file}")
        board_profile_watch("${board_local_file}")
        file(STRINGS "${board_local_file}" board_lines)
        foreach(line IN LISTS board_lines)
            string(REGEX REPLACE "\r$" "" line "${line}")
            if(line MATCHES "^TZ=(.*)$")
                set(board_tz "${CMAKE_MATCH_1}")
            elseif(line MATCHES "^BOARD_NAME=(.*)$")
                set(board_name "${CMAKE_MATCH_1}")
            endif()
        endforeach()
    endif()

    string(STRIP "${board_tz}" board_tz)
    string(STRIP "${board_name}" board_name)
    if(board_tz STREQUAL "")
        set(board_tz "${BOARD_TZ_DEFAULT}")
    elseif(NOT board_tz MATCHES "^[A-Za-z0-9<>+:,./_-]+$")
        message(FATAL_ERROR "Board: TZ=${board_tz} in ${board_local_file} is not a POSIX TZ string "
                            "(for example ${BOARD_TZ_DEFAULT})")
    endif()
    if(EXISTS "${board_local_file}")
        message(STATUS "Board: TZ ${board_tz}, name '${board_name}' (from ${board_local_file})")
    else()
        message(STATUS "Board: TZ ${board_tz}, no name (no ${board_local_file})")
    endif()

    board_local_escape("${board_tz}" board_tz)
    board_local_escape("${board_name}" board_name)

    set(header "#pragma once\n\n")
    string(APPEND header "#define BOARD_TZ \"${board_tz}\"\n")
    string(APPEND header "#define BOARD_NAME \"${board_name}\"\n")

    file(MAKE_DIRECTORY "${output_dir}")
    file(WRITE "${output_dir}/board_config.h.tmp" "${header}")
    configure_file("${output_dir}/board_config.h.tmp" "${output_dir}/board_config.h" COPYONLY)
    file(REMOVE "${output_dir}/board_config.h.tmp")
endfunction()
