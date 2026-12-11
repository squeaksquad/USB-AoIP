#!/bin/bash
# stage-owner-sources.sh [OUT_DIR]
#
# On the Mac, from a clean checkout: make the bundle that builds and installs
# the Phase A Control Room sources owner (usb16x16-dante-owner) and offline
# runner (usb16x16-dsp-offline) on the development unit. The bundle holds the
# sources the two binaries are built from (dante/owner/main.cpp, every
# header it includes, dsp-core/src/bridge_core.cpp, dsp-core/src/dsp_offline.cpp,
# dsp-core/CMakeLists.txt and the sibling CMake targets), the build script, a
# list of their hashes, and the installer with that list's hash written in.
# Nothing is copied anywhere: the last lines say how.
#
# The list is a repository file, install/dev-unit/owner-sources.sha256: a
# change to any source that goes into the bundle fails staging until the list
# is re-pinned on purpose. The binaries' own hashes are pinned separately, in
# install-owner-sources.sh (OWNER_NEW, RUNNER_NEW), once the operator has built
# them on the unit with build-owner-sources.sh and reported them.
set -euo pipefail
repo=$(cd "$(dirname "$0")/../.." && pwd)
out=${1:-$repo/build/usb-aoip-owner-sources}
sha() { if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -c1-64; else shasum -a 256 "$1" | cut -c1-64; fi; }

# The sources are the Phase A owner's, which since dante/owner/ and dsp-core/
# moved on past it (Phase B, Milestone D2) are the frozen copies in
# install/dev-unit/owner-sources-src/ (taken from f77fcfd on 2026-12-11; this
# bundle's list pins them), laid out as the bundle's src/.
# Collect dante/owner/main.cpp and every local header it includes (transitively),
# placing usb16x16/* under dsp-core/include and the rest under dante/owner.
frozen=install/dev-unit/owner-sources-src
headers=()
pending=(dante/owner/main.cpp)
while [ ${#pending[@]} -gt 0 ]; do
  file=${pending[0]}; pending=("${pending[@]:1}")
  while IFS= read -r name; do
    if [[ "$name" == usb16x16/* ]]; then
      src_rel="dsp-core/include/$name"
    else
      src_rel="dante/owner/$name"
    fi
    [ -f "$repo/$frozen/$src_rel" ] || { echo "stage-owner-sources: $file includes \"$name\", which is not at $src_rel" >&2; exit 1; }
    case " ${headers[*]:-} " in *" $src_rel "*) continue ;; esac
    headers+=("$src_rel"); pending+=("$src_rel")
  done < <(sed -n 's/^[[:space:]]*#[[:space:]]*include[[:space:]]*"\([^"]*\)".*/\1/p' "$repo/$frozen/$file")
done
copy_in() { mkdir -p "$out/src/$(dirname "$2")"; cp "$repo/$frozen/$1" "$out/src/$2"; }

rm -rf "$out"
mkdir -p "$out/src"
copy_in dante/owner/main.cpp dante/owner/main.cpp
for h in "${headers[@]}"; do copy_in "$h" "$h"; done
# dsp-core/src/main.cpp and meter_bench.cpp are not built: CMake only needs them
# to exist to configure the project (they are targets beside usb16x16-dsp-offline).
for f in dsp-core/CMakeLists.txt dsp-core/src/bridge_core.cpp dsp-core/src/dsp_offline.cpp \
         dsp-core/src/main.cpp dsp-core/src/meter_bench.cpp; do
  copy_in "$f" "$f"
done
cp "$repo/install/dev-unit/build-owner-sources.sh" "$out/"
chmod 755 "$out/build-owner-sources.sh"

( cd "$out" && find build-owner-sources.sh src -type f | LC_ALL=C sort | while read -r f; do printf '%s  %s\n' "$(sha "$f")" "$f"; done ) > "$out/owner-sources.sha256"
sed "s|^manifest_sha256=@MANIFEST@\$|manifest_sha256=$(sha "$out/owner-sources.sha256")|" "$repo/install/dev-unit/install-owner-sources.sh" > "$out/install-owner-sources.sh"
chmod 755 "$out/install-owner-sources.sh"
grep -q '@MANIFEST@' "$out/install-owner-sources.sh" && { echo "the manifest hash was not written into the installer" >&2; exit 1; }

# The pinned list in the repository must be this one.
if ! cmp -s "$out/owner-sources.sha256" "$repo/install/dev-unit/owner-sources.sha256"; then
  echo "stage-owner-sources: the bundle is not the one install/dev-unit/owner-sources.sha256 pins." >&2
  diff "$repo/install/dev-unit/owner-sources.sha256" "$out/owner-sources.sha256" | sed -n 's/^[<>] /  /p' | head -8 >&2 || true
  echo "  A source that goes into it changed. If that is intended: cp $out/owner-sources.sha256 $repo/install/dev-unit/owner-sources.sha256" >&2
  exit 1
fi
COPYFILE_DISABLE=1 tar --no-xattrs -C "$(dirname "$out")" -czf "$out.tgz" "$(basename "$out")"
if python3 -c 'import sys, tarfile; sys.exit(any(n.rsplit("/", 1)[-1].startswith("._") for n in tarfile.open(sys.argv[1]).getnames()))' "$out.tgz"; then :; else
  echo "stage-owner-sources: the archive holds \"._\" entries; not a bundle to install" >&2; exit 1
fi
pins=$(grep -Ec '^(OWNER_NEW|RUNNER_NEW)=[0-9a-f]{64}$' "$out/install-owner-sources.sh" || true)
echo "stage-owner-sources: bundle $out ($(wc -l < "$out/owner-sources.sha256" | tr -d ' ') files, list $(sha "$out/owner-sources.sha256" | cut -c1-8)); binary pins: $pins of 2"
echo "  repository $(git -C "$repo" rev-parse --short HEAD 2>/dev/null)$(git -C "$repo" status --porcelain 2>/dev/null | grep -q . && echo ' WITH UNCOMMITTED CHANGES')"
cat <<EOF
Copy it to the unit, build there, and install (not during a measurement: the copy shares the link with the audio):
  scp $out.tgz USER@UNIT:
  ssh USER@UNIT
  tar xzf $(basename "$out").tgz && cd $(basename "$out")
  ./build-owner-sources.sh                 unprivileged; stops nothing; prints the two hashes
  ./install-owner-sources.sh status
  sudo ./install-owner-sources.sh install  only once the two hashes are pinned in the repository
                                           (OWNER_NEW, RUNNER_NEW) and this bundle staged again
EOF
