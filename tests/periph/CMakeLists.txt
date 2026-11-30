# Peripheral layer tests on fakes: sysfs/devfs trees under the build
# directory, a FIFO standing in for evdev, an in-memory LIRC device and a
# Python stand-in for rpicam-vid. Nothing touches real hardware.
add_executable(cz_periph_tests
  ${CZ_CHECK_DIR}/main.cpp
  test_power.cpp
  test_backlight.cpp
  test_imu.cpp
  test_headphone.cpp
  test_system.cpp
  test_ir.cpp
  test_yuv.cpp
  test_camera.cpp
)
target_include_directories(cz_periph_tests PRIVATE ${CZ_CHECK_DIR} ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(cz_periph_tests PRIVATE cz_periph hg_core)
if(NOT MSVC)
  target_compile_options(cz_periph_tests PRIVATE -Wall -Wextra)
endif()

# The rpicam stand-in runs with the system Python in isolated mode.
find_program(CZ_PERIPH_PYTHON NAMES python3 PATHS /usr/bin NO_DEFAULT_PATH)
if(NOT CZ_PERIPH_PYTHON)
  find_program(CZ_PERIPH_PYTHON NAMES python3)
endif()
if(NOT CZ_PERIPH_PYTHON)
  message(FATAL_ERROR "cz_periph_tests need python3 for the rpicam stand-in")
endif()
configure_file(fake_rpicam.py.in ${CMAKE_CURRENT_BINARY_DIR}/fake_rpicam @ONLY)

target_compile_definitions(cz_periph_tests PRIVATE
  CZ_PERIPH_SCRATCH="${CMAKE_CURRENT_BINARY_DIR}/scratch"
  CZ_PERIPH_FAKE_RPICAM="${CMAKE_CURRENT_BINARY_DIR}/fake_rpicam")
add_test(NAME cz_periph_tests COMMAND cz_periph_tests)
