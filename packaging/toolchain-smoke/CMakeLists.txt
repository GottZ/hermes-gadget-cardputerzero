# Toolchain smoke test, not part of the app: the SDK's portable core plus every
# system library the CardputerZero port is planned to link (PulseAudio simple
# API, ALSA, Opus, OpenSSL, zlib), cross-built with
# cmake/toolchains/aarch64-linux-gnu.cmake. tools/build-arm64.sh --smoke builds
# it and packages it through the same .deb pipeline into build/arm64-smoke/
# (never out/), so the toolchain, dpkg-shlibdeps, the package layout and the
# store checks can be exercised before the app itself links.
cmake_minimum_required(VERSION 3.16)
project(cz_toolchain_smoke LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(HG_SDK_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/hermes-gadget-sdk)
add_subdirectory(${HG_SDK_DIR}/firmware/core ${CMAKE_BINARY_DIR}/hg_core)

find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(CZ_PULSE REQUIRED IMPORTED_TARGET libpulse-simple)
pkg_check_modules(CZ_ALSA REQUIRED IMPORTED_TARGET alsa)
pkg_check_modules(CZ_OPUS REQUIRED IMPORTED_TARGET opus)
pkg_check_modules(CZ_SSL REQUIRED IMPORTED_TARGET openssl)
pkg_check_modules(CZ_ZLIB REQUIRED IMPORTED_TARGET zlib)

# Same name as the app's binary so the packaging pipeline runs unchanged.
add_executable(hermes-gadget-cz main.cpp)
target_link_libraries(hermes-gadget-cz PRIVATE hg_core
  PkgConfig::CZ_PULSE PkgConfig::CZ_ALSA PkgConfig::CZ_OPUS PkgConfig::CZ_SSL PkgConfig::CZ_ZLIB
  Threads::Threads)
install(TARGETS hermes-gadget-cz RUNTIME DESTINATION bin)
