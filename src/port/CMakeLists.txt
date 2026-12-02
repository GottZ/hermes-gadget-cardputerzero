# The CardputerZero port proper: display, keyboard, overlay, storage, system,
# network watch, control socket. Drivers for audio, the WebSocket and the
# peripherals live in their own libraries (src/audio, src/net, src/periph).
find_package(ZLIB REQUIRED)
add_library(cz_port${CZ_V} STATIC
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
  font_choice.cpp
  updater.cpp
  setup.cpp
)
target_include_directories(cz_port${CZ_V} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(cz_port${CZ_V} PUBLIC cz_text${CZ_V} ${CZ_CORE} Threads::Threads ZLIB::ZLIB)
target_compile_options(cz_port${CZ_V} PRIVATE -Wall -Wextra)
