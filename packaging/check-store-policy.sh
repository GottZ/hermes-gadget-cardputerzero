#!/usr/bin/env bash
# Applies the CardputerZero store's CI checks to our .deb and
# store-submission/ locally, before anything is uploaded, and writes the
# result to a log file.
#
#   packaging/check-store-policy.sh [path/to/hermes-gadget-cz_<ver>_arm64.deb]
#
# Default .deb: the newest out/hermes-gadget-cz_*_arm64.deb. Log:
# .logs/store-policy-check.log (override with CZ_POLICY_LOG). Exit status 0 only
# when nothing would be rejected.
#
# How (see packaging/store-check-inner.sh for the details):
# - The store's own policy scripts (install_path_policy.py,
#   store_meta_policy.py, deb_summary.py from CardputerZero/packages) are run
#   unchanged, with `python3 -I`, from a throw-away copy, against a pool layout
#   staged from store-submission/. They are read from the local mirror
#   (CZ_STORE_REFS, default ../hermes-gadget-cardputerzero-refs) and only run
#   when their SHA-256 matches the version that was read and reviewed; a
#   changed upstream script stops the check until it has been read again and
#   the hashes below updated.
# - The checks validate-pr.yml runs inline (control fields, .desktop presence,
#   setuid/device files, maintainer-script patterns, root services, package
#   and file name) are re-implemented, because they live in workflow YAML.
#   A changed validate-pr.yml is reported so the replica can be re-read.
# - Local extras the store does not run: the launcher's .desktop rules,
#   ELF architecture and symbol versions against the device's libraries,
#   Depends against the device's package list, app-builder.json vs meta.json,
#   placeholders that must be replaced before publishing, lintian.
# Everything runs in the cross image without network, the project read-only.
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
source "$ROOT/packaging/docker/image.sh"

REFS=${CZ_STORE_REFS:-$ROOT/../hermes-gadget-cardputerzero-refs}
STORE=$REFS/cz-packages
LOG=${CZ_POLICY_LOG:-$ROOT/.logs/store-policy-check.log}

# Reviewed on 2026-11-30 (CardputerZero/packages mirror at 11841a0e).
declare -A REVIEWED=(
  [install_path_policy.py]=966dd0ac7189f7987ae246e84ca21b53c73a01d9a3a32df1b6402bd264806b64
  [store_meta_policy.py]=d8b3ac19b2e3b59d782276b95c4d708f5bd6640867c7dbee31e19ac94fb40faf
  [deb_summary.py]=9b2825fea57ef79e1bc8a8ce854f571d12f809af841c2b3fc5dbea5c544a0752
)
VALIDATE_PR_REVIEWED=59b87742f7fe0707b585bc5a380336cfc80717eeb013c316debc2c9120e07c5f

deb=${1:-}
if [[ -z "$deb" ]]; then
  deb=$(find "$ROOT/out" -maxdepth 1 -name 'hermes-gadget-cz_*_arm64.deb' -print 2>/dev/null | sort -V | tail -n1)
fi
[[ -n "$deb" && -f "$deb" ]] || { echo "no .deb given and none in out/; run tools/build-arm64.sh" >&2; exit 2; }
deb=$(cd "$(dirname "$deb")" && pwd)/$(basename "$deb")

for s in "${!REVIEWED[@]}"; do
  got=$(sha256sum "$STORE/.github/scripts/$s" | cut -c1-64)
  if [[ "$got" != "${REVIEWED[$s]}" ]]; then
    echo "$STORE/.github/scripts/$s changed since it was reviewed ($got)." >&2
    echo "Read it, then update REVIEWED in $0." >&2
    exit 3
  fi
done
workflow_note=""
if [[ "$(sha256sum "$STORE/.github/workflows/validate-pr.yml" | cut -c1-64)" != "$VALIDATE_PR_REVIEWED" ]]; then
  workflow_note="validate-pr.yml changed since the replica in store-check-inner.sh was written; re-read it"
fi

cz_ensure_image

# Throw-away workspace inside the project's build tree (not /tmp): the policy
# scripts are copied here and run from here.
scratch=$ROOT/build/store-check
rm -rf "$scratch"
mkdir -p "$scratch/scripts" "$(dirname "$LOG")"
for s in "${!REVIEWED[@]}"; do cp "$STORE/.github/scripts/$s" "$scratch/scripts/$s"; done

set +e
docker run "${cz_docker_run_flags[@]}" --network none \
  -v "$ROOT:/work:ro" -v "$scratch:/check" -v "$deb:/in/package.deb:ro" \
  -v "$STORE/pool/main:/pool:ro" \
  -e CZ_DEB_NAME="$(basename "$deb")" -e CZ_WORKFLOW_NOTE="$workflow_note" \
  "$CZ_IMAGE" bash /work/packaging/store-check-inner.sh 2>&1 | tee "$LOG"
rc=${PIPESTATUS[0]}
set -e
echo "log: $LOG"
exit "$rc"
