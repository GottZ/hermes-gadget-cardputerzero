# The CardputerZero port proper: display, keyboard, overlay, storage, system,
# network watch, control socket. Drivers for audio, the WebSocket and the
# peripherals live in their own libraries (src/audio, src/net, src/periph).
find_package(ZLIB REQUIRED)
add_library(cz_port STATIC
  linux_system.cpp
  file_storage.cpp
  png.cpp
  display.cpp
  overlay.cpp
  evdev.cpp
  keys.cpp
  control.cpp
  network.cpp
  config.cpp
  updater.cpp
  setup.cpp
)
target_include_directories(cz_port PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(cz_port PUBLIC hg_core Threads::Threads ZLIB::ZLIB)
target_compile_options(cz_port PRIVATE -Wall -Wextra)
