# Included right after every project() (CMAKE_PROJECT_INCLUDE): WASI with
# the Kestrel SDK is a POSIX system, programs end in .wasm. Shared libraries: never built (BUILD_SHARED_LIBS=OFF).
set(UNIX 1)
set(CMAKE_EXECUTABLE_SUFFIX ".wasm")
# find_path/find_library look in the sysroot's /usr as on Unix
list(APPEND CMAKE_SYSTEM_PREFIX_PATH /usr)
list(APPEND CMAKE_SYSTEM_INCLUDE_PATH /usr/include)
list(APPEND CMAKE_SYSTEM_LIBRARY_PATH /usr/lib)
