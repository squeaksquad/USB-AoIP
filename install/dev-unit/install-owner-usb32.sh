#!/bin/bash
# install-owner-usb32.sh install|rollback|status
#
# For the development unit: the owner half of the USB 32 x 32 switch
# (install/dev-unit/USB32.md, install steps 1 and 2). Three files move together:
#   /usr/local/libexec/usb16x16-dante/usb16x16-dante-owner  201667ed -> e30b5639
#   /usr/local/libexec/usb16x16-dante/usb16x16-dante-start  dc0db95a -> the wrapper with
#        USB_CHANNELS, PRIME_ANCHOR, TIE_PITCH and STARVE_FLOOR (WRAPPER_NEW)
#   /etc/usb16x16/dante/transport.conf  6818176f (transport-idlephase.conf) ->
#        transport-usb32.conf: the same plus USB_CHANNELS=32, PRIME_ANCHOR=1,
#        TIE_PITCH=1, STARVE_FLOOR=41 (the settings 32 x 32 was measured with)
# The replaced files are kept beside them as *.pre-usb32. The runner
# (e7e9fcb6) is not touched.
#
# `install` does NOT restart usb16x16-dante. The running owner keeps running
# 16 wide on the 16-wide gadget (a file replaced under it changes nothing for
# the process); the wrapper reads transport.conf only when the owner starts,
# and the next step, `sudo ./install-usb32-gadget.sh install`, stops the owner,
# makes the gadget 32 wide and starts the owner on it. That step's gate (USB_CHANNELS=32,
# a wrapper that knows the key, an owner that knows --usb-channels) is what
# this installs. Run it at once: anything that restarts the owner in between
# (an Apply from the page, the start check, a reboot) starts it 32 wide on the
# 16-wide gadget, and the endpoint's USB half stays closed until the gadget
# step. If the gadget is already 32 wide (installed with --force-owner-later),
# this still installs and says to restart the owner.
#
# Rollback order (USB32.md): the access bundle, then USB_CHANNELS=16 (or the
# key removed) in transport.conf, then install-usb32-gadget.sh rollback, then
# this. `rollback` refuses while the gadget is 32 wide (the 20-usb-aoip-32x32
# drop-in, the usb32 u_audio.ko or a 32-wide gadget in configfs): owner
# 201667ed opens the gadget 16 wide only. It takes transport.conf as this
# installed it or with only the USB_CHANNELS line changed or removed, puts the
# three files back and restarts usb16x16-dante (the gadget rollback started
# e30b5639 16 wide; nothing else would bring 201667ed back).
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
root=${USB_AOIP_TEST_ROOT:-}            # tests only: a directory standing in for /
systemctl=${USB_AOIP_TEST_SYSTEMCTL:-systemctl}
journalctl=${USB_AOIP_TEST_JOURNALCTL:-journalctl}
settle=${USB_AOIP_TEST_SETTLE:-12}
suffix=.pre-usb32
unit=usb16x16-dante.service
libexec=$root/usr/local/libexec/usb16x16-dante
owner_path=$libexec/usb16x16-dante-owner
start_path=$libexec/usb16x16-dante-start
transport_path=$root/etc/usb16x16/dante/transport.conf
u_audio_path=$root/lib/modules/6.18.34+rpt-rpi-2712/updates/usb-16x16/u_audio.ko
dropin_usb32=$root/etc/systemd/system/usb-16x16.service.d/20-usb-aoip-32x32.conf
gadget_fn=$root/sys/kernel/config/usb_gadget/usb-aoip/functions/uac2.usb0
monitor_status=$root/run/usb16x16-dante/monitor.status
manifest_sha256=@MANIFEST@

# The new files: the owner built on the unit by build-owner-usb32.sh from this
# list (the candidate ~/usb-16x16-work/dante-mode/owner/usb16x16-dante-owner-anchor3
# is the same bytes), the wrapper and transport.conf from dante/service/.
OWNER_NEW=e30b5639085a276d29f3086791ee8acbaee3554683fbd57f8de7ca3e600d2563
WRAPPER_NEW=3b4f64f37f4ef014078ad4ca683c50f6801098ac004802bc15b502653692ab92
TRANSPORT_NEW=34356349717e13894a7b8d02dcf27943793c2da3decc67d4049e644d570480bb
# transport-usb32.conf without its USB_CHANNELS line: what rollback also takes.
TRANSPORT_NEW_BASE=c896f3ecffff9a3933af0758b14a29c197d7913dafd897beb09a844737f7816f
# What they replace (install-owner-txtalk.sh's 201667ed, install-dante-rx32.sh's
# dc0db95a, install-owner-idlephase.sh's transport-idlephase.conf).
OWNER_OLD=201667ed6314a8588f4173bec25721832ffcc076868c926e02fa392daca97145
WRAPPER_OLD=dc0db95ab6a6a29453f2b20c1cfd785e2835ca1dac97d1085fdf1ceead648469
TRANSPORT_OLD=6818176f2a7128264b453d985a1c0e3338f46bd5391c7fb5c4ffa1d426062948
# install-usb32-gadget.sh's U_AUDIO_NEW: installed, the gadget is 32 wide.
U_AUDIO_USB32=562792bd26f9952c0e090778042366f78677ebc1c1357bf28706790f5a4f63da

say()   { echo "install-owner-usb32: $*"; }
die()   { echo "install-owner-usb32: $2" >&2; exit "$1"; }
sha()   { if [ ! -f "$1" ]; then echo -; elif [ ! -r "$1" ]; then echo unreadable; elif command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -c1-64; else shasum -a 256 "$1" | cut -c1-64; fi; }
short() { echo "$1" | cut -c1-8; }
rd()    { cat "$1" 2>/dev/null || echo -; }

for var in OWNER_NEW WRAPPER_NEW TRANSPORT_NEW TRANSPORT_NEW_BASE OWNER_OLD WRAPPER_OLD TRANSPORT_OLD U_AUDIO_USB32; do
  test_var=USB_AOIP_TEST_$var
  [ -n "${!test_var:-}" ] || continue
  [ -n "$root" ] || die 2 "$test_var is for the tests and is taken only with USB_AOIP_TEST_ROOT; unset it"
  if [ "${!test_var}" = EMPTY ]; then printf -v "$var" '%s' ''; else printf -v "$var" '%s' "${!test_var}"; fi
done

# name | installed path | bundle source | new hash | old hash | mode
files="owner|$owner_path|$here/out/usb16x16-dante-owner|$OWNER_NEW|$OWNER_OLD|755
wrapper|$start_path|$here/usb16x16-dante-start-transport|$WRAPPER_NEW|$WRAPPER_OLD|755
transport|$transport_path|$here/transport-usb32.conf|$TRANSPORT_NEW|$TRANSPORT_OLD|644"
field() { echo "$1" | cut -d'|' -f"$2"; }
# transport.conf without its USB_CHANNELS lines.
base_sha() { [ -r "$1" ] || { echo -; return; }; grep -v '^USB_CHANNELS=' "$1" | { if command -v sha256sum >/dev/null 2>&1; then sha256sum; else shasum -a 256; fi; } | cut -c1-64; }
state_of() {   # state_of NAME PATH NEW OLD
  local now; now=$(sha "$2")
  if [ "$now" = - ]; then echo absent
  elif [ "$now" = unreadable ]; then echo unreadable
  elif [ -n "$3" ] && [ "$now" = "$3" ]; then echo new
  elif [ "$now" = "$4" ]; then echo old
  elif [ "$1" = transport ] && [ -n "$TRANSPORT_NEW_BASE" ] && [ "$(base_sha "$2")" = "$TRANSPORT_NEW_BASE" ]; then echo "new, USB_CHANNELS=$(usb_channels | grep . || echo absent)"
  else echo "other ($(short "$now"))"; fi
}
active() { local s; s=$("$systemctl" is-active "$1" 2>/dev/null) || true; echo "${s:-inactive}"; }
usb_channels() { [ -r "$transport_path" ] || return 0; sed -n 's/^USB_CHANNELS=\(.*\)$/\1/p' "$transport_path" | tail -1; }
gadget_32() {   # prints why the gadget is (or is installed) 32 wide; fails if it is not
  local why=""
  [ -e "$dropin_usb32" ] && why="$why ${dropin_usb32#"$root"} present;"
  [ "$(sha "$u_audio_path")" = "$U_AUDIO_USB32" ] && why="$why u_audio.ko is the usb32 $(short "$U_AUDIO_USB32");"
  [ "$(rd "$gadget_fn/p_chmask")" = 4294967295 ] && why="$why the running gadget's p_chmask is 4294967295;"
  [ -n "$why" ] && echo "${why# }"
}
first_line() { [ -r "$1" ] && head -1 "$1" 2>/dev/null | cut -c1-60 || echo "-"; }

status() {
  local line path
  echo "  pins: owner $( [ -n "$OWNER_NEW" ] && short "$OWNER_NEW" || echo EMPTY ), wrapper $(short "$WRAPPER_NEW"), transport $(short "$TRANSPORT_NEW"); replace $(short "$OWNER_OLD") / $(short "$WRAPPER_OLD") / $(short "$TRANSPORT_OLD")"
  while IFS= read -r line; do
    path=$(field "$line" 2)
    printf '  %-56s %-24s kept: %s   bundle: %s\n' "${path#"$root"}" "$(state_of "$(field "$line" 1)" "$path" "$(field "$line" 4)" "$(field "$line" 5)")" \
      "$(short "$(sha "$path$suffix")")" "$(short "$(sha "$(field "$line" 3)")")"
  done <<< "$files"
  echo "  transport.conf USB_CHANNELS: $(usb_channels | grep . || echo 'absent (16)')"
  echo "  gadget: $(gadget_32 || echo '16 wide (no usb32 drop-in or module, configfs not 32 wide)')"
  printf '  %-56s %s\n' "${monitor_status#"$root"}" "$(first_line "$monitor_status")"
  for u in "$unit" usb-16x16.service usb16x16-dante-candidate.service usb16x16-dante-rate.service usb16x16-apply.service; do
    printf '  %-36s %s\n' "$u" "$(active "$u")"
  done
  echo "  order: this (no restart), then install-usb32-gadget.sh install at once, then install-access.sh (1.17.0);"
  echo "         roll back: access, USB_CHANNELS=16, install-usb32-gadget.sh rollback, this (install/dev-unit/USB32.md)"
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

restart() {
  local since; since=$(date +%s)
  "$systemctl" reset-failed "$unit" 2>/dev/null || true
  "$systemctl" start "$unit"
  sleep "$settle"
  echo "  $unit is $(active "$unit")"
  echo "  owner $(short "$(sha "$owner_path")"), start wrapper $(short "$(sha "$start_path")"), transport.conf $(short "$(sha "$transport_path")")"
  echo "  the owner's first lines:"
  "$journalctl" -u "$unit" --since "@$since" --no-pager -o cat 2>/dev/null | grep -E '^(OWNER|USBOPEN|MONITOR)' | head -4 | sed 's/^/    /' || true
}
place() {   # place SRC DEST MODE
  install -m "$3" "$1" "$2.new"
  [ -n "$root" ] || chown root:root "$2.new"
  mv -f "$2.new" "$2"
}

if [ "$mode" = rollback ]; then
  while IFS= read -r line; do
    name=$(field "$line" 1); path=$(field "$line" 2); old=$(field "$line" 5)
    [ "$(sha "$path$suffix")" = "$old" ] || die 3 "no verified ${path#"$root"}$suffix ($(short "$old")); nothing changed"
    case "$(state_of "$name" "$path" "$(field "$line" 4)" "$old")" in
      new|old|"new, USB_CHANNELS="*) ;;
      *) die 4 "${path#"$root"} is $(short "$(sha "$path")"), not what this installed or replaced$( [ "$name" = transport ] && echo " (only its USB_CHANNELS line may differ)") (see: $0 status); nothing changed" ;;
    esac
  done <<< "$files"
  if why=$(gadget_32); then
    die 4 "the gadget is 32 wide ($why) and owner $(short "$OWNER_OLD") opens it 16 wide only. Set USB_CHANNELS=16 in ${transport_path#"$root"}, run install-usb32-gadget.sh rollback, then this (install/dev-unit/USB32.md); nothing changed"
  fi
  "$systemctl" stop "$unit"
  while IFS= read -r line; do
    path=$(field "$line" 2)
    place "$path$suffix" "$path" "$(field "$line" 6)"
    [ "$(sha "$path")" = "$(field "$line" 5)" ] || die 6 "${path#"$root"} did not verify after the restore; the kept copy is still at ${path#"$root"}$suffix"
  done <<< "$files"
  while IFS= read -r line; do rm -f "$(field "$line" 2)$suffix"; done <<< "$files"
  say "rolled back: owner $(short "$OWNER_OLD"), start wrapper $(short "$WRAPPER_OLD"), transport.conf $(short "$TRANSPORT_OLD")"
  restart
  exit 0
fi

# install
change=""
while IFS= read -r line; do
  name=$(field "$line" 1); path=$(field "$line" 2)
  case "$(state_of "$name" "$path" "$(field "$line" 4)" "$(field "$line" 5)")" in
    new) ;;
    old)
      [ ! -e "$path$suffix" ] || [ "$(sha "$path$suffix")" = "$(field "$line" 5)" ] || die 5 "${path#"$root"}$suffix exists with another hash; nothing changed"
      change="$change $name" ;;
    *) die 4 "${path#"$root"} is $(short "$(sha "$path")"), not the $(short "$(field "$line" 5)") this replaces$( [ "$name" = transport ] && echo " (a USB_CHANNELS line added by hand? take it out: this bundle sets it)") (see: $0 status); nothing changed" ;;
  esac
done <<< "$files"
[ -n "$change" ] || { say "already installed"; status; exit 0; }

[ -n "$OWNER_NEW" ] && [ -n "$WRAPPER_NEW" ] && [ -n "$TRANSPORT_NEW" ] || die 8 "the new files' hashes are not pinned; nothing changed"
[ "$(sha "$here/owner-usb32.sha256")" = "$manifest_sha256" ] || die 5 "owner-usb32.sha256 is not the list this script pins ($(short "$manifest_sha256")); stage the bundle again; nothing changed"
while read -r want path; do
  [ -n "$want" ] || continue
  [ "$(sha "$here/$path")" = "$want" ] || die 5 "$path in the bundle is not $(short "$want"); stage the bundle again; nothing changed"
done < "$here/owner-usb32.sha256"
while IFS= read -r line; do
  src=$(field "$line" 3); new=$(field "$line" 4)
  [ -f "$src" ] || die 3 "no ${src#"$here/"}: run ./build-owner-usb32.sh first; nothing changed"
  [ "$(sha "$src")" = "$new" ] || die 5 "${src#"$here/"} is $(short "$(sha "$src")"), not the pinned $(short "$new") (another build, or another source list); nothing changed"
done <<< "$files"

# No stop, no restart: each file is replaced by a rename, which the running owner does not see.
undo=.usb32-undo
while IFS= read -r line; do
  path=$(field "$line" 2)
  cp -p "$path" "$path$undo"
done <<< "$files"
fail() {
  while IFS= read -r line; do
    path=$(field "$line" 2); place "$path$undo" "$path" "$(field "$line" 6)"; rm -f "$path$undo"
    [[ " $change " == *" $(field "$line" 1) "* ]] && rm -f "$path$suffix"
  done <<< "$files"
  die 7 "$1; what was installed before was put back (the owner was not restarted)"
}
while IFS= read -r line; do
  name=$(field "$line" 1); path=$(field "$line" 2); mode_bits=$(field "$line" 6)
  [[ " $change " == *" $name "* ]] || continue
  [ -e "$path$suffix" ] || install -m "$mode_bits" "$path" "$path$suffix"
  [ -n "$root" ] || chown root:root "$path$suffix"
  place "$(field "$line" 3)" "$path" "$mode_bits"
  [ "$(sha "$path")" = "$(field "$line" 4)" ] || fail "${path#"$root"} did not verify"
done <<< "$files"
while IFS= read -r line; do rm -f "$(field "$line" 2)$undo"; done <<< "$files"
say "installed:$change; what was replaced is kept as *$suffix; $unit was not restarted ($(active "$unit"))"
if why=$(gadget_32); then
  cat <<EOF
install-owner-usb32: the gadget is already 32 wide ($why): the running owner cannot open it.
  Start the new owner on it now: sudo systemctl restart $unit
EOF
else
  cat <<EOF
install-owner-usb32: next, at once: sudo ./install-usb32-gadget.sh install (it stops the owner, makes the
  gadget 32 wide and starts the owner 32 wide on it), then the access bundle 1.17.0. Until then the
  running owner is 201667ed, 16 wide; anything that restarts it starts e30b5639 32 wide on the 16-wide
  gadget with the USB half closed. To go back before the gadget step: sudo $0 rollback
EOF
fi
