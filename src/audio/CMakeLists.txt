# Audio layer: microphone and speaker over ALSA or PulseAudio/PipeWire, the
# Opus decoder for reply audio, and WAV file stand-ins for headless runs.
# Consumers include "audio/<header>.hpp"; CZ_AUDIO_HAVE_{ALSA,PULSE,OPUS} say
# which backends are built.
add_library(cz_audio${CZ_V} STATIC
  pcm_util.cpp
  agc.cpp
  playback_engine.cpp
  capture_engine.cpp
  wav_io.cpp
  wav_file_audio.cpp
  system_volume.cpp
)
target_include_directories(cz_audio${CZ_V}
  PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..
  PRIVATE ${HG_SDK_DIR}/firmware/drivers)  # speaker_underruns.hpp
target_link_libraries(cz_audio${CZ_V} PUBLIC cz_text${CZ_V} ${CZ_CORE} Threads::Threads)
target_compile_features(cz_audio${CZ_V} PUBLIC cxx_std_17)
target_compile_options(cz_audio${CZ_V} PRIVATE -Wall -Wextra)

if(CZ_WITH_ALSA)
  pkg_check_modules(ALSA IMPORTED_TARGET GLOBAL alsa)
  if(NOT ALSA_FOUND)
    message(FATAL_ERROR "CZ_WITH_ALSA is ON but alsa-lib (pkg-config alsa) is missing")
  endif()
  target_sources(cz_audio${CZ_V} PRIVATE alsa_audio.cpp)
  target_link_libraries(cz_audio${CZ_V} PRIVATE PkgConfig::ALSA)
  target_compile_definitions(cz_audio${CZ_V} PUBLIC CZ_AUDIO_HAVE_ALSA=1)
endif()

# PulseAudio (also PipeWire's pipewire-pulse): on by default where libpulse is found.
pkg_check_modules(PULSE QUIET IMPORTED_TARGET GLOBAL libpulse)
option(CZ_WITH_PULSE "PulseAudio/PipeWire microphone and speaker (libpulse)" ${PULSE_FOUND})
if(CZ_WITH_PULSE)
  if(NOT PULSE_FOUND)
    message(FATAL_ERROR "CZ_WITH_PULSE is ON but libpulse (pkg-config libpulse) is missing")
  endif()
  target_sources(cz_audio${CZ_V} PRIVATE pulse_audio.cpp pulse_sink_mixer.cpp)
  target_link_libraries(cz_audio${CZ_V} PRIVATE PkgConfig::PULSE)
  target_compile_definitions(cz_audio${CZ_V} PUBLIC CZ_AUDIO_HAVE_PULSE=1)
endif()

if(CZ_WITH_OPUS)
  pkg_check_modules(OPUS IMPORTED_TARGET GLOBAL opus)
  if(NOT OPUS_FOUND)
    message(FATAL_ERROR "CZ_WITH_OPUS is ON but libopus (pkg-config opus) is missing")
  endif()
  target_sources(cz_audio${CZ_V} PRIVATE opus_decoder.cpp)
  target_link_libraries(cz_audio${CZ_V} PRIVATE PkgConfig::OPUS)
  target_compile_definitions(cz_audio${CZ_V} PUBLIC CZ_AUDIO_HAVE_OPUS=1)
endif()
