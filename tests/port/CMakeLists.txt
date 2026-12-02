add_executable(cz_port_tests ${CZ_CHECK_DIR}/main.cpp test_port.cpp test_setup.cpp test_rename.cpp test_esc.cpp test_strings.cpp
  test_font_choice.cpp test_hint.cpp test_profiles.cpp test_update.cpp)
target_include_directories(cz_port_tests PRIVATE ${CZ_CHECK_DIR} ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(cz_port_tests PRIVATE cz_port cz_audio hg_core)
target_compile_definitions(cz_port_tests PRIVATE CZ_TEST_DIR="${CMAKE_CURRENT_BINARY_DIR}/scratch"
  CZ_GOLDEN_DIR="${CMAKE_SOURCE_DIR}/tests/golden")
file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/scratch)
add_test(NAME cz_port_tests COMMAND cz_port_tests)

# The wide build (the 12x12 font, 13 px lines): what differs there. Chinese and Japanese
# exist only in it, and the port's own screens have a second set of numbers.
add_executable(cz_port_tests_wide ${CZ_CHECK_DIR}/main.cpp test_strings.cpp test_font_choice.cpp test_wide.cpp)
target_include_directories(cz_port_tests_wide PRIVATE ${CZ_CHECK_DIR} ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(cz_port_tests_wide PRIVATE cz_port_wide cz_audio_wide hg_core_wide)
target_compile_definitions(cz_port_tests_wide PRIVATE CZ_TEST_DIR="${CMAKE_CURRENT_BINARY_DIR}/scratch"
  CZ_GOLDEN_DIR="${CMAKE_SOURCE_DIR}/tests/golden")
add_test(NAME cz_port_tests_wide COMMAND cz_port_tests_wide)
