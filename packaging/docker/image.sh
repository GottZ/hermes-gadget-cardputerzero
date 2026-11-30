# Sourced by tools/build-arm64.sh, tools/run-arm64.sh and
# packaging/check-store-policy.sh: the cross image's name and the common
# `docker run` hardening. Expects ROOT (the project root) to be set.

CZ_DOCKERFILE="$ROOT/packaging/docker/Dockerfile.cross"
CZ_IMAGE_REPO="hermes-gadget-cz-cross"
# The tag carries the Dockerfile's hash, so an edited Dockerfile gets a new
# image and an unchanged one is never rebuilt (no network needed then).
CZ_IMAGE="$CZ_IMAGE_REPO:trixie-$(sha256sum "$CZ_DOCKERFILE" | cut -c1-12)"

cz_ensure_image() {
  if [[ "${CZ_REBUILD_IMAGE:-0}" != 1 ]] && docker image inspect "$CZ_IMAGE" >/dev/null 2>&1; then
    return 0
  fi
  echo "==> building $CZ_IMAGE (apt needs the network once)" >&2
  # BuildKit has no per-build memory cap; the apt step is light.
  docker build -f "$CZ_DOCKERFILE" -t "$CZ_IMAGE" -t "$CZ_IMAGE_REPO:trixie" \
    "$ROOT/packaging/docker"
}

# Every container: memory capped at 6 GiB without swap, no capabilities, no
# privilege gain, the caller's UID/GID (files it writes belong to the caller),
# no network unless a caller adds one explicitly.
cz_docker_run_flags=(
  --rm --memory 6g --memory-swap 6g --pids-limit 4096
  --cap-drop ALL --security-opt no-new-privileges
  --user "$(id -u):$(id -g)"
)
