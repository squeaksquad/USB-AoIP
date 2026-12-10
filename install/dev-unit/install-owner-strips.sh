#!/bin/bash
# install-owner-strips.sh install|rollback|status
#
# For the development unit: put the Phase B input-strip owner and offline
# runner in place of the Phase A pair (5f85ffc1 / fe0704d7), keeping the
# replaced binaries beside them as *.pre-strips. `rollback` puts them back
# (refusing while a running preset or rate sibling has a `strips 1` section).
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
root=${USB_AOIP_TEST_ROOT:-}            # tests only: a directory standing in for /
systemctl=${USB_AOIP_TEST_SYSTEMCTL:-systemctl}
journalctl=${USB_AOIP_TEST_JOURNALCTL:-journalctl}
settle=${USB_AOIP_TEST_SETTLE:-12}
suffix=.pre-strips
unit=usb16x16-dante.service
libexec=$root/usr/local/libexec/usb16x16-dante
owner_path=$libexec/usb16x16-dante-owner
runner_path=$root/usr/local/libexec/usb16x16-dsp-offline
start_path=$libexec/usb16x16-dante-start
owner_conf=$root/etc/usb16x16/dante/owner.conf
manifest_sha256=@MANIFEST@

# The new binaries, built on the unit by build-owner-strips.sh from this list.
OWNER_NEW=dbba9514ab84bf7659e8c2931b7b4ceacee6b37824bc84460e59f736a3704803
RUNNER_NEW=16506f09926c920e6ea26b031fe3d3d6a37f2375af141fbba5540b68f62967d9
# What they replace (5f85ffc1 and fe0704d7 from install-owner-sources.sh, start wrapper 203c6fa5).
OWNER_OLD=5f85ffc1f1280bfccc093d52bfe907bb44b250ef16908bc902a5fe2ac38ae797
RUNNER_OLD=fe0704d74b0667ca165038dade8bb160e4f90e028357216d41f890fd9cbab2db
START_WRAPPER=203c6fa54df5989286a52e52ab3e7ee291d4ef24cdfa48c389172bb895baf99f

say()   { echo "install-owner-strips: $*"; }
die()   { echo "install-owner-strips: $2" >&2; exit "$1"; }
sha()   { if [ ! -f "$1" ]; then echo -; elif command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -c1-64; else shasum -a 256 "$1" | cut -c1-64; fi; }
short() { echo "$1" | cut -c1-8; }

for var in OWNER_NEW RUNNER_NEW OWNER_OLD RUNNER_OLD; do
  test_var=USB_AOIP_TEST_$var
  [ -n "${!test_var:-}" ] || continue
  [ -n "$root" ] || die 2 "$test_var is for the tests and is taken only with USB_AOIP_TEST_ROOT; unset it"
  if [ "${!test_var}" = EMPTY ]; then printf -v "$var" '%s' ''; else printf -v "$var" '%s' "${!test_var}"; fi
done

files="owner|$owner_path|$here/out/usb16x16-dante-owner|$OWNER_NEW|$OWNER_OLD
runner|$runner_path|$here/out/usb16x16-dsp-offline|$RUNNER_NEW|$RUNNER_OLD"
field() { echo "$1" | cut -d'|' -f"$2"; }
state_of() {
  local now; now=$(sha "$1")
  if [ "$now" = - ]; then echo absent
  elif [ -n "$2" ] && [ "$now" = "$2" ]; then echo new
  elif [ "$now" = "$3" ]; then echo old
  else echo "other ($(short "$now"))"; fi
}
active() { "$systemctl" is-active "$1" 2>/dev/null || true; }

# Any running preset (or rate sibling) carrying a `strips 1` section cannot be
# loaded by 5f85ffc1.
strips_presets() {
  local preset base f
  preset=$(sed -n 's/^DSP_PRESET=//p' "$owner_conf" 2>/dev/null | tail -1)
  [ -n "$preset" ] || return 0
  base=${preset%.dsp}; base=${base%@*}
  for f in "$root$base.dsp" "$root$base"@*.dsp; do
    [ -f "$f" ] || continue
    grep -Eq '^[[:space:]]*strips[[:space:]]+1([[:space:]]|$)' "$f" && echo "${f#"$root"}"
  done
  return 0
}

status() {
  local line path
  echo "  binary pins: owner $( [ -n "$OWNER_NEW" ] && short "$OWNER_NEW" || echo EMPTY ), runner $( [ -n "$RUNNER_NEW" ] && short "$RUNNER_NEW" || echo EMPTY )"
  while IFS= read -r line; do
    path=$(field "$line" 2)
    printf '  %-52s %-16s kept: %s   bundle out/: %s\n' "${path#"$root"}" "$(state_of "$path" "$(field "$line" 4)" "$(field "$line" 5)")" \
      "$(short "$(sha "$path$suffix")")" "$(short "$(sha "$(field "$line" 3)")")"
  done <<< "$files"
  printf '  %-52s %s\n' "${start_path#"$root"}" "$( [ "$(sha "$start_path")" = "$START_WRAPPER" ] && echo "203c6fa5 (expected)" || echo "NOT 203c6fa5 ($(short "$(sha "$start_path")"))")"
  local running; running=$(strips_presets | tr '\n' ' '); running=${running% }
  echo "  running preset: $(sed -n 's/^DSP_PRESET=//p' "$owner_conf" 2>/dev/null | tail -1 | grep . || echo 'none (direct)')${running:+; WITH a strips 1 section: $running}"
  for u in "$unit" usb16x16-dante-candidate.service usb16x16-dante-rate.service usb16x16-apply.service; do
    printf '  %-36s %s\n' "$u" "$(active "$u")"
  done
}

case "${1:-}" in
  status) status; exit 0 ;;
  install|rollback) mode=$1 ;;
  *) echo "usage: $0 install|rollback|status" >&2; exit 2 ;;
esac
[ -n "$root" ] || [ "$(id -u)" -eq 0 ] || die 2 "run with sudo"

[ "$(sha "$start_path")" = "$START_WRAPPER" ] || die 4 "${start_path#"$root"} is $(short "$(sha "$start_path")"), not the $(short "$START_WRAPPER") this expects; nothing changed"
[ "$(active usb16x16-dante-candidate.service)" != active ] || die 4 "usb16x16-dante-candidate is running; stop it first (sudo usb16x16-dante-candidate stop); nothing changed"
for u in usb16x16-dante-rate.service usb16x16-apply.service; do
  case "$(active "$u")" in
    active|activating|deactivating|reloading) die 4 "$u is running an operation; try again when it has finished; nothing changed" ;;
  esac
done

restart() {
  local since; since=$(date +%s)
  "$systemctl" reset-failed "$unit" 2>/dev/null || true
  "$systemctl" start "$unit"
  sleep "$settle"
  echo "  $unit is $(active "$unit")"
  echo "  owner $(short "$(sha "$owner_path")"), runner $(short "$(sha "$runner_path")"), start wrapper $(short "$(sha "$start_path")")"
  echo "  the owner's first MONITOR lines:"
  "$journalctl" -u "$unit" --since "@$since" --no-pager -o cat 2>/dev/null | grep '^MONITOR' | head -4 | sed 's/^/    /' || true
}
place() {
  install -m 755 "$1" "$2.new"
  [ -n "$root" ] || chown root:root "$2.new"
  mv -f "$2.new" "$2"
}

if [ "$mode" = rollback ]; then
  while IFS= read -r line; do
    path=$(field "$line" 2); old=$(field "$line" 5)
    [ "$(sha "$path$suffix")" = "$old" ] || die 3 "no verified ${path#"$root"}$suffix ($(short "$old")); nothing changed"
  done <<< "$files"
  running=$(strips_presets | tr '\n' ' '); running=${running% }
  [ -z "$running" ] || die 4 "the running preset has a strips 1 section ($running), which 5f85ffc1 cannot load: switch to Direct on the page or remove the strips and re-apply before rolling back; nothing changed"
  "$systemctl" stop "$unit"
  while IFS= read -r line; do
    path=$(field "$line" 2)
    place "$path$suffix" "$path"
    [ "$(sha "$path")" = "$(field "$line" 5)" ] || die 6 "${path#"$root"} did not verify after the restore; the kept copy is still at ${path#"$root"}$suffix"
  done <<< "$files"
  while IFS= read -r line; do rm -f "$(field "$line" 2)$suffix"; done <<< "$files"
  say "rolled back: owner 5f85ffc1 and runner fe0704d7"
  restart
  exit 0
fi

# install
[ -n "$OWNER_NEW" ] && [ -n "$RUNNER_NEW" ] || die 8 "the new binaries' hashes are not pinned yet (OWNER_NEW, RUNNER_NEW are empty). Run ./build-owner-strips.sh here, report the two hashes it prints (out/BUILD.txt), have them pinned in install/dev-unit/install-owner-strips.sh in the repository, and use that installer; nothing changed"
[ "$(sha "$here/owner-strips.sha256")" = "$manifest_sha256" ] || die 5 "owner-strips.sha256 is not the list this script pins ($(short "$manifest_sha256")); stage the bundle again; nothing changed"
while read -r want path; do
  [ -n "$want" ] || continue
  [ "$(sha "$here/$path")" = "$want" ] || die 5 "$path in the bundle is not $(short "$want"); stage the bundle again; nothing changed"
done < "$here/owner-strips.sha256"
while IFS= read -r line; do
  src=$(field "$line" 3); new=$(field "$line" 4)
  [ -f "$src" ] || die 3 "no ${src#"$here/"}: run ./build-owner-strips.sh first; nothing changed"
  [ "$(sha "$src")" = "$new" ] || die 5 "${src#"$here/"} is $(short "$(sha "$src")"), not the pinned $(short "$new") (another build, or another source list); nothing changed"
done <<< "$files"

change=""
while IFS= read -r line; do
  name=$(field "$line" 1); path=$(field "$line" 2)
  case "$(state_of "$path" "$(field "$line" 4)" "$(field "$line" 5)")" in
    new) ;;
    old)
      [ ! -e "$path$suffix" ] || [ "$(sha "$path$suffix")" = "$(field "$line" 5)" ] || die 5 "${path#"$root"}$suffix exists with another hash; nothing changed"
      change="$change $name" ;;
    *) die 4 "${path#"$root"} is $(short "$(sha "$path")"), not the $(short "$(field "$line" 5)") this replaces (see: $0 status); nothing changed" ;;
  esac
done <<< "$files"
[ -n "$change" ] || { say "already installed"; status; exit 0; }

"$systemctl" stop "$unit"
undo=.strips-undo
while IFS= read -r line; do
  path=$(field "$line" 2)
  cp -p "$path" "$path$undo"
done <<< "$files"
fail() {
  while IFS= read -r line; do
    path=$(field "$line" 2); place "$path$undo" "$path"; rm -f "$path$undo"
    [[ " $change " == *" $(field "$line" 1) "* ]] && rm -f "$path$suffix"
  done <<< "$files"
  restart || true
  die 7 "$1; what was installed before was put back"
}
while IFS= read -r line; do
  name=$(field "$line" 1); path=$(field "$line" 2)
  [[ " $change " == *" $name "* ]] || continue
  [ -e "$path$suffix" ] || install -m 755 "$path" "$path$suffix"
  [ -n "$root" ] || chown root:root "$path$suffix"
  place "$(field "$line" 3)" "$path"
  [ "$(sha "$path")" = "$(field "$line" 4)" ] || fail "${path#"$root"} did not verify"
done <<< "$files"
while IFS= read -r line; do rm -f "$(field "$line" 2)$undo"; done <<< "$files"
say "installed:$change; what was replaced is kept as *$suffix"
restart
[ "$(active "$unit")" = active ] || die 7 "$unit is not active (journalctl -u $unit -n 40); to go back: sudo $0 rollback"
cat <<EOF
install-owner-strips: to accept this (an owner change: the audio path's full battery):
  1. The MONITOR lines above and /api/health control.strips == true.
  2. Direct 48 kHz battery: 32f noise probe, 4x800 loaded impulses, bitexact 8ch loop
     (both strips off and settled bypassed print strip), and 600s 16ch soak.
  3. Monitor-tap + print-tap strip check: GR lines in /run/usb16x16-dante/meters.txt and
     /api/meters, and live bypass/param toggle with zero restarts.
  Anything wrong: sudo $0 rollback
EOF
