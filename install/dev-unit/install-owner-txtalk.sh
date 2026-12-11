#!/bin/bash
# install-owner-txtalk.sh install|rollback|status
#
# For the development unit: put owner 201667ed (Dante TX matrix
# `usb16x16 dante-tx v1` + Control Room Talkback `usb16x16 talkback v1`) and
# runner e7e9fcb6 in place of 22f73f2f / e3e5900f, keeping the replaced
# binaries beside them as *.pre-tx-talkback (the names the one-off
# deploy-root.sh of 2026-12-11 used, so this script recognises that install).
# The start wrapper dc0db95a stays and is required.
#
# Order: this first, then the access bundle (web / applier 1.16.0,
# install-access.sh), then the transmit width (install-dante-tx32.sh).
# Rollback in the reverse order. `rollback` refuses what 22f73f2f cannot run:
#   - TX_CHANNELS other than "16" in the Inferno config (22f73f2f would open
#     the width but send outputs 1-16 one to one and silence above, whatever
#     the matrix says): install-dante-tx32.sh rollback first;
#   - a Dante TX map other than the default in /var/lib/usb16x16-apply/dante-tx
#     (22f73f2f does not read the file): set the Dante outputs back to 1-16 on
#     the page first.
# A version 3 monitor state (talkback) is not refused: 22f73f2f reads it as
# invalid and starts on its own, and the web service (1.16.0 and 1.15.0
# alike) writes the run file again in the version the owner's status says
# (docs/web/MONITOR-FILES.md); talkback is off after any restart.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
root=${USB_AOIP_TEST_ROOT:-}            # tests only: a directory standing in for /
systemctl=${USB_AOIP_TEST_SYSTEMCTL:-systemctl}
journalctl=${USB_AOIP_TEST_JOURNALCTL:-journalctl}
settle=${USB_AOIP_TEST_SETTLE:-12}
suffix=.pre-tx-talkback
unit=usb16x16-dante.service
libexec=$root/usr/local/libexec/usb16x16-dante
owner_path=$libexec/usb16x16-dante-owner
runner_path=$root/usr/local/libexec/usb16x16-dsp-offline
start_path=$libexec/usb16x16-dante-start
owner_conf=$root/etc/usb16x16/dante/owner.conf
inferno_path=$root/etc/usb16x16/dante/asound-inferno-owner.conf
dante_tx_path=$root/var/lib/usb16x16-apply/dante-tx
dante_tx_status=$root/run/usb16x16-dante/dante-tx.status
monitor_status=$root/run/usb16x16-dante/monitor.status
manifest_sha256=@MANIFEST@

# The new binaries, built on the unit by build-owner-txtalk.sh from this list
# (and, the first time, from the same sources in ~/build-dante-tx-talkback).
OWNER_NEW=201667ed6314a8588f4173bec25721832ffcc076868c926e02fa392daca97145
RUNNER_NEW=e7e9fcb6801764f0fd78654056240f0f4a4c6df1c504c82acfbb9694c439f16b
# What they replace (install-owner-strips.sh's 22f73f2f and e3e5900f) and the
# start wrapper they run under (install-dante-rx32.sh's dc0db95a).
OWNER_OLD=22f73f2fdc99cc5f0efe3fe6d8e03a19c0e0bb1c65c58376b79460eea74add67
RUNNER_OLD=e3e5900f0752795b454cf57954d4dfaeab9b9a981abd28855dbd3b5691a0fdc5
START_WRAPPER=dc0db95ab6a6a29453f2b20c1cfd785e2835ca1dac97d1085fdf1ceead648469

say()   { echo "install-owner-txtalk: $*"; }
die()   { echo "install-owner-txtalk: $2" >&2; exit "$1"; }
sha()   { if [ ! -f "$1" ]; then echo -; elif [ ! -r "$1" ]; then echo unreadable; elif command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -c1-64; else shasum -a 256 "$1" | cut -c1-64; fi; }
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
  elif [ "$now" = unreadable ]; then echo unreadable
  elif [ -n "$2" ] && [ "$now" = "$2" ]; then echo new
  elif [ "$now" = "$3" ]; then echo old
  else echo "other ($(short "$now"))"; fi
}
# `systemctl is-active` prints "inactive" (or "failed", "unknown") and exits
# non-zero for anything not active: take what it printed, once, and call a
# unit it says nothing about inactive.
active() { local s; s=$("$systemctl" is-active "$1" 2>/dev/null) || true; echo "${s:-inactive}"; }

# TX_CHANNELS as the Inferno config has it ("" when the file is not readable).
tx_of() { [ -r "$1" ] || return 0; sed -n 's/^[[:space:]]*TX_CHANNELS[[:space:]]*"\([^"]*\)"[[:space:]]*$/\1/p' "$1" | tail -1; }
# The Dante TX map file: absent, default (the identity, 1-16 on 1-16),
# custom (anything else, invalid included), or unreadable.
identity_map="0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15"
dante_tx_state() {
  [ -e "$dante_tx_path" ] || { echo absent; return; }
  [ -r "$dante_tx_path" ] || { echo unreadable; return; }
  local map
  map=$(sed -n 's/^[[:space:]]*map[[:space:]]\{1,\}//p' "$dante_tx_path" | tr -s ' \t' '  ' | sed 's/[[:space:]]*$//')
  if [ "$map" = "$identity_map" ] && [ "$(grep -cv '^[[:space:]]*\(#.*\)\{0,1\}$' "$dante_tx_path")" = 2 ] \
     && grep -qx '[[:space:]]*DANTE_TX v=1[[:space:]]*' "$dante_tx_path"; then echo default
  else echo "custom (map ${map:-?})"; fi
}
first_line() { [ -r "$1" ] && head -1 "$1" 2>/dev/null | cut -c1-60 || echo "-"; }

status() {
  local line path
  echo "  binary pins: owner $( [ -n "$OWNER_NEW" ] && short "$OWNER_NEW" || echo EMPTY ), runner $( [ -n "$RUNNER_NEW" ] && short "$RUNNER_NEW" || echo EMPTY ); replaces $(short "$OWNER_OLD") / $(short "$RUNNER_OLD")"
  while IFS= read -r line; do
    path=$(field "$line" 2)
    printf '  %-52s %-16s kept: %s   bundle out/: %s\n' "${path#"$root"}" "$(state_of "$path" "$(field "$line" 4)" "$(field "$line" 5)")" \
      "$(short "$(sha "$path$suffix")")" "$(short "$(sha "$(field "$line" 3)")")"
  done <<< "$files"
  printf '  %-52s %s\n' "${start_path#"$root"}" "$( [ "$(sha "$start_path")" = "$START_WRAPPER" ] && echo "dc0db95a (expected)" || echo "NOT dc0db95a ($(short "$(sha "$start_path")"))")"
  printf '  %-52s TX_CHANNELS "%s"\n' "${inferno_path#"$root"}" "$(tx_of "$inferno_path")"
  printf '  %-52s %s\n' "${dante_tx_path#"$root"}" "$(dante_tx_state)"
  printf '  %-52s %s\n' "${dante_tx_status#"$root"}" "$(first_line "$dante_tx_status")"
  printf '  %-52s %s\n' "${monitor_status#"$root"}" "$(first_line "$monitor_status")"
  echo "  running preset: $(sed -n 's/^DSP_PRESET=//p' "$owner_conf" 2>/dev/null | tail -1 | grep . || echo 'none (direct)')"
  for u in "$unit" usb16x16-dante-candidate.service usb16x16-dante-rate.service usb16x16-apply.service; do
    printf '  %-36s %s\n' "$u" "$(active "$u")"
  done
  echo "  order: this, then install-access.sh (1.16.0), then install-dante-tx32.sh; roll back in the reverse order"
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
  echo "  the owner's first MONITOR and DANTETX lines:"
  "$journalctl" -u "$unit" --since "@$since" --no-pager -o cat 2>/dev/null | grep -E '^(MONITOR|DANTETX)' | head -4 | sed 's/^/    /' || true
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
    case "$(state_of "$path" "$(field "$line" 4)" "$old")" in
      new|old) ;;
      *) die 4 "${path#"$root"} is $(short "$(sha "$path")"), neither $(short "$(field "$line" 4)") nor $(short "$old") (see: $0 status); nothing changed" ;;
    esac
  done <<< "$files"
  tx=$(tx_of "$inferno_path")
  [ "$tx" = 16 ] || die 4 "${inferno_path#"$root"} has TX_CHANNELS \"${tx:-?}\": 22f73f2f has no Dante TX matrix and would send outputs 1-16 one to one with silence above. Run install-dante-tx32.sh rollback first; nothing changed"
  case "$(dante_tx_state)" in
    absent|default) ;;
    *) die 4 "${dante_tx_path#"$root"} holds a Dante TX map other than the default ($(dante_tx_state)), which 22f73f2f does not read: set the Dante outputs back to 1-16 on the page first; nothing changed" ;;
  esac
  "$systemctl" stop "$unit"
  while IFS= read -r line; do
    path=$(field "$line" 2)
    place "$path$suffix" "$path"
    [ "$(sha "$path")" = "$(field "$line" 5)" ] || die 6 "${path#"$root"} did not verify after the restore; the kept copy is still at ${path#"$root"}$suffix"
  done <<< "$files"
  while IFS= read -r line; do rm -f "$(field "$line" 2)$suffix"; done <<< "$files"
  say "rolled back: owner $(short "$OWNER_OLD") and runner $(short "$RUNNER_OLD") (talkback and the Dante outputs matrix are gone from the page until the owner is installed again)"
  restart
  exit 0
fi

# install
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

[ -n "$OWNER_NEW" ] && [ -n "$RUNNER_NEW" ] || die 8 "the new binaries' hashes are not pinned (OWNER_NEW, RUNNER_NEW are empty); nothing changed"
[ "$(sha "$here/owner-txtalk.sha256")" = "$manifest_sha256" ] || die 5 "owner-txtalk.sha256 is not the list this script pins ($(short "$manifest_sha256")); stage the bundle again; nothing changed"
while read -r want path; do
  [ -n "$want" ] || continue
  [ "$(sha "$here/$path")" = "$want" ] || die 5 "$path in the bundle is not $(short "$want"); stage the bundle again; nothing changed"
done < "$here/owner-txtalk.sha256"
while IFS= read -r line; do
  src=$(field "$line" 3); new=$(field "$line" 4)
  [ -f "$src" ] || die 3 "no ${src#"$here/"}: run ./build-owner-txtalk.sh first; nothing changed"
  [ "$(sha "$src")" = "$new" ] || die 5 "${src#"$here/"} is $(short "$(sha "$src")"), not the pinned $(short "$new") (another build, or another source list); nothing changed"
done <<< "$files"

"$systemctl" stop "$unit"
undo=.tx-talkback-undo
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
install-owner-txtalk: next, the access bundle (web / applier 1.16.0, install-access.sh), then
  install-dante-tx32.sh for 32 transmit channels. To accept (an owner change: the audio path's
  full battery): the DANTETX and MONITOR lines above, health control.danteTx.available and
  control.monitor.talkback; the 32f noise probe, 4x800 loaded impulses and the 600 s 16ch soak.
  Anything wrong: sudo $0 rollback (after install-dante-tx32.sh rollback and install-access.sh rollback)
EOF
