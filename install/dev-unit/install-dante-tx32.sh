#!/bin/bash
# Open the Inferno playback PCM on audio-dev to 32 Dante transmit channels:
#   /etc/usb16x16/dante/asound-inferno-owner.conf    TX_CHANNELS "16" -> "32"
#
# Everything else stays: same start wrapper (dc0db95a already reads TX_CHANNELS
# 1..32 and passes --dante-tx-channels 32), same owner binary (must carry
# "usb16x16 dante-tx v1"), same NAME / DEVICE_ID / STATE_ID so Inferno keeps
# its saved subscriptions across the restart. Keep the pre-tx32 config and a
# copy of the saved Inferno state directory at *.pre-tx32 so rollback puts
# them back byte for byte.
#
# Usage:
#   sudo bash install/dev-unit/install-dante-tx32.sh [install | rollback | status]
set -euo pipefail

mode=${1:-install}
case "$mode" in
  install|rollback|status) ;;
  *) echo "usage: $0 [install|rollback|status]" >&2; exit 2 ;;
esac

root=${USB_AOIP_TEST_ROOT-}
sys() { "${USB_AOIP_TEST_SYSTEMCTL:-systemctl}" "$@"; }
settle=${USB_AOIP_TEST_SETTLE:-2}

inferno_path=$root/etc/usb16x16/dante/asound-inferno-owner.conf
owner_conf=$root/etc/usb16x16/dante/owner.conf
owner_path=$root/usr/local/libexec/usb16x16-dante/usb16x16-dante-owner
start_path=$root/usr/local/libexec/usb16x16-dante/usb16x16-dante-start
state_dir=$root/var/lib/usb16x16-dante/inferno_aoip/5553423136783136
status_path=$root/run/usb16x16-dante/dante-tx.status
suffix=.pre-tx32
unit=usb16x16-dante.service

# The transport wrapper already handles TX_CHANNELS 1..32 (--dante-tx-channels).
WRAPPER_NEW=dc0db95ab6a6a29453f2b20c1cfd785e2835ca1dac97d1085fdf1ceead648469
MARK="usb16x16 dante-tx v1"

say()  { echo "dante-tx32: $*"; }
die()  { code=$1; shift; echo "dante-tx32: REFUSED: $*" >&2; exit "$code"; }
fail() { echo "dante-tx32: FAILED: $*" >&2; exit 6; }
sha()  {
  if [ ! -e "$1" ]; then echo -; return; fi
  if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -c1-64
  else shasum -a 256 "$1" | cut -c1-64; fi
}
short() { printf '%s' "${1:0:8}"; }

tx_of() {
  [ -r "$1" ] || { echo ""; return; }
  sed -n 's/^[[:space:]]*TX_CHANNELS[[:space:]]*"\{0,1\}\([0-9][0-9]*\)"\{0,1\}[[:space:]]*$/\1/p' "$1" | tail -1
}
rate_of_inferno() {
  [ -r "$1" ] || { echo ""; return; }
  sed -n 's/^[[:space:]]*SAMPLE_RATE[[:space:]]*"\{0,1\}\([0-9][0-9]*\)"\{0,1\}[[:space:]]*$/\1/p' "$1" | tail -1
}
rate_of_conf() {
  [ -r "$1" ] || { echo ""; return; }
  sed -n 's/^[[:space:]]*RATE=//p' "$1" | tail -1
}
# systemctl prints the state and also exits non-zero for anything but active:
# take what it printed, and call a unit it says nothing about inactive.
unit_state() { local s; s=$(sys is-active "$1" 2>/dev/null) || true; echo "${s:-inactive}"; }
status_playback() {
  [ -r "$status_path" ] || { echo ""; return; }
  sed -n 's/^playback //p' "$status_path" | tail -1
}

if [ "$mode" = status ]; then
  owner_has=no
  [ -r "$owner_path" ] && LC_ALL=C grep -aFq "$MARK" "$owner_path" && owner_has=yes
  ws=$(sha "$start_path")
  say "status:"
  echo "  owner:   ${owner_path#"$root"} $([ "$owner_has" = yes ] && echo "knows the Dante TX map" || echo "no Dante TX map")"
  echo "  wrapper: ${start_path#"$root"} $([ "$ws" = "$WRAPPER_NEW" ] && echo "new ($(short "$ws"))" || echo "other ($(short "$ws"))")"
  echo "  config:  ${inferno_path#"$root"} TX_CHANNELS=$(tx_of "$inferno_path")"
  echo "  kept:    $([ -e "$inferno_path$suffix" ] && echo "present (*$suffix)" || echo "none")"
  echo "  unit:    $(unit_state "$unit"), dante-tx.status playback=$(status_playback || echo -)"
  echo "  pins:    start wrapper $(short "$WRAPPER_NEW"); config TX_CHANNELS \"32\" (old \"16\")"
  exit 0
fi

[ -n "$root" ] || [ "$(id -u)" = 0 ] || die 1 "must run as root"
[ "$(unit_state usb16x16-dante-candidate.service)" = inactive ] || die 2 "usb16x16-dante-candidate is running; stop it first"
[ "$(unit_state usb16x16-apply.service)" = inactive ] || die 2 "usb16x16-apply is running an operation; retry once it settles"

if [ "$mode" = rollback ]; then
  [ -f "$inferno_path$suffix" ] || die 3 "no ${inferno_path#"$root"}$suffix; nothing installed or already rolled back"
  [ "$(tx_of "$inferno_path$suffix")" = 16 ] || die 3 "${inferno_path#"$root"}$suffix does not have TX_CHANNELS \"16\"; nothing changed"
  was_active=$(unit_state "$unit")
  if [ "$was_active" = active ]; then
    sys stop "$unit" || fail "could not stop $unit"
  fi
  cp -p "$inferno_path$suffix" "$inferno_path.restoring"
  chmod 644 "$inferno_path.restoring"
  mv -f "$inferno_path.restoring" "$inferno_path"
  if [ -d "$state_dir$suffix" ]; then
    rm -rf "$state_dir"
    mv "$state_dir$suffix" "$state_dir"
  fi
  rm -f "$inferno_path$suffix"
  [ "$(tx_of "$inferno_path")" = 16 ] || fail "the restore did not verify TX_CHANNELS \"16\"; kept copy untouched if present"
  if [ "$was_active" = active ]; then
    sys start "$unit" || fail "could not start $unit after rollback"
    if [ "$settle" != 0 ]; then sleep "$settle"; fi
    [ "$(unit_state "$unit")" = active ] || fail "$unit is not active after rollback"
  fi
  if [ -z "$root" ] || [ -n "${USB_AOIP_TEST_CHECK_STATUS:-}" ]; then
    for _ in 1 2 3 4 5 6 7 8 9 10; do
      [ "$(status_playback)" = 16 ] && break
      [ "$settle" = 0 ] || sleep 1
    done
    [ "$(status_playback)" = 16 ] || fail "dante-tx.status did not report playback 16 after rollback (got '$(status_playback)')"
  fi
  say "rolled back: TX_CHANNELS \"16\""
  exit 0
fi

# --- install
[ -r "$owner_path" ] || die 3 "missing ${owner_path#"$root"}"
LC_ALL=C grep -aFq "$MARK" "$owner_path" || die 4 "${owner_path#"$root"} has no Dante TX map ($MARK); update the owner first"
[ "$(sha "$start_path")" = "$WRAPPER_NEW" ] || die 4 "${start_path#"$root"} is $(short "$(sha "$start_path")"), not the $(short "$WRAPPER_NEW") wrapper with TX_CHANNELS support"
[ -r "$inferno_path" ] || die 3 "missing ${inferno_path#"$root"}"

conf_rate=$(rate_of_conf "$owner_conf")
[ -z "$conf_rate" ] || [ "$conf_rate" = 48000 ] || die 4 "${owner_conf#"$root"} has RATE=$conf_rate, not 48000; switch back to 48 kHz first"
inf_rate=$(rate_of_inferno "$inferno_path")
[ "$inf_rate" = 48000 ] || die 4 "${inferno_path#"$root"} has SAMPLE_RATE \"$inf_rate\", not 48000; nothing changed"

tx_now=$(tx_of "$inferno_path")
if [ "$tx_now" = 32 ] && [ -e "$inferno_path$suffix" ]; then
  say "already installed: TX_CHANNELS \"32\""
  exit 0
fi
[ ! -e "$inferno_path$suffix" ] && [ ! -e "$state_dir$suffix" ] || die 4 "${inferno_path#"$root"}$suffix exists already; inspect or rollback first"
[ "$tx_now" = 16 ] || die 4 "${inferno_path#"$root"} has TX_CHANNELS \"$tx_now\", not \"16\"; nothing changed"

was_active=$(unit_state "$unit")
if [ "$was_active" = active ]; then
  sys stop "$unit" || fail "could not stop $unit"
fi

cp -p "$inferno_path" "$inferno_path$suffix"
if [ -d "$state_dir" ]; then
  cp -a "$state_dir" "$state_dir$suffix"
fi

sed 's/^\([[:space:]]*TX_CHANNELS[[:space:]]*\)"\{0,1\}16"\{0,1\}[[:space:]]*$/\1"32"/' "$inferno_path$suffix" > "$inferno_path.next"
chmod 644 "$inferno_path.next"
mv -f "$inferno_path.next" "$inferno_path"
[ "$(tx_of "$inferno_path")" = 32 ] || fail "the new config did not verify TX_CHANNELS \"32\""

if [ "$was_active" = active ]; then
  sys start "$unit" || fail "could not start $unit; run '$0 rollback' to restore"
  if [ "$settle" != 0 ]; then sleep "$settle"; fi
  [ "$(unit_state "$unit")" = active ] || fail "$unit is not active; run '$0 rollback' to restore"
fi

if [ -z "$root" ] || [ -n "${USB_AOIP_TEST_CHECK_STATUS:-}" ]; then
  for _ in 1 2 3 4 5 6 7 8 9 10; do
    [ "$(status_playback)" = 32 ] && break
    [ "$settle" = 0 ] || sleep 1
  done
  [ "$(status_playback)" = 32 ] || fail "dante-tx.status did not report playback 32 (got '$(status_playback)')"
fi

say "installed: TX_CHANNELS \"32\"; kept copy at *$suffix$( [ -d "$state_dir$suffix" ] && echo ", saved subscriptions at ${state_dir#"$root"}$suffix")"
cat <<EOF
dante-tx32: next:
  - In the Web UI: /api/health reports device.danteTx=32, Status "To the network" shows 32 channels, and Processor -> Routing opens the 16x32 Dante outputs matrix.
  - Roll back with: sudo $0 rollback
EOF
