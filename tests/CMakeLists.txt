# Unit tests, one executable per layer, on the SDK's tiny harness
# (third_party/hermes-gadget-sdk/firmware/tests/check.hpp).
set(CZ_CHECK_DIR ${HG_SDK_DIR}/firmware/tests)
set(CZ_TEST_LAYERS "port;net;audio;periph" CACHE STRING "Which layers' tests to build")
foreach(layer IN LISTS CZ_TEST_LAYERS)
  if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${layer}/CMakeLists.txt)
    add_subdirectory(${layer})
  endif()
endforeach()

# tools/make-update.py against the SDK's own writer and reader of update images
# (plugin/ota.py in the submodule): HGIMG1 byte for byte as pack_image, both formats
# read back by the plugin.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
  add_test(NAME cz_make_update
           COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tests/tools/test_make_update.py ${HG_SDK_DIR}
           WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
endif()
