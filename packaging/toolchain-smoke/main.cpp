// Toolchain smoke test (see CMakeLists.txt): calls into hg_core and every
// linked system library so a missing or wrong-architecture library shows up
// at link time, and prints their run-time versions under qemu-aarch64.
#include <alsa/asoundlib.h>
#include <gnu/libc-version.h>
#include <openssl/crypto.h>
#include <opus/opus.h>
#include <pulse/simple.h>
#include <pulse/version.h>
#include <zlib.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "hg/protocol.hpp"
#include "hg/qr.hpp"

int main(int argc, char** argv) {
  const bool version_only = argc > 1 && std::strcmp(argv[1], "--version") == 0;
  std::printf("hermes-gadget-cz toolchain-smoke (protocol v%d)\n", hg::proto::kVersion);
  if (version_only) return 0;

  const hg::qr::Code code = hg::qr::encode(hg::qr::payload("smoke", "test"));
  const uint8_t key[32] = {1, 2, 3};
  std::printf("hg_core: qr %dx%d, device id %s\n", code.size, code.size,
              hg::proto::device_id_for_key(key, sizeof key).c_str());
  std::printf("glibc %s, libstdc++ %d\n", gnu_get_libc_version(), __GLIBCXX__);
  std::printf("libpulse %s\n", pa_get_library_version());
  std::printf("alsa %s\n", snd_asoundlib_version());
  std::printf("opus %s\n", opus_get_version_string());
  std::printf("openssl %s\n", OpenSSL_version(OPENSSL_VERSION));
  std::printf("zlib %s\n", zlibVersion());
  return code.ok() ? 0 : 1;
}
