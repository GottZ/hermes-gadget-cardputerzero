#!/usr/bin/env bash
# The arm64 app under qemu-aarch64, as a drop-in for the host binary in
# tests/e2e/e2e.py:  e2e.py --binary tools/qemu-app.sh --work build/e2e-qemu
#
# The app sees the e2e work directory at the same path (its config, state and
# control socket live there, so the harness on the host reaches the socket),
# and the host's loopback network, where the harness runs the hub on
# 127.0.0.1. It listens on nothing itself.
set -euo pipefail
ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
source "$ROOT/packaging/docker/image.sh"
work=${CZ_QEMU_WORK:-$ROOT/build/e2e-qemu}
mkdir -p "$work"
exec docker run "${cz_docker_run_flags[@]}" --init --network host \
  -v "$ROOT/build/arm64:/app:ro" -v "$work:$work" \
  "$CZ_IMAGE" qemu-aarch64 -L / /app/hermes-gadget-cz "$@"
