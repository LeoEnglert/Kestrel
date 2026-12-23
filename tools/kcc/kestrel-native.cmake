# CMake toolchain for native Kestrel programs (kestrel-cc, KST-88): the C/C++
# compilers are tools/kcc/kcc and kc++ (gcc/g++ -> rewriter -> verified code),
# headers and libraries from build/kcc/sysroot (wasi-libc's API, x32 layout).
get_filename_component(K "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(CMAKE_SYSTEM_NAME WASI)
set(CMAKE_SYSTEM_VERSION 1)
# x86_64 by default; KESTREL_CPU=wasm32 for code that must see the target
# as the wasm build does (WebKit: the same 32-bit platform choices, no x86
# SIMD files)
if(DEFINED ENV{KESTREL_CPU})
    set(CMAKE_SYSTEM_PROCESSOR $ENV{KESTREL_CPU})
else()
    set(CMAKE_SYSTEM_PROCESSOR x86_64)
endif()
set(CMAKE_C_COMPILER "${K}/tools/kcc/kcc")
set(CMAKE_CXX_COMPILER "${K}/tools/kcc/kc++")
set(CMAKE_AR ar CACHE FILEPATH "")
set(CMAKE_RANLIB ranlib CACHE FILEPATH "")
set(CMAKE_FIND_ROOT_PATH "${K}/build/kcc/sysroot")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_HAVE_LIBC_PTHREAD 1 CACHE INTERNAL "")
set(CMAKE_PROJECT_INCLUDE "${K}/tools/debian/cmake/unix.cmake") # WASI counts as Unix
