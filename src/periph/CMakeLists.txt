# Peripheral drivers of the CardputerZero port: battery, backlight, IMU,
# headphone jack, system sensors, infrared and the camera. Plain Linux
# interfaces only (sysfs, evdev, LIRC, child processes); no extra libraries.
add_library(cz_periph${CZ_V} STATIC
  common.cpp
  subprocess.cpp
  sysfs_power.cpp
  backlight.cpp
  imu.cpp
  headphone.cpp
  system_sensors.cpp
  ir_codec.cpp
  lirc_io.cpp
  ir_service.cpp
  yuv.cpp
  rpicam_camera.cpp
)
# Headers are included as "periph/<name>.hpp".
target_include_directories(cz_periph${CZ_V} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
find_package(Threads REQUIRED)
target_link_libraries(cz_periph${CZ_V} PUBLIC ${CZ_CORE} Threads::Threads)
target_compile_features(cz_periph${CZ_V} PUBLIC cxx_std_17)
if(NOT MSVC)
  target_compile_options(cz_periph${CZ_V} PRIVATE -Wall -Wextra)
endif()
