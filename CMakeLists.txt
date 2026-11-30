# Hermes Gadget for the M5Stack CardputerZero: a native Linux port of the
# Hermes Gadget SDK's portable device core (third_party/hermes-gadget-sdk,
# pinned as a git submodule). The core is used unchanged; everything under
# src/ is the CardputerZero port (HAL drivers, input, packaging glue).
cmake_minimum_required(VERSION 3.16)
project(hermes_gadget_cardputerzero VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(CZ_BUILD_TESTS "Build the port's unit tests" ON)
option(CZ_WITH_ALSA "ALSA microphone and speaker" ON)
option(CZ_WITH_OPUS "Opus decoding of reply audio (libopus)" ON)
option(CZ_WITH_TLS "wss:// through OpenSSL" ON)

set(HG_SDK_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/hermes-gadget-sdk CACHE PATH "Hermes Gadget SDK checkout")
if(NOT EXISTS ${HG_SDK_DIR}/firmware/core/CMakeLists.txt)
  message(FATAL_ERROR "The Hermes Gadget SDK is missing: run `git submodule update --init`")
endif()

# The SDK's portable core, unchanged (static library hg_core).
add_subdirectory(${HG_SDK_DIR}/firmware/core ${CMAKE_BINARY_DIR}/hg_core)

find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)

set(CZ_VERSION_OVERRIDE "" CACHE STRING "Report this version instead of the project's (update tests)")
set(CZ_VERSION ${PROJECT_VERSION})
if(CZ_VERSION_OVERRIDE)
  set(CZ_VERSION ${CZ_VERSION_OVERRIDE})
endif()
set(CZ_BOARD "cardputer-zero")

add_subdirectory(src/net)
add_subdirectory(src/audio)
add_subdirectory(src/periph)
add_subdirectory(src/port)

add_executable(hermes-gadget-cz src/main.cpp src/drivers.cpp src/setup_probe.cpp)
target_include_directories(hermes-gadget-cz PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(hermes-gadget-cz PRIVATE cz_port cz_net cz_audio cz_periph hg_core Threads::Threads)
target_compile_options(hermes-gadget-cz PRIVATE -Wall -Wextra)
target_compile_definitions(hermes-gadget-cz PRIVATE CZ_VERSION="${CZ_VERSION}" CZ_BOARD="${CZ_BOARD}")
install(TARGETS hermes-gadget-cz RUNTIME DESTINATION bin)

if(CZ_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
