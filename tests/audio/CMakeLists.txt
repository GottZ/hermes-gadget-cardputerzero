# Audio layer tests: no sound hardware needed. The ALSA tests point
# ALSA_CONFIG_PATH at a configuration they write into data/ (file and null
# PCMs); the engines are tested through fake devices and the WAV file stand-ins.
set(CZ_AUDIO_TEST_SOURCES
  ${CZ_CHECK_DIR}/main.cpp
  test_pcm.cpp test_agc.cpp
  test_engine.cpp
  test_wav.cpp
  test_system_volume.cpp
)
if(CZ_WITH_ALSA)
  list(APPEND CZ_AUDIO_TEST_SOURCES test_alsa.cpp)
endif()
if(CZ_WITH_OPUS)
  list(APPEND CZ_AUDIO_TEST_SOURCES test_opus.cpp)
endif()
if(CZ_WITH_PULSE)
  list(APPEND CZ_AUDIO_TEST_SOURCES test_pulse.cpp)
endif()

add_executable(cz_audio_tests ${CZ_AUDIO_TEST_SOURCES})
target_include_directories(cz_audio_tests PRIVATE ${CZ_CHECK_DIR})
target_link_libraries(cz_audio_tests PRIVATE cz_audio)
if(CZ_WITH_OPUS)
  target_link_libraries(cz_audio_tests PRIVATE PkgConfig::OPUS)  # the encoder, to make test packets
endif()
if(CZ_WITH_ALSA)
  target_link_libraries(cz_audio_tests PRIVATE PkgConfig::ALSA)  # snd_config_topdir() for the test config
endif()
target_compile_options(cz_audio_tests PRIVATE -Wall -Wextra)
set(CZ_AUDIO_TEST_DIR ${CMAKE_CURRENT_BINARY_DIR}/data)
file(MAKE_DIRECTORY ${CZ_AUDIO_TEST_DIR})
target_compile_definitions(cz_audio_tests PRIVATE CZ_AUDIO_TEST_DIR="${CZ_AUDIO_TEST_DIR}")
add_test(NAME cz_audio_tests COMMAND cz_audio_tests)
