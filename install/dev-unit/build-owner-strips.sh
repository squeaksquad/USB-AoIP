#!/bin/bash
# build-owner-strips.sh [JOBS]
#
# On the unit, unprivileged, from the bundle stage-owner-strips.sh made:
# build the Phase B input-strip owner (usb16x16-dante-owner), the offline
# runner (usb16x16-dsp-offline), and the Cortex-A76 calibration bench binary
# (usb16x16-strip-verify) into <bundle>/out/, check that all run, and print
# the owner and runner hashes. Stops nothing and installs nothing.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
jobs=${1:-$(nproc 2>/dev/null || echo 2)}
say() { echo "build-owner-strips: $*"; }
die() { echo "build-owner-strips: $*" >&2; exit 1; }
sha() { if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -c1-64; else shasum -a 256 "$1" | cut -c1-64; fi; }

[ "$(id -u)" -ne 0 ] || die "run this as yourself, not as root: it builds, it installs nothing"
[ -r "$here/owner-strips.sha256" ] || die "no owner-strips.sha256 beside this script"
while read -r want path; do
  [ -n "$want" ] || continue
  [ "$(sha "$here/$path")" = "$want" ] || die "$path is not $(echo "$want" | cut -c1-8) in the list; stage the bundle again"
done < "$here/owner-strips.sha256"
for tool in g++ cmake; do command -v "$tool" >/dev/null || die "$tool is not installed (sudo apt-get install build-essential cmake libasound2-dev)"; done
printf '#include <alsa/asoundlib.h>\n' | g++ -x c++ -fsyntax-only - 2>/dev/null || die "no ALSA headers (sudo apt-get install libasound2-dev)"

rm -rf "$here/out" "$here/build"
mkdir -p "$here/out" "$here/build"

say "building the owner"
( cd "$here/src" && g++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror \
    -I dante/owner -I dsp-core/include -o "$here/out/usb16x16-dante-owner" \
    dante/owner/main.cpp dsp-core/src/bridge_core.cpp dsp-core/src/input_strip.cpp -lasound -lpthread )

say "building the DSP runner and strip benchmark"
cmake -S "$here/src/dsp-core" -B "$here/build/dsp-core" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF >/dev/null
cmake --build "$here/build/dsp-core" --target usb16x16-dsp-offline usb16x16-strip-verify -j"$jobs" >/dev/null
cp "$here/build/dsp-core/usb16x16-dsp-offline" "$here/out/usb16x16-dsp-offline"
cp "$here/build/dsp-core/usb16x16-strip-verify" "$here/out/usb16x16-strip-verify"

# --- do they run
owner=$here/out/usb16x16-dante-owner runner=$here/out/usb16x16-dsp-offline
help=$("$owner" --help 2>&1 || true)
for option in --monitor-state --monitor-saved --monitor-limits --monitor-status --no-monitor \
              --dante-rx-channels --dante-tx-channels \
              --usb-return-file --usb-return-status --no-usb-return; do
  grep -q -- "$option" <<< "$help" || die "the owner's --help does not show $option"
done
# The applier and web service detect monitor 1, monitor 2 and strips 1 support
# by these exact literals in the binary.
for binary in "$owner" "$runner"; do
  grep -q 'dsp artifact: monitor: ' "$binary" || die "$(basename "$binary") does not carry the monitor loader's messages"
  grep -q 'dsp artifact: sources: ' "$binary" || die "$(basename "$binary") does not carry the sources loader's messages"
  grep -q 'dsp artifact: strips: ' "$binary" || die "$(basename "$binary") does not carry the strips loader's messages"
done
grep -q 'usb16x16 usb-return v1' "$owner" || die "$(basename "$owner") does not carry the usb-return capability mark"

fixture="$here/src/dsp-compiler/fixtures/pinned-strips-vector.dsp"
bench=$("$runner" "$fixture" --bench 1 2>&1) || die "the runner refused the strips 1 artifact: $(echo "$bench" | head -2)"

owner_sha=$(sha "$owner"); runner_sha=$(sha "$runner")
{
  echo "usb16x16-dante-owner  $owner_sha"
  echo "usb16x16-dsp-offline  $runner_sha"
  echo "source list           $(sha "$here/owner-strips.sha256")"
  echo "compiler              $(g++ --version | head -1)"
  echo "cmake                 $(cmake --version | head -1)"
  echo "machine               $(uname -srm)"
  echo "built                 $(date -u +%Y-%m-%dT%H:%M:%SZ) in $here"
  echo "runner check          $(echo "$bench" | head -1)"
} > "$here/out/BUILD.txt"
cat "$here/out/BUILD.txt"
cat <<EOF
build-owner-strips: built and checked; nothing was installed. Next:
  report the two hashes above (out/BUILD.txt) to be pinned as OWNER_NEW and RUNNER_NEW in
  install/dev-unit/install-owner-strips.sh; then, with that installer in this directory:
  ./install-owner-strips.sh status && sudo ./install-owner-strips.sh install
EOF
