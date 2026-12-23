# CMake toolchain for Kestrel's build service (tools/debian): kcc/kc++ for
# wasm32-wasip1-threads, libraries from build/debian/sysroot.
get_filename_component(K "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)

set(CMAKE_SYSTEM_NAME WASI)
set(CMAKE_SYSTEM_VERSION 1)
set(CMAKE_SYSTEM_PROCESSOR wasm32)
set(CMAKE_C_COMPILER "${K}/tools/debian/kcc")
set(CMAKE_CXX_COMPILER "${K}/tools/debian/kc++")
set(CMAKE_C_COMPILER_TARGET wasm32-wasip1-threads)
set(CMAKE_CXX_COMPILER_TARGET wasm32-wasip1-threads)
set(CMAKE_AR llvm-ar-21 CACHE FILEPATH "")
set(CMAKE_RANLIB llvm-ranlib-21 CACHE FILEPATH "")
set(CMAKE_FIND_ROOT_PATH "${K}/build/debian/sysroot")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_PROJECT_INCLUDE "${CMAKE_CURRENT_LIST_DIR}/unix.cmake")
# threads are in libc (FindThreads would otherwise "find" -lpthreads: test
# programs are compiled, not linked)
set(CMAKE_HAVE_LIBC_PTHREAD 1 CACHE INTERNAL "")
