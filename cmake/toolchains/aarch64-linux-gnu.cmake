# CMake toolchain for the CardputerZero: Debian 13 (trixie) arm64, built on a
# Debian trixie amd64 host with crossbuild-essential-arm64 (GCC 14) and the
# target libraries installed as arm64 multiarch packages
# (packaging/docker/Dockerfile.cross, used by tools/build-arm64.sh).
#
#   cmake -S . -B build/arm64 -G Ninja \
#     -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/aarch64-linux-gnu.cmake
#
# Debian multiarch has no separate sysroot: arm64 headers and libraries sit in
# /usr/include/aarch64-linux-gnu and /usr/lib/aarch64-linux-gnu next to the
# build machine's, and the cross compiler's own runtime is in
# /usr/aarch64-linux-gnu. Both are search roots below; CMake adds the
# lib/aarch64-linux-gnu subdirectory itself because CMAKE_LIBRARY_ARCHITECTURE
# is set, so the amd64 directories (lib/x86_64-linux-gnu) are never searched.
# A wrong-architecture library would fail loudly at link time anyway.

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

set(CZ_TARGET_TRIPLE aarch64-linux-gnu)
set(CMAKE_C_COMPILER ${CZ_TARGET_TRIPLE}-gcc)
set(CMAKE_CXX_COMPILER ${CZ_TARGET_TRIPLE}-g++)
set(CMAKE_LIBRARY_ARCHITECTURE ${CZ_TARGET_TRIPLE})

# The CardputerZero's Compute Module 0 is a quad Cortex-A53. Tuning only: the
# instruction set stays the armv8-a baseline every Debian arm64 binary uses.
set(CMAKE_C_FLAGS_INIT "-mtune=cortex-a53")
set(CMAKE_CXX_FLAGS_INIT "-mtune=cortex-a53")

set(CMAKE_FIND_ROOT_PATH /usr/${CZ_TARGET_TRIPLE} /)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)   # build tools run on the host
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# pkg-config: only the arm64 .pc files (plus the architecture-independent
# ones). PKG_CONFIG_PATH from the caller's environment would let host .pc
# files in, so it is cleared. No sysroot prefix: multiarch paths are real.
set(ENV{PKG_CONFIG_LIBDIR} "/usr/lib/${CZ_TARGET_TRIPLE}/pkgconfig:/usr/share/pkgconfig")
set(ENV{PKG_CONFIG_PATH} "")
unset(ENV{PKG_CONFIG_SYSROOT_DIR})
