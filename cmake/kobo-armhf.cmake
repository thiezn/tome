# CMake toolchain file for Kobo Libra Colour (MediaTek MT8113, ARMv7hf Linux)
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR arm)

set(TOME_TARGET_KOBO ON CACHE BOOL "Build Kobo Libra Colour HAL" FORCE)
set(TOME_BUILD_SIMULATOR OFF CACHE BOOL "Disable SDL2 simulator for target" FORCE)
set(TOME_USE_MUPDF OFF CACHE BOOL "Use lightweight built-in PDF backend (Debian armhf libmupdf.a omits transitive pc deps)" FORCE)
set(TOME_BUILD_TESTS OFF CACHE BOOL "Disable host unit tests when cross-compiling" FORCE)

set(CMAKE_C_COMPILER arm-linux-gnueabihf-gcc)
set(CMAKE_CXX_COMPILER arm-linux-gnueabihf-g++)

set(CMAKE_C_FLAGS_INIT "-march=armv7-a -mfpu=neon -mfloat-abi=hard")
set(CMAKE_CXX_FLAGS_INIT "-march=armv7-a -mfpu=neon -mfloat-abi=hard")

set(CMAKE_FIND_ROOT_PATH /usr/arm-linux-gnueabihf)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

set(ENV{PKG_CONFIG_DIR} "")
set(ENV{PKG_CONFIG_LIBDIR} "/usr/lib/arm-linux-gnueabihf/pkgconfig:/usr/share/pkgconfig")
set(ENV{PKG_CONFIG_SYSROOT_DIR} "")
