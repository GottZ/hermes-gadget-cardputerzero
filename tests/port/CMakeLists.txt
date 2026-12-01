add_executable(cz_port_tests ${CZ_CHECK_DIR}/main.cpp test_port.cpp test_setup.cpp test_rename.cpp test_esc.cpp)
target_include_directories(cz_port_tests PRIVATE ${CZ_CHECK_DIR} ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(cz_port_tests PRIVATE cz_port cz_audio hg_core)
target_compile_definitions(cz_port_tests PRIVATE CZ_TEST_DIR="${CMAKE_CURRENT_BINARY_DIR}/scratch"
  CZ_GOLDEN_DIR="${CMAKE_SOURCE_DIR}/tests/golden")
file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/scratch)
add_test(NAME cz_port_tests COMMAND cz_port_tests)
