# Writes camera_config.h to OUT the way the Cameras app's build does, from -DBOARD_LOCAL_FILE (a file that does not
# exist gives the built in order). The host tests build cam_view.hpp against it.
#   cmake -DCMAKE_DIR=<repo>/cmake -DOUT=<dir> -DBOARD_LOCAL_FILE=<file> -P camera_config_gen.cmake
include("${CMAKE_DIR}/board_local.cmake")
board_local_generate_camera_header("${OUT}")
