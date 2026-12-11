#!/bin/bash
# stage-owner-monitor.sh [OUT_DIR]
#
# On the Mac, from a clean checkout: make the bundle that builds and installs
# the phase 3 owner (the monitor block) and the offline runner that knows the
# artifact's monitor section, on the development unit. The bundle holds the
# sources the two binaries are built from (bb3cd6ca's owner source, from
# install/dev-unit/owner-idlephase-src/, with every header it includes and its bridge
# core, taken back to 8c9bf80e; dsp_offline.cpp and the CMake file
# install/install.sh builds the runner with), the build
# script, a list of their hashes, and the installer with that list's hash
# written in. Nothing is copied anywhere: the last lines say how.
#
# The list is a repository file, install/dev-unit/owner-monitor.sha256: a
# change to any source that goes into the bundle fails staging until the list
# is re-pinned on purpose. The binaries' own hashes are pinned separately, in
# install-owner-monitor.sh (OWNER_NEW, RUNNER_NEW), once the operator has built
# them on the unit with build-owner-monitor.sh and reported them.
set -euo pipefail
repo=$(cd "$(dirname "$0")/../.." && pwd)
out=${1:-$repo/build/usb-aoip-owner-monitor}
sha() { if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -c1-64; else shasum -a 256 "$1" | cut -c1-64; fi; }

# The owner's sources are bb3cd6ca's, which since dante/owner/ and dsp-core/
# moved on past it are the frozen copies in install/dev-unit/owner-idlephase-src/
# (the point of record until 2026-12-11; pinned by this bundle's list): main.cpp, the headers beside it and
# usb16x16/bridge_core.hpp, and bridge_core.cpp. Every header that main.cpp
# includes, followed through the headers, is taken from there and goes into the
# bundle where the build expects it: usb16x16/* under dsp-core/include, the
# rest under dante/owner.
por=install/dev-unit/owner-idlephase-src
headers=()
pending=(main.cpp)
while [ ${#pending[@]} -gt 0 ]; do
  file=${pending[0]}; pending=("${pending[@]:1}")
  while IFS= read -r name; do
    [ -f "$repo/$por/$name" ] || { echo "stage-owner-monitor: $por/$file includes \"$name\", which is not in $por" >&2; exit 1; }
    case " ${headers[*]:-} " in *" $name "*) continue ;; esac
    headers+=("$name"); pending+=("$name")
  done < <(sed -n 's/^[[:space:]]*#[[:space:]]*include[[:space:]]*"\([^"]*\)".*/\1/p' "$repo/$por/$file")
done
bundle_path() { case "$1" in usb16x16/*) echo "dsp-core/include/$1" ;; *) echo "dante/owner/$1" ;; esac; }
copy_in() { mkdir -p "$out/src/$(dirname "$2")"; cp "$repo/$1" "$out/src/$2"; }

rm -rf "$out"
mkdir -p "$out/src"
# dsp-core/src/main.cpp and meter_bench.cpp are not built: CMake only needs them to exist to
# configure the project (they are targets beside usb16x16-dsp-offline). The same CMake file and
# the same two cmake lines as install/install.sh's build part.
for h in "${headers[@]}"; do copy_in "$por/$h" "$(bundle_path "$h")"; done
copy_in "$por/bridge_core.cpp" dsp-core/src/bridge_core.cpp
# The runner's other sources are not in the frozen copies: they are the live
# files, unchanged since bb3cd6ca (the pinned list checks them). All but two
# that moved on with the Control Room sources (2026-12): dsp_offline.cpp, which
# now needs a bridge core this bundle does not carry, and the CMake file. The
# ones this bundle was built from are kept in owner-monitor-src/.
for f in dsp-core/src/main.cpp dsp-core/src/meter_bench.cpp; do
  copy_in "$f" "$f"
done
copy_in install/dev-unit/owner-monitor-src/CMakeLists.txt dsp-core/CMakeLists.txt
copy_in install/dev-unit/owner-monitor-src/dsp_offline.cpp dsp-core/src/dsp_offline.cpp
# The frozen main.cpp is the source of the formerly accepted owner bb3cd6ca, which carries
# idle-phase.patch. This bundle is built from the source before it, 8c9bf80e: the patch is taken
# back out of that frozen copy here, and the pinned list checks the result.
mkdir -p "$out/src/dante/owner"
rm -f "$out/src/dante/owner/main.cpp"
if ! patch -s -f -R -r - -o "$out/src/dante/owner/main.cpp" "$repo/$por/main.cpp" < "$repo/dante/owner/idle-phase.patch" >/dev/null 2>&1; then
  echo "stage-owner-monitor: idle-phase.patch does not come back out of $por/main.cpp" >&2; exit 1
fi
cp "$repo/install/dev-unit/build-owner-monitor.sh" "$out/"
chmod 755 "$out/build-owner-monitor.sh"

( cd "$out" && find build-owner-monitor.sh src -type f | LC_ALL=C sort | while read -r f; do printf '%s  %s\n' "$(sha "$f")" "$f"; done ) > "$out/owner-monitor.sha256"
sed "s|^manifest_sha256=@MANIFEST@\$|manifest_sha256=$(sha "$out/owner-monitor.sha256")|" "$repo/install/dev-unit/install-owner-monitor.sh" > "$out/install-owner-monitor.sh"
chmod 755 "$out/install-owner-monitor.sh"
grep -q '@MANIFEST@' "$out/install-owner-monitor.sh" && { echo "the manifest hash was not written into the installer" >&2; exit 1; }

# The pinned list in the repository must be this one.
if ! cmp -s "$out/owner-monitor.sha256" "$repo/install/dev-unit/owner-monitor.sha256"; then
  echo "stage-owner-monitor: the bundle is not the one install/dev-unit/owner-monitor.sha256 pins." >&2
  diff "$repo/install/dev-unit/owner-monitor.sha256" "$out/owner-monitor.sha256" | sed -n 's/^[<>] /  /p' | head -8 >&2 || true
  echo "  A source that goes into it changed. If that is intended: cp $out/owner-monitor.sha256 $repo/install/dev-unit/owner-monitor.sha256" >&2
  exit 1
fi
COPYFILE_DISABLE=1 tar --no-xattrs -C "$(dirname "$out")" -czf "$out.tgz" "$(basename "$out")"
if python3 -c 'import sys, tarfile; sys.exit(any(n.rsplit("/", 1)[-1].startswith("._") for n in tarfile.open(sys.argv[1]).getnames()))' "$out.tgz"; then :; else
  echo "stage-owner-monitor: the archive holds \"._\" entries; not a bundle to install" >&2; exit 1
fi
pins=$(grep -Ec '^(OWNER_NEW|RUNNER_NEW)=[0-9a-f]{64}$' "$out/install-owner-monitor.sh" || true)
echo "stage-owner-monitor: bundle $out ($(wc -l < "$out/owner-monitor.sha256" | tr -d ' ') files, list $(sha "$out/owner-monitor.sha256" | cut -c1-8)); binary pins: $pins of 2"
echo "  repository $(git -C "$repo" rev-parse --short HEAD 2>/dev/null)$(git -C "$repo" status --porcelain 2>/dev/null | grep -q . && echo ' WITH UNCOMMITTED CHANGES')"
cat <<EOF
Copy it to the unit, build there, and install (not during a measurement: the copy shares the link with the audio):
  scp $out.tgz USER@UNIT:
  ssh USER@UNIT
  tar xzf $(basename "$out").tgz && cd $(basename "$out")
  ./build-owner-monitor.sh                 unprivileged; stops nothing; prints the two hashes
  ./install-owner-monitor.sh status
  sudo ./install-owner-monitor.sh install  only once the two hashes are pinned in the repository
                                           (OWNER_NEW, RUNNER_NEW) and this bundle staged again
EOF
