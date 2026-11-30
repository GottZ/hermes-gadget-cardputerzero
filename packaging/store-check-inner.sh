#!/usr/bin/env bash
# Runs inside the cross image, started by packaging/check-store-policy.sh.
#   /in/package.deb   the package under test (its real name in CZ_DEB_NAME)
#   /work             the project, read-only
#   /check            throw-away workspace; /check/scripts holds the store's
#                     reviewed policy scripts (copied there by the caller)
#   /pool             the store's pool/main/ (mirror, read-only), for the
#                     title / share_code uniqueness check
# Section 1 replicates the inline checks of CardputerZero/packages
# .github/workflows/validate-pr.yml for a fork PR that adds a new package;
# sections 2-3 run the store's own scripts; section 4 adds local checks.
set -uo pipefail
export LC_ALL=C.UTF-8

deb=/in/package.deb
fname=${CZ_DEB_NAME:?}
SUB=/work/store-submission
SCRIPTS=/check/scripts
DEVICE_PKGS=/work/packaging/device-baseline.txt

store_errors=() local_errors=() pending=() warnings=()
fail()    { store_errors+=("$1"); echo "  FAIL  $1"; }
lfail()   { local_errors+=("$1"); echo "  FAIL  (local) $1"; }
pend()    { pending+=("$1");      echo "  TODO  $1"; }
warn()    { warnings+=("$1");     echo "  WARN  $1"; }
ok()      { echo "  ok    $1"; }
section() { echo; echo "== $1"; }

echo "store policy check: $fname ($(sha256sum "$deb" | cut -c1-64))"
echo "date: $(date -u +%Y-%m-%dT%H:%M:%SZ)"
[[ -n "${CZ_WORKFLOW_NOTE:-}" ]] && warn "$CZ_WORKFLOW_NOTE"

# --------------------------------------------------------------------------
section "1. validate-pr.yml checks (replica)"
ctrl_pkg=$(dpkg-deb -f "$deb" Package 2>/dev/null || true)
new_ver=$(dpkg-deb -f "$deb" Version 2>/dev/null || true)
ctrl_arch=$(dpkg-deb -f "$deb" Architecture 2>/dev/null || true)
maintainer=$(dpkg-deb -f "$deb" Maintainer 2>/dev/null || true)
if [[ -z "$ctrl_pkg" ]]; then
  fail "$fname is not a valid .deb"
  echo; echo "RESULT: NOT READY"; exit 1
fi
ok "control: Package=$ctrl_pkg Version=$new_ver Architecture=$ctrl_arch"
ok "Maintainer: $maintainer"

case "$ctrl_arch" in
  arm64|all) ok "architecture $ctrl_arch" ;;
  *) fail "$fname architecture must be arm64/all, got '$ctrl_arch'" ;;
esac

dpkg-deb -c "$deb" > /check/deb-contents.txt 2>/dev/null || true
if grep -q 'usr/share/APPLaunch/applications/.*\.desktop$' /check/deb-contents.txt; then
  ok "usr/share/APPLaunch/applications/*.desktop present"
else
  fail "$fname is missing usr/share/APPLaunch/applications/*.desktop"
fi
if awk '{print $1}' /check/deb-contents.txt | grep -qE '^[-l].{2}[sS]|^[-l].{5}[sS]'; then
  fail "$fname contains setuid/setgid files"
else
  ok "no setuid/setgid files"
fi
if awk '{print $1}' /check/deb-contents.txt | grep -qE '^[bc]'; then
  fail "$fname contains device files"
else
  ok "no device files"
fi
if awk '{print $2}' /check/deb-contents.txt | grep -qv '^root/root$'; then
  lfail "not every member is owned by root/root"
else
  ok "all members root/root"
fi

rm -f /check/bad-paths.txt /check/path-help.md
BOT_COMMENT_LANGUAGE=en python3 -I "$SCRIPTS/install_path_policy.py" \
  "$ctrl_pkg" "$deb" /check/bad-paths.txt /check/path-help.md
if [[ -s /check/bad-paths.txt ]]; then
  while IFS= read -r line; do fail "install path: $line"; done < /check/bad-paths.txt
else
  ok "install_path_policy.py: every path allowed"
fi

rm -rf /check/ctrl && mkdir -p /check/ctrl && dpkg-deb -e "$deb" /check/ctrl 2>/dev/null || true
scripts_found=0
for scr in preinst postinst prerm postrm; do
  [[ -f "/check/ctrl/$scr" ]] || continue
  scripts_found=1
  if grep -qE 'rm[[:space:]]+(-[a-zA-Z]+[[:space:]]+)*(/([[:space:]]|$)|/(bin|etc|usr|var|home|boot|lib))|(curl|wget)[^|]*\|[[:space:]]*(ba)?sh|mkfs|/etc/(passwd|shadow|sudoers)|dd[[:space:]][^|]*of=/dev/' "/check/ctrl/$scr"; then
    fail "$fname has a dangerous pattern in maintainer script $scr"
  fi
done
(( scripts_found )) && ok "maintainer scripts checked" || ok "no maintainer scripts"

root_svc=$(python3 -I - "$deb" <<'PY'
import io, subprocess, sys, tarfile
DIRS = ("lib/systemd/system/", "usr/lib/systemd/system/", "etc/systemd/system/")
def runs_as_root(text):
    in_service = False; user = None; dyn = False
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line[0] in "#;": continue
        if line.startswith("[") and line.endswith("]"):
            in_service = line.lower() == "[service]"; continue
        if not in_service or "=" not in line: continue
        k, _, v = line.partition("="); k = k.strip().lower(); v = v.strip()
        if k == "user": user = v
        elif k == "dynamicuser": dyn = v.lower() in ("1", "yes", "true", "on")
    if dyn: return False
    if not user: return True
    return user in ("root", "0")
try:
    tb = subprocess.run(["dpkg-deb", "--fsys-tarfile", sys.argv[1]], capture_output=True, check=True).stdout
except Exception:
    sys.exit(0)
out = []
with tarfile.open(fileobj=io.BytesIO(tb)) as tf:
    for m in tf.getmembers():
        if not m.isfile(): continue
        n = m.name.lstrip("./")
        if not (n.endswith(".service") and n.startswith(DIRS)): continue
        f = tf.extractfile(m)
        if f and runs_as_root(f.read().decode("utf-8", "replace")): out.append(n)
print("\n".join(out))
PY
)
if [[ -n "$root_svc" ]]; then
  fail "$fname must not run as root; systemd services running as root: $root_svc"
else
  ok "no systemd system service running as root"
fi

if echo "$ctrl_pkg" | grep -qP '^[a-z0-9][a-z0-9.+\-]+$'; then
  ok "package name '$ctrl_pkg' valid"
else
  fail "Invalid package name: '$ctrl_pkg'"
fi
expected_name="${ctrl_pkg}_${new_ver}_${ctrl_arch}.deb"
if [[ "$fname" == "$expected_name" || "$fname" == "${expected_name//[\~:]/.}" ]]; then
  ok "file name $fname"
else
  fail "filename '$fname' should be '$expected_name'"
fi
if [[ -f "/pool/$ctrl_pkg/meta.json" ]] || compgen -G "/pool/$ctrl_pkg/*.deb.release.json" >/dev/null; then
  warn "pool/main/$ctrl_pkg already exists in the mirror: name taken or an update (ownership by GitHub login, version must be newer)"
else
  ok "'$ctrl_pkg' is not in the store yet: first release, held for maintainer review with a device video"
fi
echo "  info  not checked locally: uploaded_by / PR author (czdev sets it), sha256 of the uploaded asset, policy/takedowns.json (absent in the mirror)"

# --------------------------------------------------------------------------
section "2. store_meta_policy.py (store metadata)"
pkgdir=/check/pool/main/$ctrl_pkg
mkdir -p "$pkgdir/screenshots"
cp "$SUB/meta.json" "$pkgdir/meta.json"
icon=$(python3 -I -c 'import json,sys; print(json.load(open(sys.argv[1])).get("icon") or "")' "$SUB/meta.json")
[[ -n "$icon" && -f "$SUB/$icon" ]] && cp "$SUB/$icon" "$pkgdir/"
find "$SUB/screenshots" -maxdepth 1 -type f -name '*.png' -exec cp {} "$pkgdir/screenshots/" \;
rm -f /check/meta-errors.txt /check/meta-warnings.txt
DEB_MAINTAINER="$maintainer" BOT_COMMENT_LANGUAGE=en python3 -I "$SCRIPTS/store_meta_policy.py" \
  "$ctrl_pkg" "$pkgdir" /pool /check/meta-errors.txt /check/meta-warnings.txt /check/meta-help.md
if [[ -s /check/meta-errors.txt ]]; then
  while IFS= read -r line; do fail "meta: $line"; done < /check/meta-errors.txt
else
  ok "store_meta_policy.py: metadata accepted (uniqueness checked against $(find /pool -mindepth 2 -maxdepth 2 -name meta.json | wc -l) published apps)"
fi
if [[ -s /check/meta-warnings.txt ]]; then
  while IFS= read -r line; do warn "meta: $line"; done < /check/meta-warnings.txt
fi

# --------------------------------------------------------------------------
section "3. deb_summary.py (what the store reviewer sees)"
BOT_COMMENT_LANGUAGE=en python3 -I "$SCRIPTS/deb_summary.py" "$deb" ""

# --------------------------------------------------------------------------
section "4. local checks (not run by the store)"
rm -rf /check/root && mkdir -p /check/root && dpkg-deb -x "$deb" /check/root

# 4a. The launcher's .desktop rules (APPLaunch desktop_entry.cpp and
# cp0_lvgl_filesystem.cpp: Name <= 128 bytes, Exec and Icon <= 512 bytes, no
# control characters, Type=Application, not Hidden/NoDisplay; images resolve
# under /usr/share/APPLaunch). Exec is run without a shell here, so it must be
# a plain absolute path to a packaged executable.
python3 -I - /check/root <<'PY' > /check/desktop.txt
import os, re, struct, sys
root = sys.argv[1]
appdir = os.path.join(root, "usr/share/APPLaunch/applications")
problems = []
files = sorted(f for f in os.listdir(appdir) if f.endswith(".desktop")) if os.path.isdir(appdir) else []
if not files:
    problems.append("no .desktop file")
for name in files:
    if any(ord(c) < 0x20 or c in "/\\\x7f" for c in name):
        problems.append(f"{name}: invalid file name")
    entry, section, hidden, typ = {}, None, False, None
    for line in open(os.path.join(appdir, name), encoding="utf-8").read().splitlines():
        line = line.rstrip("\r")
        if not line or line[0] in "#;": continue
        if line.startswith("["): section = line; continue
        if section != "[Desktop Entry]" or "=" not in line: continue
        k, v = (s.strip(" \t") for s in line.split("=", 1))
        if k in ("Hidden", "NoDisplay") and v in ("true", "True", "1"): hidden = True
        if k == "Type": typ = v
        entry[k] = v
    name_v, exec_v, icon_v = entry.get("Name", ""), entry.get("Exec", ""), entry.get("Icon", "")
    ctl = lambda s: any(ord(c) < 0x20 or ord(c) == 0x7F for c in s)
    if not name_v or len(name_v.encode()) > 128 or ctl(name_v): problems.append(f"{name}: Name empty, over 128 bytes or with control characters")
    if not exec_v or len(exec_v.encode()) > 512 or "\0" in exec_v: problems.append(f"{name}: Exec empty or over 512 bytes")
    if len(icon_v.encode()) > 512 or ctl(icon_v): problems.append(f"{name}: Icon over 512 bytes or with control characters")
    if hidden: problems.append(f"{name}: Hidden/NoDisplay set, the launcher would skip it")
    if typ not in (None, "Application"): problems.append(f"{name}: Type is {typ!r}, the launcher needs Application")
    if entry.get("Terminal", "false") in ("true", "True", "1"): problems.append(f"{name}: Terminal=true would run it in the launcher's PTY page")
    if re.search(r"[\s;&|<>$`\\\"'*?(){}\[\]~#%]", exec_v): problems.append(f"{name}: Exec has whitespace or shell metacharacters: {exec_v!r}")
    elif not exec_v.startswith("/"): problems.append(f"{name}: Exec is not an absolute path: {exec_v!r}")
    else:
        target = os.path.join(root, exec_v.lstrip("/"))
        if not os.path.isfile(target) or os.path.islink(target) or not os.stat(target).st_mode & 0o111:
            problems.append(f"{name}: Exec {exec_v} is not an executable file in the package")
    if icon_v:
        rel = icon_v.lstrip("/") if icon_v.startswith("/") else (
            "usr/share/APPLaunch/" + icon_v if icon_v.startswith("share/images/") else "usr/share/APPLaunch/share/images/" + icon_v)
        path = os.path.join(root, rel)
        if ".." in icon_v.split("/") or not os.path.isfile(path):
            problems.append(f"{name}: Icon {icon_v} does not resolve to a packaged file (/{rel})")
        else:
            head = open(path, "rb").read(26)
            if head[:8] != b"\x89PNG\r\n\x1a\n": problems.append(f"{name}: icon /{rel} is not a PNG")
            else:
                w, h = struct.unpack(">II", head[16:24])
                print(f"ok {name}: icon /{rel} {w}x{h}, colour type {head[25]}")
    print(f"ok {name}: Name={name_v!r} Exec={exec_v!r} Icon={icon_v!r} Terminal={entry.get('Terminal', 'false')}")
for p in problems: print("FAIL " + p)
PY
while IFS= read -r line; do
  case "$line" in FAIL\ *) lfail "desktop: ${line#FAIL }" ;; ok\ *) ok "desktop: ${line#ok }" ;; esac
done < /check/desktop.txt

# 4b. Every ELF file: aarch64, and every versioned symbol it needs is defined
# by the arm64 library in this image, which carries the device's versions
# (glibc 2.41, libstdc++ of GCC 14.2; docs/cardputerzero-hardware.md).
elf_count=0
while IFS= read -r -d '' f; do
  head -c4 "$f" | grep -q $'^\x7fELF' || continue
  elf_count=$((elf_count + 1))
  rel=${f#/check/root/}
  machine=$(readelf -h "$f" | sed -n 's/^ *Machine: *//p')
  [[ "$machine" == "AArch64" ]] || { lfail "$rel is $machine, not AArch64"; continue; }
  interp=$(readelf -l "$f" | sed -n 's/.*Requesting program interpreter: \(.*\)]/\1/p')
  [[ -z "$interp" || "$interp" == /lib/ld-linux-aarch64.so.1 ]] || lfail "$rel interpreter $interp"
  missing=$(python3 -I - "$f" <<'PY'
import os, re, subprocess, sys
def run(*a): return subprocess.run(a, capture_output=True, text=True).stdout
need, cur = {}, None
for line in run("readelf", "-V", "--wide", sys.argv[1]).splitlines():
    m = re.search(r"File: (\S+)", line)
    if m: cur = m.group(1); need.setdefault(cur, set()); continue
    m = re.search(r"Name: (\S+)\s+Flags", line)
    if m and cur: need[cur].add(m.group(1))
needed = re.findall(r"\(NEEDED\)\s+Shared library: \[([^\]]+)\]", run("readelf", "-d", "--wide", sys.argv[1]))
out, top = [], {}
for lib in sorted(set(needed) | set(need)):
    path = next((p for p in (f"/usr/lib/aarch64-linux-gnu/{lib}", f"/lib/aarch64-linux-gnu/{lib}") if os.path.exists(p)), None)
    if not path: out.append(f"library {lib} not found among the arm64 libraries"); continue
    defined = set(re.findall(r"Name: (\S+)", run("readelf", "-V", "--wide", os.path.realpath(path))))
    for v in sorted(need.get(lib, ())):
        if v not in defined: out.append(f"{lib} lacks {v}")
        base = re.match(r"([A-Z]+)_([0-9.]+)$", v)
        if base:
            k, ver = base.group(1), tuple(int(x) for x in base.group(2).split("."))
            if ver > top.get(k, ()): top[k] = ver
print("\n".join(out))
print("#needed " + " ".join(sorted(set(needed))))
print("#highest " + " ".join(f"{k}_{'.'.join(map(str, v))}" for k, v in sorted(top.items())))
PY
)
  while IFS= read -r line; do
    case "$line" in
      "#needed "*) ok "$rel NEEDED: ${line#\#needed }" ;;
      "#highest "*) ok "$rel highest symbol versions: ${line#\#highest }" ;;
      "") ;;
      *) lfail "$rel: $line" ;;
    esac
  done <<< "$missing"
done < <(find /check/root -type f -print0)
ok "$elf_count ELF file(s) checked"

# 4c. Depends and Recommends against the device's installed packages
# (packaging/device-baseline.txt: "name version arch", the stock image's versions).
if [[ -f "$DEVICE_PKGS" ]]; then
  for fieldname in Depends Recommends; do
    value=$(dpkg-deb -f "$deb" "$fieldname" 2>/dev/null || true)
    [[ -n "$value" ]] || continue
    IFS=',' read -ra groups <<< "$value"
    for group in "${groups[@]}"; do
      satisfied=0
      IFS='|' read -ra alts <<< "$group"
      for alt in "${alts[@]}"; do
        alt=$(echo "$alt" | xargs)
        name=${alt%% *}; name=${name%%:*}
        have=$(awk -v n="$name" '$1 == n {print $2; exit}' "$DEVICE_PKGS")
        [[ -n "$have" ]] || continue
        if [[ "$alt" =~ \(([<>=]+)\ *([^\)]+)\) ]]; then
          op=${BASH_REMATCH[1]} want=${BASH_REMATCH[2]}
          case "$op" in '>=') op=ge ;; '<=') op=le ;; '>>') op=gt ;; '<<') op=lt ;; '=') op=eq ;; esac
          dpkg --compare-versions "$have" "$op" "$want" && satisfied=1
        else
          satisfied=1
        fi
        (( satisfied )) && { ok "$fieldname $(echo "$group" | xargs): device has $name $have"; break; }
      done
      if (( ! satisfied )); then
        if [[ "$fieldname" == Depends ]]; then lfail "Depends $(echo "$group" | xargs) not satisfied on the device"
        else warn "Recommends $(echo "$group" | xargs) not installed on the device"; fi
      fi
    done
  done
else
  warn "no device package list at $DEVICE_PKGS; Depends not checked against the device"
fi

# 4d. app-builder.json (what czdev publish reads) agrees with meta.json (what
# the store keeps and the web form needs) and with the .deb.
python3 -I - "$SUB/app-builder.json" "$SUB/meta.json" "$ctrl_pkg" "$new_ver" /check/root <<'PY' > /check/consistency.txt
import json, os, sys
from pathlib import Path
ab = json.load(open(sys.argv[1], encoding="utf-8")); meta = json.load(open(sys.argv[2], encoding="utf-8"))
pkg, ver, root = sys.argv[3], sys.argv[4], sys.argv[5]
store = ab.get("store", {})
# czdev's store_meta_from + build_merged_meta: title from app_name, icon and
# screenshots reduced to the pool layout; author.github becomes the login.
derived = {"title": ab.get("app_name", ""), **{k: v for k, v in store.items() if v not in (None, "", [], {})}}
if derived.get("icon"): derived["icon"] = Path(derived["icon"]).name
derived["screenshots"] = [f"screenshots/{Path(s).name}" for s in derived.get("screenshots", [])]
for key in sorted(set(derived) | set(meta)):
    a, b = derived.get(key), meta.get(key)
    if key == "author":
        a = {k: v for k, v in (a or {}).items() if k != "github"}; b = {k: v for k, v in (b or {}).items() if k != "github"}
    if a != b: print(f"FAIL app-builder.json and meta.json differ in {key!r}")
if ab.get("package_name") != pkg: print(f"FAIL app-builder.json package_name {ab.get('package_name')!r} != Package {pkg!r}")
if ab.get("version") != ver: print(f"FAIL app-builder.json version {ab.get('version')!r} != Version {ver!r}")
if not os.path.isfile(os.path.join(root, "usr/bin", ab.get("bin_name", ""))): print(f"FAIL bin_name {ab.get('bin_name')!r} is not in usr/bin")
print("ok app-builder.json, meta.json and the .deb agree (title, package, version, store fields)")
PY
while IFS= read -r line; do
  case "$line" in FAIL\ *) lfail "${line#FAIL }" ;; ok\ *) ok "${line#ok }" ;; esac
done < /check/consistency.txt

# 4e. What the user has to fill in or add before publishing.
grep -o -n 'REPLACE-ME[^"]*' "$SUB/meta.json" "$SUB/app-builder.json" 2>/dev/null | sed 's|^/work/||' | while IFS= read -r m; do
  echo "$m"
done > /check/markers.txt
while IFS= read -r m; do pend "placeholder to replace: $m"; done < /check/markers.txt
case "$maintainer" in
  *"<noreply@users.noreply.github.com>"*) pend "Maintainer is the generic '$maintainer' (packaging/debian/control.in)" ;;
esac
python3 -I -c '
import json, os, sys
m = json.load(open(sys.argv[1]))
for s in m.get("screenshots", []):
    if not os.path.isfile(os.path.join(sys.argv[2], s)): print(s)
' "$SUB/meta.json" "$SUB" > /check/missing-shots.txt
while IFS= read -r s; do pend "screenshot to capture on the device (320x170 PNG): store-submission/$s"; done < /check/missing-shots.txt

# 4f. lintian, for information: Debian archive rules, not store rules. Known
# and accepted: no-changelog (no Debian changelog is shipped; release notes
# live in store-submission/release-notes.md) and no-manual-page (a launcher
# app started from APPLaunch, not from a shell).
echo
echo "-- lintian (informational)"
lintian --tag-display-limit 0 "$deb" 2>&1 | grep -v 'running with root privileges' | sed 's/^/  /' || true

# --------------------------------------------------------------------------
section "summary"
echo "  store CI would reject: ${#store_errors[@]}"
for e in "${store_errors[@]}"; do echo "    - $e"; done
echo "  local checks failed:   ${#local_errors[@]}"
for e in "${local_errors[@]}"; do echo "    - $e"; done
echo "  to do before publishing: ${#pending[@]}"
for e in "${pending[@]}"; do echo "    - $e"; done
echo "  warnings: ${#warnings[@]}"
for e in "${warnings[@]}"; do echo "    - $e"; done
if (( ${#store_errors[@]} == 0 && ${#local_errors[@]} == 0 && ${#pending[@]} == 0 )); then
  echo "RESULT: READY (all store checks that can run locally pass)"
  exit 0
fi
echo "RESULT: NOT READY"
exit 1
