# CMake toolchain for the build service's native mode (tools/debian/ndeb.py,
# KST-88): kestrel-cc, libraries from build/debian-native/sysroot; the
# system is the wasm build's (WASI, a Unix: unix.cmake).
get_filename_component(K "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
include("${K}/tools/kcc/kestrel-native.cmake")
set(CMAKE_FIND_ROOT_PATH "${K}/build/debian-native/sysroot")
set(CMAKE_PROJECT_INCLUDE "${K}/tools/debian/cmake/unix.cmake")
