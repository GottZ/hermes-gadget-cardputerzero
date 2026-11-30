# Net layer tests: protocol pieces in isolation, and WsTransport against real
# servers on 127.0.0.1 (ws_test_server.py on the project's .venv Python, plus
# scripted raw TCP servers inside the tests). TLS material is made at test time
# with `openssl req` under the build directory.
set(CZ_NET_TEST_PYTHON ${PROJECT_SOURCE_DIR}/.venv/bin/python CACHE FILEPATH
    "Python with the websockets package, for the net tests' server")
find_program(CZ_NET_TEST_OPENSSL openssl)
if(NOT CZ_NET_TEST_OPENSSL)
  set(CZ_NET_TEST_OPENSSL openssl)
endif()

add_executable(cz_net_tests
  ${CZ_CHECK_DIR}/main.cpp
  test_ws_protocol.cpp
  test_ws_transport.cpp
)
target_include_directories(cz_net_tests PRIVATE ${CZ_CHECK_DIR} ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(cz_net_tests PRIVATE cz_net Threads::Threads)
target_compile_options(cz_net_tests PRIVATE -Wall -Wextra)
target_compile_definitions(cz_net_tests PRIVATE
  CZ_NET_TEST_PYTHON="${CZ_NET_TEST_PYTHON}"
  CZ_NET_TEST_SERVER="${CMAKE_CURRENT_SOURCE_DIR}/ws_test_server.py"
  CZ_NET_TEST_OPENSSL="${CZ_NET_TEST_OPENSSL}"
  CZ_NET_TEST_DIR="${CMAKE_CURRENT_BINARY_DIR}/net-test-data"
)
add_test(NAME cz_net_tests COMMAND cz_net_tests)
set_tests_properties(cz_net_tests PROPERTIES TIMEOUT 300)
