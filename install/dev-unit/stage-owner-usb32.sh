#!/bin/bash
# stage-owner-usb32.sh [OUT_DIR]
#
# On the Mac, from a clean checkout: make the bundle that builds and installs
# the owner half of the USB 32 x 32 switch on the development unit
# (install/dev-unit/USB32.md, install step 1-2): owner e30b5639 (the anchored
# candidate measured on the 32 x 32 gadget, 2026-12-13/14), the start wrapper
# with the transport keys USB_CHANNELS, PRIME_ANCHOR, TIE_PITCH and
# STARVE_FLOOR, and transport-usb32.conf, in place of 201667ed, dc0db95a and
# transport-idlephase.conf (6818176f). The runner (e7e9fcb6) is not touched:
# the DSP core it is built from is the same.
#
# Sources: the owner's (main.cpp, its headers, the bridge core and input
# strips) are frozen in install/dev-unit/owner-usb32-src/, laid out as the Pi
# build that gave e30b5639 had them (dante/owner, dsp-core/include,
# dsp-core/src; the tree of b39ec48d, which HEAD still was on 2026-12-14). The
# wrapper and transport.conf are dante/service/'s. The list is a repository
# file, install/dev-unit/owner-usb32.sha256; the installed files' own hashes
# are pinned in install-owner-usb32.sh.
set -euo pipefail
repo=$(cd "$(dirname "$0")/../.." && pwd)
out=${1:-$repo/build/usb-aoip-owner-usb32}
sha() { if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -c1-64; else shasum -a 256 "$1" | cut -c1-64; fi; }
die() { echo "stage-owner-usb32: $*" >&2; exit 1; }

frozen=install/dev-unit/owner-usb32-src

rm -rf "$out"
mkdir -p "$out/src"
while IFS= read -r f; do
  case "$f" in dante/owner/*.hpp|dante/owner/main.cpp|dsp-core/include/usb16x16/*.hpp|dsp-core/src/*.cpp) ;; *) die "$frozen/$f: not an owner source" ;; esac
  mkdir -p "$out/src/$(dirname "$f")"
  cp "$repo/$frozen/$f" "$out/src/$f"
done < <(cd "$repo/$frozen" && find . -type f | sed 's|^\./||' | LC_ALL=C sort)
[ -f "$out/src/dante/owner/main.cpp" ] || die "$frozen/dante/owner/main.cpp is missing"

# Every quoted include of every source resolves inside the bundle.
while IFS= read -r f; do
  while IFS= read -r name; do
    [ -f "$out/src/dante/owner/$name" ] || [ -f "$out/src/dsp-core/include/$name" ] || die "$f includes \"$name\", which is not in the bundle"
  done < <(sed -n 's/^[[:space:]]*#[[:space:]]*include[[:space:]]*"\([^"]*\)".*/\1/p' "$out/src/$f")
done < <(cd "$out/src" && find . -name '*.cpp' -o -name '*.hpp' | sed 's|^\./||')

cp "$repo/dante/service/usb16x16-dante-start-transport" "$out/usb16x16-dante-start-transport"
cp "$repo/dante/service/transport-usb32.conf" "$out/transport-usb32.conf"
cp "$repo/install/dev-unit/build-owner-usb32.sh" "$out/"
chmod 755 "$out/build-owner-usb32.sh" "$out/usb16x16-dante-start-transport"
chmod 644 "$out/transport-usb32.conf"

( cd "$out" && find build-owner-usb32.sh usb16x16-dante-start-transport transport-usb32.conf src -type f | LC_ALL=C sort |
  while read -r f; do printf '%s  %s\n' "$(sha "$f")" "$f"; done ) > "$out/owner-usb32.sha256"
sed "s|^manifest_sha256=@MANIFEST@\$|manifest_sha256=$(sha "$out/owner-usb32.sha256")|" "$repo/install/dev-unit/install-owner-usb32.sh" > "$out/install-owner-usb32.sh"
chmod 755 "$out/install-owner-usb32.sh"
grep -q '@MANIFEST@' "$out/install-owner-usb32.sh" && die "the manifest hash was not written into the installer"

if ! cmp -s "$out/owner-usb32.sha256" "$repo/install/dev-unit/owner-usb32.sha256"; then
  echo "stage-owner-usb32: the bundle is not the one install/dev-unit/owner-usb32.sha256 pins." >&2
  diff "$repo/install/dev-unit/owner-usb32.sha256" "$out/owner-usb32.sha256" | sed -n 's/^[<>] /  /p' | head -8 >&2 || true
  echo "  A file that goes into it changed. If that is intended: cp $out/owner-usb32.sha256 $repo/install/dev-unit/owner-usb32.sha256" >&2
  echo "  (and the installer's WRAPPER_NEW / TRANSPORT_NEW pins, if the wrapper or transport-usb32.conf changed)" >&2
  exit 1
fi
COPYFILE_DISABLE=1 tar --no-xattrs -C "$(dirname "$out")" -czf "$out.tgz" "$(basename "$out")"
if python3 -c 'import sys, tarfile; sys.exit(any(n.rsplit("/", 1)[-1].startswith("._") for n in tarfile.open(sys.argv[1]).getnames()))' "$out.tgz"; then :; else
  die "the archive holds \"._\" entries; not a bundle to install"
fi
echo "stage-owner-usb32: bundle $out ($(wc -l < "$out/owner-usb32.sha256" | tr -d ' ') files, list $(sha "$out/owner-usb32.sha256" | cut -c1-8))"
echo "  repository $(git -C "$repo" rev-parse --short HEAD 2>/dev/null)$(git -C "$repo" status --porcelain 2>/dev/null | grep -q . && echo ' WITH UNCOMMITTED CHANGES')"
cat <<EOF
Copy it to the unit, build there, and install (not during a measurement: the copy shares the link with the audio):
  scp $out.tgz USER@UNIT:
  ssh USER@UNIT
  tar xzf $(basename "$out").tgz && cd $(basename "$out")
  ./install-owner-usb32.sh status
  ./build-owner-usb32.sh                   unprivileged; stops nothing; must print e30b5639
  sudo ./install-owner-usb32.sh install    owner, wrapper and transport.conf; does NOT restart the owner
  then at once: sudo ./install-usb32-gadget.sh install (it stops and starts the owner around the swap),
  then the access bundle 1.17.0. Roll back in the reverse order (install/dev-unit/USB32.md).
EOF
