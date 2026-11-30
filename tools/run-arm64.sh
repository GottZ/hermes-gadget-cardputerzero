#!/usr/bin/env bash
# Runs the arm64 hermes-gadget-cz under qemu-aarch64 in the cross image, with
# the device's library versions (Debian trixie arm64 multiarch). No binfmt
# registration on the host: qemu-aarch64 is called explicitly, and the arm64
# loader and libraries are found under the container's / (-L /).
#
#   tools/run-arm64.sh [options] [--] [app arguments ...]
#     --from-deb      run the binary as packaged in out/*.deb (stripped) instead
#                     of the build tree's build/arm64/hermes-gadget-cz
#     --smoke         run the toolchain smoke binary (build/arm64-smoke)
#     --host-net      share the host's network namespace (see below)
#     -e VAR=value    pass an environment variable to the app (repeatable)
#
#   tools/run-arm64.sh -- --version
#   tools/run-arm64.sh --host-net -- --server ws://127.0.0.1:8765/gadget
#
# Network: the default is --network none. A devserver on the host's
# 127.0.0.1 is unreachable from a container's own network namespace, so
# --host-net (docker --network host) is the opt-in for exactly that case. The
# app is a WebSocket client; the container publishes no ports and listens on
# nothing. The alternative without host networking is to start the devserver
# inside the same container, which needs the SDK's Python package (and its
# websockets dependency) in the image.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
source "$ROOT/packaging/docker/image.sh"

source_kind=build net=(--network none) envs=()
while (( $# )); do
  case "$1" in
    --from-deb) source_kind=deb ;;
    --smoke) source_kind=smoke ;;
    --host-net) net=(--network host) ;;
    -e) envs+=(-e "${2:?-e needs VAR=value}"); shift ;;
    -h|--help) sed -n '2,23p' "$0"; exit 0 ;;
    --) shift; break ;;
    *) break ;;
  esac
  shift
done

cz_ensure_image

mounts=() inner=
case "$source_kind" in
  build)
    [[ -x "$ROOT/build/arm64/hermes-gadget-cz" ]] || { echo "build first: tools/build-arm64.sh" >&2; exit 1; }
    mounts=(-v "$ROOT/build/arm64:/app:ro"); inner='exec qemu-aarch64 -L / /app/hermes-gadget-cz "$@"' ;;
  smoke)
    [[ -x "$ROOT/build/arm64-smoke/hermes-gadget-cz" ]] || { echo "build first: tools/build-arm64.sh --smoke" >&2; exit 1; }
    mounts=(-v "$ROOT/build/arm64-smoke:/app:ro"); inner='exec qemu-aarch64 -L / /app/hermes-gadget-cz "$@"' ;;
  deb)
    deb=$(find "$ROOT/out" -maxdepth 1 -name 'hermes-gadget-cz_*_arm64.deb' -print | sort -V | tail -n1)
    [[ -n "$deb" ]] || { echo "no out/hermes-gadget-cz_*_arm64.deb; run tools/build-arm64.sh" >&2; exit 1; }
    echo "running from $(basename "$deb")" >&2
    mounts=(-v "$deb:/app/package.deb:ro")
    inner='d=$(mktemp -d) && dpkg-deb -x /app/package.deb "$d" && exec qemu-aarch64 -L / "$d/usr/bin/hermes-gadget-cz" "$@"' ;;
esac

tty=(); [[ -t 0 && -t 1 ]] && tty=(-it)
exec docker run "${cz_docker_run_flags[@]}" "${tty[@]}" "${net[@]}" "${mounts[@]}" "${envs[@]}" \
  "$CZ_IMAGE" bash -c "$inner" hermes-gadget-cz "$@"
