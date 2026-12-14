#!/bin/bash
# stage-owner-txtalk.sh [OUT_DIR]
#
# On the Mac, from a clean checkout: make the bundle that builds and installs
# owner 201667ed (Dante TX matrix `usb16x16 dante-tx v1` + Control Room
# Talkback `usb16x16 talkback v1`) and runner e7e9fcb6 on the development
# unit, in place of 22f73f2f / e3e5900f.
#
# Sources: all frozen in install/dev-unit/owner-txtalk-src/, laid out as the
# Pi build that gave 201667ed had them (dante/owner, dsp-core/include,
# dsp-core/src): the owner's (main.cpp, its headers, the bridge core and input
# strips), which were dante/owner/point-of-record/ until the point of record
# moved to e30b5639 (2026-12-14) and were copied here unchanged then, and what
# the runner needs besides them (dsp-core's CMakeLists.txt and the other
# dsp-core/src files, the strips fixture the build checks with), so the
# development line and the point of record can move on.
#
# The list is a repository file, install/dev-unit/owner-txtalk.sha256. The
# binaries' own hashes are pinned in install-owner-txtalk.sh (OWNER_NEW,
# RUNNER_NEW).
set -euo pipefail
repo=$(cd "$(dirname "$0")/../.." && pwd)
out=${1:-$repo/build/usb-aoip-owner-txtalk}
sha() { if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -c1-64; else shasum -a 256 "$1" | cut -c1-64; fi; }
die() { echo "stage-owner-txtalk: $*" >&2; exit 1; }

frozen=install/dev-unit/owner-txtalk-src

rm -rf "$out"
mkdir -p "$out/src"
# The owner's sources: main.cpp and every header beside it, the bridge core and input strips.
n=0
while IFS= read -r f; do
  case "$f" in dante/owner/*.hpp|dante/owner/main.cpp|dsp-core/include/usb16x16/*.hpp|dsp-core/src/bridge_core.cpp|dsp-core/src/input_strip.cpp) ;; *) continue ;; esac
  mkdir -p "$out/src/$(dirname "$f")"
  cp "$repo/$frozen/$f" "$out/src/$f"
  n=$((n + 1))
done < <(cd "$repo/$frozen" && find . -type f | sed 's|^\./||' | LC_ALL=C sort)
[ -f "$out/src/dante/owner/main.cpp" ] || die "$frozen/dante/owner/main.cpp is missing"
# 201667ed was built from main.cpp, twelve headers, the bridge core and input strips and their two headers.
[ "$n" = 17 ] || die "copied $n owner sources from $frozen, 201667ed's build had 17"

for f in dsp-core/CMakeLists.txt dsp-core/src/dsp_offline.cpp dsp-core/src/strip_offline.cpp \
         dsp-core/src/main.cpp dsp-core/src/meter_bench.cpp dsp-compiler/fixtures/pinned-strips-vector.dsp; do
  [ -f "$repo/$frozen/$f" ] || die "$frozen/$f is missing"
  mkdir -p "$out/src/$(dirname "$f")"
  cp "$repo/$frozen/$f" "$out/src/$f"
done

# Every quoted include of every source resolves inside the bundle.
while IFS= read -r f; do
  while IFS= read -r name; do
    [ -f "$out/src/dante/owner/$name" ] || [ -f "$out/src/dsp-core/include/$name" ] || die "$f includes \"$name\", which is not in the bundle"
  done < <(sed -n 's/^[[:space:]]*#[[:space:]]*include[[:space:]]*"\([^"]*\)".*/\1/p' "$out/src/$f")
done < <(cd "$out/src" && find . -name '*.cpp' -o -name '*.hpp' | sed 's|^\./||')

cp "$repo/install/dev-unit/build-owner-txtalk.sh" "$out/"
chmod 755 "$out/build-owner-txtalk.sh"

( cd "$out" && find build-owner-txtalk.sh src -type f | LC_ALL=C sort | while read -r f; do printf '%s  %s\n' "$(sha "$f")" "$f"; done ) > "$out/owner-txtalk.sha256"
sed "s|^manifest_sha256=@MANIFEST@\$|manifest_sha256=$(sha "$out/owner-txtalk.sha256")|" "$repo/install/dev-unit/install-owner-txtalk.sh" > "$out/install-owner-txtalk.sh"
chmod 755 "$out/install-owner-txtalk.sh"
grep -q '@MANIFEST@' "$out/install-owner-txtalk.sh" && die "the manifest hash was not written into the installer"

if ! cmp -s "$out/owner-txtalk.sha256" "$repo/install/dev-unit/owner-txtalk.sha256"; then
  echo "stage-owner-txtalk: the bundle is not the one install/dev-unit/owner-txtalk.sha256 pins." >&2
  diff "$repo/install/dev-unit/owner-txtalk.sha256" "$out/owner-txtalk.sha256" | sed -n 's/^[<>] /  /p' | head -8 >&2 || true
  echo "  A source that goes into it changed. If that is intended: cp $out/owner-txtalk.sha256 $repo/install/dev-unit/owner-txtalk.sha256" >&2
  exit 1
fi
COPYFILE_DISABLE=1 tar --no-xattrs -C "$(dirname "$out")" -czf "$out.tgz" "$(basename "$out")"
if python3 -c 'import sys, tarfile; sys.exit(any(n.rsplit("/", 1)[-1].startswith("._") for n in tarfile.open(sys.argv[1]).getnames()))' "$out.tgz"; then :; else
  die "the archive holds \"._\" entries; not a bundle to install"
fi
pins=$(grep -Ec '^(OWNER_NEW|RUNNER_NEW)=[0-9a-f]{64}$' "$out/install-owner-txtalk.sh" || true)
echo "stage-owner-txtalk: bundle $out ($(wc -l < "$out/owner-txtalk.sha256" | tr -d ' ') files, list $(sha "$out/owner-txtalk.sha256" | cut -c1-8)); binary pins: $pins of 2"
echo "  repository $(git -C "$repo" rev-parse --short HEAD 2>/dev/null)$(git -C "$repo" status --porcelain 2>/dev/null | grep -q . && echo ' WITH UNCOMMITTED CHANGES')"
cat <<EOF
Copy it to the unit, build there, and install (not during a measurement: the copy shares the link with the audio):
  scp $out.tgz USER@UNIT:
  ssh USER@UNIT
  tar xzf $(basename "$out").tgz && cd $(basename "$out")
  ./install-owner-txtalk.sh status
  ./build-owner-txtalk.sh                  unprivileged; stops nothing; must print 201667ed and e7e9fcb6
  sudo ./install-owner-txtalk.sh install   owner and runner first, the access bundle (web/applier 1.16.0) after it,
                                           install-dante-tx32.sh last; roll back in the reverse order
EOF
