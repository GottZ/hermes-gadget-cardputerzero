#!/usr/bin/env bash
# Runs CardputerZero's `czdev publish` for this app inside the cross-build image
# (it needs python3, git and dpkg-deb; the cross image has no git, so a small
# image with git is derived from it first). czdev pushes over git@github.com: with
# the committer's own git identity: the container therefore needs a HOME with a
# .gitconfig that maps git@github.com: to https, a credential store and user.name
# and user.email. See store-submission/README.md, "Publish with czdev". Nothing here runs
# unless you call it: it opens a pull request on CardputerZero/packages.
#
#   tools/czdev-publish.sh /path/to/AppBuilder [--meta-only]
#
# Needs ~/.czdev/credentials (`czdev login`, or see store-submission/README.md
# for writing it from an existing `gh` login). The container gets the network
# (GitHub), the AppBuilder checkout and store-submission/ read-only, the package
# read-only and the credentials read-only.
set -euo pipefail
ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
source "$ROOT/packaging/docker/image.sh"
builder=$(cd "${1:?usage: czdev-publish.sh /path/to/AppBuilder [--meta-only]}" && pwd); shift
[[ -f "$HOME/.czdev/credentials" ]] || { echo "no ~/.czdev/credentials: run czdev login first" >&2; exit 1; }
deb=$(find "$ROOT/out" -maxdepth 1 -name 'hermes-gadget-cz_*_arm64.deb' -print | sort -V | tail -n1)
args=(publish "$@")
[[ " $* " == *" --meta-only "* ]] || { [[ -n "$deb" ]] || { echo "no package in out/" >&2; exit 1; }; args+=(--deb "/pkg/$(basename "$deb")"); }
cz_ensure_image
exec docker run --rm --memory 2g --cap-drop ALL --security-opt no-new-privileges \
  -v "$builder:/builder:ro" -v "$ROOT/store-submission:/listing:ro" -v "$ROOT/out:/pkg:ro" \
  -v "$HOME/.czdev:/tmp/home/.czdev:ro" -e HOME=/tmp/home -w /listing \
  "$CZ_IMAGE" bash /builder/czdev "${args[@]}"
