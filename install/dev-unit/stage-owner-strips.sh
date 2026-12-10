#!/bin/bash
# stage-owner-strips.sh [OUT_DIR]
#
# On the Mac, from a clean checkout: make the bundle that builds and installs
# the Phase B input-strip owner (usb16x16-dante-owner) and offline runner
# (usb16x16-dsp-offline, plus usb16x16-strip-verify for Cortex-A76 CPU
# calibration) on the development unit.
#
# The list is a repository file, install/dev-unit/owner-strips.sha256. The
# binaries' own hashes are pinned separately in install-owner-strips.sh
# (OWNER_NEW, RUNNER_NEW) once built on the unit with build-owner-strips.sh.
set -euo pipefail
repo=$(cd "$(dirname "$0")/../.." && pwd)
out=${1:-$repo/build/usb-aoip-owner-strips}
sha() { if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -c1-64; else shasum -a 256 "$1" | cut -c1-64; fi; }

# The owner's main.cpp this bundle was pinned on (c3553a96's source) is kept in
# owner-strips-src/, so the development line in dante/owner/main.cpp can move on
# (Milestone D2) without changing what this bundle builds.
# Collect that main.cpp and every local header it includes (transitively),
# placing usb16x16/* under dsp-core/include and the rest under dante/owner.
headers=()
pending=(install/dev-unit/owner-strips-src/main.cpp)
while [ ${#pending[@]} -gt 0 ]; do
  file=${pending[0]}; pending=("${pending[@]:1}")
  while IFS= read -r name; do
    if [[ "$name" == usb16x16/* ]]; then
      src_rel="dsp-core/include/$name"
    else
      src_rel="dante/owner/$name"
    fi
    [ -f "$repo/$src_rel" ] || { echo "stage-owner-strips: $file includes \"$name\", which is not at $src_rel" >&2; exit 1; }
    case " ${headers[*]:-} " in *" $src_rel "*) continue ;; esac
    headers+=("$src_rel"); pending+=("$src_rel")
  done < <(sed -n 's/^[[:space:]]*#[[:space:]]*include[[:space:]]*"\([^"]*\)".*/\1/p' "$repo/$file")
done
copy_in() { mkdir -p "$out/src/$(dirname "$2")"; cp "$repo/$1" "$out/src/$2"; }

rm -rf "$out"
mkdir -p "$out/src"
copy_in install/dev-unit/owner-strips-src/main.cpp dante/owner/main.cpp
for h in "${headers[@]}"; do copy_in "$h" "$h"; done
for f in dsp-core/CMakeLists.txt dsp-core/src/bridge_core.cpp dsp-core/src/input_strip.cpp \
         dsp-core/src/dsp_offline.cpp dsp-core/src/strip_offline.cpp \
         dsp-core/src/main.cpp dsp-core/src/meter_bench.cpp \
         dsp-compiler/fixtures/pinned-strips-vector.dsp; do
  copy_in "$f" "$f"
done
cp "$repo/install/dev-unit/build-owner-strips.sh" "$out/"
chmod 755 "$out/build-owner-strips.sh"

( cd "$out" && find build-owner-strips.sh src -type f | LC_ALL=C sort | while read -r f; do printf '%s  %s\n' "$(sha "$f")" "$f"; done ) > "$out/owner-strips.sha256"
sed "s|^manifest_sha256=@MANIFEST@\$|manifest_sha256=$(sha "$out/owner-strips.sha256")|" "$repo/install/dev-unit/install-owner-strips.sh" > "$out/install-owner-strips.sh"
chmod 755 "$out/install-owner-strips.sh"
grep -q '@MANIFEST@' "$out/install-owner-strips.sh" && { echo "the manifest hash was not written into the installer" >&2; exit 1; }

if ! cmp -s "$out/owner-strips.sha256" "$repo/install/dev-unit/owner-strips.sha256"; then
  echo "stage-owner-strips: the bundle is not the one install/dev-unit/owner-strips.sha256 pins." >&2
  diff "$repo/install/dev-unit/owner-strips.sha256" "$out/owner-strips.sha256" | sed -n 's/^[<>] /  /p' | head -8 >&2 || true
  echo "  A source that goes into it changed. If that is intended: cp $out/owner-strips.sha256 $repo/install/dev-unit/owner-strips.sha256" >&2
  exit 1
fi
COPYFILE_DISABLE=1 tar --no-xattrs -C "$(dirname "$out")" -czf "$out.tgz" "$(basename "$out")"
if python3 -c 'import sys, tarfile; sys.exit(any(n.rsplit("/", 1)[-1].startswith("._") for n in tarfile.open(sys.argv[1]).getnames()))' "$out.tgz"; then :; else
  echo "stage-owner-strips: the archive holds \"._\" entries; not a bundle to install" >&2; exit 1
fi
pins=$(grep -Ec '^(OWNER_NEW|RUNNER_NEW)=[0-9a-f]{64}$' "$out/install-owner-strips.sh" || true)
echo "stage-owner-strips: bundle $out ($(wc -l < "$out/owner-strips.sha256" | tr -d ' ') files, list $(sha "$out/owner-strips.sha256" | cut -c1-8)); binary pins: $pins of 2"
echo "  repository $(git -C "$repo" rev-parse --short HEAD 2>/dev/null)$(git -C "$repo" status --porcelain 2>/dev/null | grep -q . && echo ' WITH UNCOMMITTED CHANGES')"
cat <<EOF
Copy it to the unit, build there, and install (not during a measurement: the copy shares the link with the audio):
  scp $out.tgz USER@UNIT:
  ssh USER@UNIT
  tar xzf $(basename "$out").tgz && cd $(basename "$out")
  ./build-owner-strips.sh                  unprivileged; stops nothing; prints the two hashes
  ./install-owner-strips.sh status
  sudo ./install-owner-strips.sh install   only once OWNER_NEW and RUNNER_NEW are pinned and staged again
EOF
