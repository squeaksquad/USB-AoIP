#!/bin/bash
# build-owner-sources.sh [JOBS]
#
# On the unit, unprivileged, from the bundle stage-owner-sources.sh made:
# build the Phase A Control Room sources owner (usb16x16-dante-owner) and the
# offline runner (usb16x16-dsp-offline, which knows monitor 2) into
# <bundle>/out/, check that both run, and print their hashes. It stops nothing
# and installs nothing; the audio keeps playing (the build takes a few minutes
# of CPU on a Pi 5: not during a measurement).
#
# The build lines match build-owner-monitor.sh (install/install.sh's): the owner
# with one g++ line and its flags, the runner by dsp-core's CMake file, Release,
# no tests. The sources are given relative to the bundle's src/, so the
# binaries do not depend on where the bundle was unpacked.
#
# Then: report the two hashes (they are in out/BUILD.txt) so they are pinned
# in install-owner-sources.sh (OWNER_NEW, RUNNER_NEW) in the repository; an
# install is always of a binary whose hash is on the record.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
jobs=${1:-$(nproc 2>/dev/null || echo 2)}
say() { echo "build-owner-sources: $*"; }
die() { echo "build-owner-sources: $*" >&2; exit 1; }
sha() { if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -c1-64; else shasum -a 256 "$1" | cut -c1-64; fi; }

[ "$(id -u)" -ne 0 ] || die "run this as yourself, not as root: it builds, it installs nothing"
[ -r "$here/owner-sources.sha256" ] || die "no owner-sources.sha256 beside this script"
while read -r want path; do
  [ -n "$want" ] || continue
  [ "$(sha "$here/$path")" = "$want" ] || die "$path is not $(echo "$want" | cut -c1-8) in the list; stage the bundle again"
done < "$here/owner-sources.sha256"
for tool in g++ cmake; do command -v "$tool" >/dev/null || die "$tool is not installed (sudo apt-get install build-essential cmake libasound2-dev)"; done
printf '#include <alsa/asoundlib.h>\n' | g++ -x c++ -fsyntax-only - 2>/dev/null || die "no ALSA headers (sudo apt-get install libasound2-dev)"

rm -rf "$here/out" "$here/build"
mkdir -p "$here/out" "$here/build"

say "building the owner"
( cd "$here/src" && g++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror \
    -I dante/owner -I dsp-core/include -o "$here/out/usb16x16-dante-owner" \
    dante/owner/main.cpp dsp-core/src/bridge_core.cpp -lasound -lpthread )

say "building the DSP runner"
cmake -S "$here/src/dsp-core" -B "$here/build/dsp-core" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF >/dev/null
cmake --build "$here/build/dsp-core" --target usb16x16-dsp-offline -j"$jobs" >/dev/null
cp "$here/build/dsp-core/usb16x16-dsp-offline" "$here/out/usb16x16-dsp-offline"

# --- do they run
owner=$here/out/usb16x16-dante-owner runner=$here/out/usb16x16-dsp-offline
help=$("$owner" --help 2>&1 || true)
for option in --monitor-state --monitor-saved --monitor-limits --monitor-status --no-monitor \
              --dante-rx-channels --dante-tx-channels; do
  grep -q -- "$option" <<< "$help" || die "the owner's --help does not show $option"
done
# The applier decides whether an engine knows monitor 1 and monitor 2 by these
# literals in the binary (web-control/usb16x16-apply, MONITOR_LOADER_MARK and
# SOURCES_LOADER_MARK): both binaries must carry both.
for binary in "$owner" "$runner"; do
  grep -q 'dsp artifact: monitor: ' "$binary" || die "$(basename "$binary") does not carry the monitor loader's messages"
  grep -q 'dsp artifact: sources: ' "$binary" || die "$(basename "$binary") does not carry the sources loader's messages"
done
# A small artifact with a monitor 2 section (dsp-compiler/fixtures/pinned-sources-vector.dsp):
# the runner loads it and runs one block, as the applier's load check does.
cat > "$here/build/sources-check.dsp" <<'EOF'
usb16x16-dsp 1
preset pinned sources vector
rate 48000
channels 16
internal 2
maxdelay 480
expand 2
0 0 0.125
1 1 -0.5
branch 1
1 2
1 0 0 0 0
0.5 0.25 0 -0.1 0.01
assign 2
0 0 1
3 1 0
output 16
0 48 0.5 1
1 0 0 0 0
1 0 1 0
2 0 1 0
3 0 1 0
4 0 1 0
5 0 1 0
6 0 1 0
7 0 1 0
8 0 1 0
9 0 1 0
10 0 1 0
11 0 1 0
12 0 1 0
13 0 1 0
14 0 1 0
15 0 1 0
monitor 2
inputs usb 16 net 16 ext 0
sets 3
set mains speakers
set near speakers
set phones headphones
outs 4
out 0 speaker 0
out 3 sub 0 1
out 5 speaker 1
out 14 speaker 2
label 0 Left  main
label 3 Sub
sources 3
source usb usb 12 12
0 0 1
1 1 1
2 2 1
3 3 1
4 4 1
5 5 1
6 6 1
7 7 1
8 8 1
9 9 1
10 10 1
11 11 1
source console net 6 6
0 16 0.5
1 17 0.5
2 18 0.5
3 19 0.5
4 20 0.5
5 21 0.5
source talk net 1 2
0 30 0.7071067811865476
1 30 0.7071067811865476
srclabel usb Computer 7.1.4
srclabel console Console 5.1
srclabel talk Talkback
offers 6
0 0
0 1
1 0
1 1
2 0
2 2
expandsets 2
0
2
folds 3
fold 0 stereo 2
0 0 1
0 2 0.7071067811865476
fold 0 off 1
0 0 0
fold 1 off 1
0 0 0
end
EOF
bench=$("$runner" "$here/build/sources-check.dsp" --bench 1 2>&1) || die "the runner refused the monitor 2 artifact: $(echo "$bench" | head -2)"

owner_sha=$(sha "$owner"); runner_sha=$(sha "$runner")
{
  echo "usb16x16-dante-owner  $owner_sha"
  echo "usb16x16-dsp-offline  $runner_sha"
  echo "source list           $(sha "$here/owner-sources.sha256")"
  echo "compiler              $(g++ --version | head -1)"
  echo "cmake                 $(cmake --version | head -1)"
  echo "machine               $(uname -srm)"
  echo "built                 $(date -u +%Y-%m-%dT%H:%M:%SZ) in $here"
  echo "runner check          $(echo "$bench" | head -1)"
} > "$here/out/BUILD.txt"
cat "$here/out/BUILD.txt"
cat <<EOF
build-owner-sources: built and checked; nothing was installed. Next:
  report the two hashes above (out/BUILD.txt) to be pinned as OWNER_NEW and RUNNER_NEW in
  install/dev-unit/install-owner-sources.sh; then, with that installer in this directory:
  ./install-owner-sources.sh status && sudo ./install-owner-sources.sh install
EOF
