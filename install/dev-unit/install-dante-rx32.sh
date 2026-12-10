#!/bin/bash
# install-dante-rx32.sh install|rollback|status
#
# For the development unit (the author's Pi): open the Dante receive side 32
# channels wide (Milestone D2). Two files change, together or not at all, and
# Inferno's saved subscriptions are kept:
#
#   /etc/usb16x16/dante/asound-inferno-owner.conf   RX_CHANNELS "16" -> "32", the one line
#   /usr/local/libexec/usb16x16-dante/usb16x16-dante-start   203c6fa5 -> WRAPPER_NEW,
#                    dante/service/usb16x16-dante-start-transport: reads RX_CHANNELS and
#                    TX_CHANNELS from that config and passes --dante-rx-channels 32 to the
#                    owner (at 16 its command line is 203c6fa5's)
#   /var/lib/usb16x16-dante/inferno_aoip/<STATE_ID>/   copied whole before the flip and put
#                    back by rollback: Inferno drops the saved subscriptions of receive
#                    channels 17-32 when it next starts 16 wide
#
# What is replaced is kept beside it as *.pre-rx32. The owner is not changed here: the
# installed one must already know the host's return selector (its binary holds
# 'usb16x16 usb-return v1'), or the computer could only ever hear receive channels 1-16
# and the page could not choose; install refuses otherwise. 48 kHz only: the rate is not
# moved while this changes the receive width.
#
# Acceptance: an Inferno config change is an audio-path change: the full battery (four
# loaded 800-impulse runs and a ten-minute sixteen-channel soak) at 48 kHz, with the USB
# return at its identity (receive 1-16) and then with a map that takes 17-32.
#
#   sudo ./install-dante-rx32.sh install
#   sudo ./install-dante-rx32.sh rollback
#        ./install-dante-rx32.sh status       read-only
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
root=${USB_AOIP_TEST_ROOT:-}            # tests only: a directory standing in for /
systemctl=${USB_AOIP_TEST_SYSTEMCTL:-systemctl}
settle=${USB_AOIP_TEST_SETTLE:-12}
suffix=.pre-rx32
unit=usb16x16-dante.service
libexec=$root/usr/local/libexec/usb16x16-dante
owner_path=$libexec/usb16x16-dante-owner
start_path=$libexec/usb16x16-dante-start
dante_etc=$root/etc/usb16x16/dante
inferno_path=$dante_etc/asound-inferno-owner.conf
owner_conf=$dante_etc/owner.conf
state_root=$root/var/lib/usb16x16-dante/inferno_aoip
mark='usb16x16 usb-return v1'

# The wrapper this installs: beside this script in a bundle (service/), or the repository's.
wrapper_src=$here/service/usb16x16-dante-start-transport
[ -f "$wrapper_src" ] || wrapper_src=$here/../../dante/service/usb16x16-dante-start-transport
WRAPPER_NEW=dc0db95ab6a6a29453f2b20c1cfd785e2835ca1dac97d1085fdf1ceead648469
# What it replaces: install-owner-idlephase.sh's WRAPPER_NEW (accepted 2026-11-24).
WRAPPER_OLD=203c6fa54df5989286a52e52ab3e7ee291d4ef24cdfa48c389172bb895baf99f

say()   { echo "install-dante-rx32: $*"; }
die()   { echo "install-dante-rx32: $2" >&2; exit "$1"; }
sha()   { if [ ! -f "$1" ]; then echo -; elif command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -c1-64; else shasum -a 256 "$1" | cut -c1-64; fi; }
short() { echo "$1" | cut -c1-8; }
active() { "$systemctl" is-active "$1" 2>/dev/null || true; }

# RX_CHANNELS as the config has it: 16, 32, or something else.
rx_of() { sed -n 's/^[[:space:]]*RX_CHANNELS "\([^"]*\)"[[:space:]]*$/\1/p' "$1" 2>/dev/null | tr '\n' ' ' | sed 's/ $//'; }
state_id() { sed -n 's/^[[:space:]]*STATE_ID "\([0-9a-f]*\)"[[:space:]]*$/\1/p' "$inferno_path" 2>/dev/null | head -1; }
rate_of() {
  local inferno owner
  inferno=$(sed -n 's/^[[:space:]]*SAMPLE_RATE "\([0-9]*\)".*/\1/p' "$inferno_path" 2>/dev/null | head -1)
  owner=$(sed -n 's/^RATE=\([0-9]*\)$/\1/p' "$owner_conf" 2>/dev/null | tail -1)
  echo "${inferno:-?}/${owner:-48000}"
}
owner_knows() { [ -f "$owner_path" ] && grep -qaF -- "$mark" "$owner_path"; }
wrapper_state() {
  local now; now=$(sha "$start_path")
  if [ "$now" = "$WRAPPER_NEW" ]; then echo new; elif [ "$now" = "$WRAPPER_OLD" ]; then echo old; elif [ "$now" = - ]; then echo absent; else echo "other ($(short "$now"))"; fi
}
config_state() {
  case "$(rx_of "$inferno_path")" in 32) echo new ;; 16) echo old ;; '') echo "absent" ;; *) echo "other ($(rx_of "$inferno_path"))" ;; esac
}

status() {
  local id; id=$(state_id)
  echo "  pins: start wrapper $(short "$WRAPPER_NEW") (old $(short "$WRAPPER_OLD")); config RX_CHANNELS \"32\" (old \"16\")"
  printf '  %-52s %-14s kept: %s\n' "${inferno_path#"$root"}" "$(config_state)" "$( [ -f "$inferno_path$suffix" ] && echo "RX_CHANNELS \"$(rx_of "$inferno_path$suffix")\"" || echo - )"
  printf '  %-52s %-14s kept: %s   source: %s\n' "${start_path#"$root"}" "$(wrapper_state)" "$(short "$(sha "$start_path$suffix")")" "$(short "$(sha "$wrapper_src")")"
  printf '  %-52s %s\n' "${owner_path#"$root"}" "$(owner_knows && echo "knows the USB return selector" || echo "has NO USB return selector")"
  printf '  %-52s %s\n' "saved subscriptions (${id:-no STATE_ID})" "$( [ -n "$id" ] && [ -d "$state_root/$id$suffix" ] && echo "kept as $id$suffix" || echo "none kept")"
  printf '  %-52s %s\n' "rate (Inferno / owner.conf)" "$(rate_of)"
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

[ "$(active usb16x16-dante-candidate.service)" != active ] || die 4 "usb16x16-dante-candidate is running; stop it first (sudo usb16x16-dante-candidate stop); nothing changed"
for u in usb16x16-dante-rate.service usb16x16-apply.service; do
  case "$(active "$u")" in
    active|activating|deactivating|reloading) die 4 "$u is running an operation; try again when it has finished; nothing changed" ;;
  esac
done
[ "$(rate_of)" = 48000/48000 ] || die 4 "the unit runs at $(rate_of) (Inferno / owner.conf), not 48000: change the receive width at 48 kHz only; nothing changed"
id=$(state_id)
[ -n "$id" ] || die 3 "${inferno_path#"$root"} has no STATE_ID: not the config this changes; nothing changed"
state_dir=$state_root/$id

place() {   # place SOURCE DESTINATION MODE: a temporary file and a rename
  install -m "$3" "$1" "$2.new"
  [ -n "$root" ] || chown root:root "$2.new"
  mv -f "$2.new" "$2"
}
restart() {
  "$systemctl" reset-failed "$unit" 2>/dev/null || true
  "$systemctl" start "$unit"
  sleep "$settle"
  echo "  $unit is $(active "$unit")"
  echo "  RX_CHANNELS \"$(rx_of "$inferno_path")\", start wrapper $(short "$(sha "$start_path")")"
}

if [ "$mode" = rollback ]; then
  [ "$(config_state)" = new ] || die 3 "${inferno_path#"$root"} has RX_CHANNELS \"$(rx_of "$inferno_path")\", not the \"32\" this installs (see: $0 status); nothing changed"
  [ "$(wrapper_state)" = new ] || die 3 "${start_path#"$root"} is $(short "$(sha "$start_path")"), not the $(short "$WRAPPER_NEW") this installs (see: $0 status); nothing changed"
  [ -f "$inferno_path$suffix" ] && [ "$(rx_of "$inferno_path$suffix")" = 16 ] || die 3 "no kept ${inferno_path#"$root"}$suffix with RX_CHANNELS \"16\"; nothing changed"
  [ "$(sha "$start_path$suffix")" = "$WRAPPER_OLD" ] || die 3 "no verified ${start_path#"$root"}$suffix ($(short "$WRAPPER_OLD")); nothing changed"
  "$systemctl" stop "$unit"
  place "$inferno_path$suffix" "$inferno_path" 644
  place "$start_path$suffix" "$start_path" 755
  [ "$(rx_of "$inferno_path")" = 16 ] && [ "$(sha "$start_path")" = "$WRAPPER_OLD" ] || die 6 "the restore did not verify; the kept copies are still at *$suffix"
  if [ -d "$state_dir$suffix" ]; then
    # The subscriptions as they were at 16, before Inferno ran 32 wide.
    rm -rf "$state_dir.rx32-rollback"
    [ ! -e "$state_dir" ] || mv "$state_dir" "$state_dir.rx32-rollback"
    cp -a "$state_dir$suffix" "$state_dir"
    rm -rf "$state_dir.rx32-rollback" "$state_dir$suffix"
    say "saved subscriptions put back from ${state_dir#"$root"}$suffix"
  else
    say "no saved subscriptions were kept (there were none at install); the current ones stay"
  fi
  rm -f "$inferno_path$suffix" "$start_path$suffix"
  usb_ret=$root/var/lib/usb16x16-apply/usb-return
  if [ -f "$usb_ret" ] && grep -Eq '(^|[[:space:]])(1[6-9]|2[0-9]|3[01])([[:space:]]|$)' "$usb_ret"; then
    rm -f "$usb_ret"
    say "cleared ${usb_ret#"$root"} (it referenced Dante receive channels 17-32; USB 1-16 return to Dante 1-16)"
  fi
  say "rolled back: RX_CHANNELS \"16\", start wrapper $(short "$WRAPPER_OLD")"
  restart
  exit 0
fi

# install
[ -f "$wrapper_src" ] || die 3 "no start wrapper to install (service/usb16x16-dante-start-transport); nothing changed"
[ "$(sha "$wrapper_src")" = "$WRAPPER_NEW" ] || die 5 "${wrapper_src} is $(short "$(sha "$wrapper_src")"), not the pinned $(short "$WRAPPER_NEW"); nothing changed"
owner_knows || die 4 "${owner_path#"$root"} has no USB return selector ('$mark' is not in it): install an owner built from the Milestone D2 source first; nothing changed"
cs=$(config_state) ws=$(wrapper_state)
if [ "$cs" = new ] && [ "$ws" = new ]; then say "already installed"; status; exit 0; fi
[ "$cs" = old ] || die 4 "${inferno_path#"$root"} has RX_CHANNELS \"$(rx_of "$inferno_path")\", not the one \"16\" line this changes (see: $0 status); nothing changed"
[ "$ws" = old ] || die 4 "${start_path#"$root"} is $(short "$(sha "$start_path")"), not the $(short "$WRAPPER_OLD") this replaces (see: $0 status); nothing changed"
for kept in "$inferno_path$suffix" "$start_path$suffix" "$state_dir$suffix"; do
  [ ! -e "$kept" ] || die 5 "${kept#"$root"} exists already (a half-made install?); look at it, remove it, and run again; nothing changed"
done

"$systemctl" stop "$unit"
fail() {
  [ ! -f "$inferno_path$suffix" ] || place "$inferno_path$suffix" "$inferno_path" 644
  [ ! -f "$start_path$suffix" ] || place "$start_path$suffix" "$start_path" 755
  rm -f "$inferno_path$suffix" "$start_path$suffix"; rm -rf "$state_dir$suffix"
  restart || true
  die 7 "$1; what was installed before was put back"
}
cp -p "$inferno_path" "$inferno_path$suffix" || fail "could not back up ${inferno_path#"$root"}"
cp -p "$start_path" "$start_path$suffix" || fail "could not back up ${start_path#"$root"}"
[ ! -d "$state_dir" ] || cp -a "$state_dir" "$state_dir$suffix" || fail "could not back up ${state_dir#"$root"}"
sed 's/^\([[:space:]]*RX_CHANNELS\) "16"[[:space:]]*$/\1 "32"/' "$inferno_path$suffix" > "$inferno_path.rx32"
place "$inferno_path.rx32" "$inferno_path" 644
rm -f "$inferno_path.rx32"
[ "$(rx_of "$inferno_path")" = 32 ] || fail "RX_CHANNELS did not become \"32\""
[ "$(diff "$inferno_path$suffix" "$inferno_path" | grep -c '^[<>]')" = 2 ] || fail "the config changed by more than its RX_CHANNELS line"
place "$wrapper_src" "$start_path" 755
[ "$(sha "$start_path")" = "$WRAPPER_NEW" ] || fail "the start wrapper did not verify"
say "installed: RX_CHANNELS \"32\" and start wrapper $(short "$WRAPPER_NEW"); what was replaced is kept as *$suffix$( [ -d "$state_dir$suffix" ] && echo ", the saved subscriptions as ${state_dir#"$root"}$suffix")"
restart
[ "$(active "$unit")" = active ] || die 7 "$unit is not active (journalctl -u $unit -n 40); to go back: sudo $0 rollback"
cat <<EOF
install-dante-rx32: to accept this (an Inferno config change: the audio path's full battery at 48 kHz):
  1. journalctl -u $unit: the Inferno capture opened with channels=32, a "USBRETURN first" line
     with capture=32; Dante Controller shows 32 receive channels on the device.
  2. From the Mac: the noise probe at 32, four loaded 800-impulse runs and the ten-minute
     sixteen-channel soak (dante/measure-candidate.sh), with the USB return at receive 1-16.
  3. The same soak with a USB return map that takes receive 17-32.
  Anything wrong: sudo $0 rollback
EOF
