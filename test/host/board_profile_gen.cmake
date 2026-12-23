# Runs the firmware's wifi.local, nvr.local and board.local readers (board.local twice: the board and the cameras) the way the build does and writes their headers
# to OUT. test_board_profile runs it with cmake -P from a made up repo folder, so CMAKE_SOURCE_DIR/.. is a folder of
# fake files, never the real ones next to the repo.
#   cmake -DCMAKE_DIR=<repo>/cmake -DOUT=<dir> [-DBOARD_PROFILE=<dir>] [-DWIFI_LOCAL_FILE=<file>] -P board_profile_gen.cmake
include("${CMAKE_DIR}/wifi_local.cmake")
include("${CMAKE_DIR}/nvr_local.cmake")
include("${CMAKE_DIR}/board_local.cmake")
wifi_local_generate_header("${OUT}")
nvr_local_generate_header("${OUT}")
board_local_generate_header("${OUT}")
board_local_generate_camera_header("${OUT}")
