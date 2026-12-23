# A board profile is one folder outside git with one board's wifi.local, nvr.local and board.local
# (profiles.example/ shows what goes in each). Build with -DBOARD_PROFILE=<dir> to read that folder's files.
# Without a profile the build reads the files next to the repo (../wifi.local, ../nvr.local, ../board.local).
# An explicit -DWIFI_LOCAL_FILE, -DNVR_LOCAL_FILE or -DBOARD_LOCAL_FILE still wins over both.
include_guard(GLOBAL)

set(BOARD_PROFILE "" CACHE PATH "Folder with this board's wifi.local, nvr.local and board.local (empty: the files next to the repo)")

if(NOT BOARD_PROFILE STREQUAL "")
    if(NOT IS_DIRECTORY "${BOARD_PROFILE}")
        message(FATAL_ERROR "Board profile: ${BOARD_PROFILE} is not a folder (-DBOARD_PROFILE=<dir>)")
    endif()
    message(STATUS "Board profile: ${BOARD_PROFILE}")
else()
    message(STATUS "Board profile: none, the files next to the repo (${CMAKE_SOURCE_DIR}/..)")
endif()

# Sets out_var to the file to read for <name> (wifi.local, nvr.local or board.local): the explicit path when one was
# given, else the profile's file, else the one next to the repo. An explicit path equal to the one next to the repo
# counts as not given, so a build folder made before profiles (which cached that path) still follows a new profile.
function(board_profile_file name explicit out_var)
    set(next_to_repo "${CMAKE_SOURCE_DIR}/../${name}")
    set(chosen "${next_to_repo}")
    set(explicit_given FALSE)
    if(NOT "${explicit}" STREQUAL "")
        cmake_path(NORMAL_PATH explicit OUTPUT_VARIABLE explicit_normal)
        cmake_path(NORMAL_PATH next_to_repo OUTPUT_VARIABLE next_to_repo_normal)
        if(NOT explicit_normal STREQUAL next_to_repo_normal)
            set(explicit_given TRUE)
        endif()
    endif()
    if(explicit_given)
        set(chosen "${explicit}")
    elseif(NOT BOARD_PROFILE STREQUAL "")
        set(chosen "${BOARD_PROFILE}/${name}")
    endif()
    set(${out_var} "${chosen}" PARENT_SCOPE)
endfunction()

# Rebuild when the file changes (not in cmake -P, which the host tests use).
function(board_profile_watch file)
    if(NOT CMAKE_SCRIPT_MODE_FILE)
        set_property(DIRECTORY "${CMAKE_SOURCE_DIR}" APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${file}")
    endif()
endfunction()
