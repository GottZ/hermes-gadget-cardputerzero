# The port's own text in each language (strings.hpp). Its own library because both the
# port's screens (src/port) and the volume notice (src/audio) say something.
add_library(cz_text${CZ_V} STATIC
  strings.cpp
  strings_de.cpp
  strings_zh.cpp
  strings_ja.cpp
)
# Headers are included as "text/strings.hpp".
target_include_directories(cz_text${CZ_V} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(cz_text${CZ_V} PUBLIC ${CZ_CORE})
target_compile_features(cz_text${CZ_V} PUBLIC cxx_std_17)
target_compile_options(cz_text${CZ_V} PRIVATE -Wall -Wextra)
