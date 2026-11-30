# Unit tests, one executable per layer, on the SDK's tiny harness
# (third_party/hermes-gadget-sdk/firmware/tests/check.hpp).
set(CZ_CHECK_DIR ${HG_SDK_DIR}/firmware/tests)
foreach(layer port net audio periph)
  if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${layer}/CMakeLists.txt)
    add_subdirectory(${layer})
  endif()
endforeach()
