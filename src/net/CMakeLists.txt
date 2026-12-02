# Net layer: the WebSocket client transport (hg::Transport) on its own I/O thread.
# ws:// always; wss:// through OpenSSL 3 when CZ_WITH_TLS is ON.
add_library(cz_net${CZ_V} STATIC
  ws_protocol.cpp
  ws_transport.cpp
)

# Users include "ws_transport.hpp" or "net/ws_transport.hpp".
target_include_directories(cz_net${CZ_V}
  PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    # hg/hal.hpp (hg::Transport, hg::LogLevel): headers only, no link against the core.
    ${HG_CORE_INCLUDE}
  PRIVATE
    # ws_link.hpp: the portable hg::ws::Generations.
    ${HG_SDK_DIR}/firmware/drivers
)
target_compile_features(cz_net${CZ_V} PUBLIC cxx_std_17)
target_compile_definitions(cz_net${CZ_V} PRIVATE HG_CJK_FONT=${CZ_WIDE})
target_compile_options(cz_net${CZ_V} PRIVATE -Wall -Wextra)
target_link_libraries(cz_net${CZ_V} PUBLIC Threads::Threads)

if(CZ_WITH_TLS)
  find_package(OpenSSL 3.0 REQUIRED)
  target_link_libraries(cz_net${CZ_V} PRIVATE OpenSSL::SSL OpenSSL::Crypto)
  target_compile_definitions(cz_net${CZ_V} PUBLIC CZ_NET_TLS=1)
else()
  target_compile_definitions(cz_net${CZ_V} PUBLIC CZ_NET_TLS=0)
endif()
