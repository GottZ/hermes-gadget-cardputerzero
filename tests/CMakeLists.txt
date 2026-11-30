# Unit tests, one executable per layer, on the SDK's tiny harness
# (third_party/hermes-gadget-sdk/firmware/tests/check.hpp).
set(CZ_CHECK_DIR ${HG_SDK_DIR}/firmware/tests)
set(CZ_TEST_LAYERS "port;net;audio;periph" CACHE STRING "Which layers' tests to build")
foreach(layer IN LISTS CZ_TEST_LAYERS)
  if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${layer}/CMakeLists.txt)
    add_subdirectory(${layer})
  endif()
endforeach()
