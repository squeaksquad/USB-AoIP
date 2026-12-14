#!/bin/bash
# build-owner-usb32.sh
#
# On the unit, unprivileged, from the bundle stage-owner-usb32.sh made: build
# owner e30b5639 (the anchored candidate the 32 x 32 gadget was measured with)
# into <bundle>/out/ at nice 19, one compiler, check that it runs, carries the
# options the start wrapper will give it and the marks the applier and web
# service look for, check the wrapper's command line with transport-usb32.conf,
# and print the hash. Stops nothing and installs nothing.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
say() { echo "build-owner-usb32: $*"; }
die() { echo "build-owner-usb32: $*" >&2; exit 1; }
sha() { if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -c1-64; else shasum -a 256 "$1" | cut -c1-64; fi; }

[ "$(id -u)" -ne 0 ] || die "run this as yourself, not as root: it builds, it installs nothing"
[ -r "$here/owner-usb32.sha256" ] || die "no owner-usb32.sha256 beside this script"
while read -r want path; do
  [ -n "$want" ] || continue
  [ "$(sha "$here/$path")" = "$want" ] || die "$path is not $(echo "$want" | cut -c1-8) in the list; stage the bundle again"
done < "$here/owner-usb32.sha256"
command -v g++ >/dev/null || die "g++ is not installed (sudo apt-get install build-essential libasound2-dev)"
printf '#include <alsa/asoundlib.h>\n' | g++ -x c++ -fsyntax-only - 2>/dev/null || die "no ALSA headers (sudo apt-get install libasound2-dev)"

rm -rf "$here/out"
mkdir -p "$here/out"

say "building the owner (nice 19, one job; about half a minute)"
( cd "$here/src" && nice -n 19 g++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror \
    -I dante/owner -I dsp-core/include -o "$here/out/usb16x16-dante-owner" \
    dante/owner/main.cpp dsp-core/src/bridge_core.cpp dsp-core/src/input_strip.cpp -lasound -lpthread )

# --- does it run, and does it take what the wrapper will give it
owner=$here/out/usb16x16-dante-owner
help=$("$owner" --help 2>&1 || true)
for option in --usb-channels --prime-anchor --tie-pitch --starve-floor --capture-drain --prime-drop --idle-phase \
              --monitor-state --dante-rx-channels --dante-tx-channels --usb-return-file --dante-tx-file; do
  grep -q -- "$option" <<< "$help" || die "the owner's --help does not show $option"
done
# install-usb32-gadget.sh takes an owner that carries this literal as one that knows the option.
grep -qa -- '--usb-channels' "$owner" || die "the owner does not carry --usb-channels"
# The applier and web service detect support by these exact literals.
grep -q 'dsp artifact: monitor: ' "$owner" || die "the owner does not carry the monitor loader's messages"
grep -q 'dsp artifact: sources: ' "$owner" || die "the owner does not carry the sources loader's messages"
grep -q 'dsp artifact: strips: ' "$owner" || die "the owner does not carry the strips loader's messages"
for mark in 'usb16x16 usb-return v1' 'usb16x16 dante-tx v1' 'usb16x16 talkback v1'; do
  grep -qF "$mark" "$owner" || die "the owner does not carry the mark '$mark'"
done

# --- the wrapper's command line with transport-usb32.conf, at every rate the unit runs
none=$(mktemp -d); trap 'rm -rf "$none"' EXIT
for rate in 48000 44100 88200 96000; do
  printf 'RATE=%s\nMETERS=1\n' "$rate" > "$none/owner.conf"
  line=$(USB16X16_DANTE_CONF="$none/owner.conf" USB16X16_DANTE_TRANSPORT="$here/transport-usb32.conf" \
         USB16X16_DANTE_INFERNO_CONF="$none/absent" USB16X16_DANTE_OWNER="$owner" \
         "$here/usb16x16-dante-start-transport" --print | tr '\n' ' ') || die "the wrapper refused transport-usb32.conf at $rate"
  case "$line" in *"--capture-drain "*"--usb-channels 32 --prime-anchor --tie-pitch --starve-floor 41 "*) ;;
    *) die "the wrapper's line at $rate is not the measured one: $line" ;; esac
done

owner_sha=$(sha "$owner")
{
  echo "usb16x16-dante-owner  $owner_sha"
  echo "start wrapper         $(sha "$here/usb16x16-dante-start-transport")"
  echo "transport-usb32.conf  $(sha "$here/transport-usb32.conf")"
  echo "source list           $(sha "$here/owner-usb32.sha256")"
  echo "compiler              $(g++ --version | head -1)"
  echo "machine               $(uname -srm)"
  echo "built                 $(date -u +%Y-%m-%dT%H:%M:%SZ) in $here"
} > "$here/out/BUILD.txt"
cat "$here/out/BUILD.txt"
cat <<EOF
build-owner-usb32: built and checked; nothing was installed. The installer takes the owner only if it is
  its pin (e30b5639). Next: ./install-owner-usb32.sh status
EOF
