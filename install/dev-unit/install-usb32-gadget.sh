#!/bin/bash
# install-usb32-gadget.sh install|rollback [--force-owner-later] | status
#
# For the development unit: the USB-AoIP gadget becomes 32 x 32 under the same
# name (operator DECIDED 2026-12-11: "32 x 32 replaces the 16-channel USB-AoIP
# device (one device, the same name)"). Four files move together:
#   u_audio.ko     ed539ca8 -> 562792bd  } updates/usb-16x16/, kernel/build-usb32.sh's
#   usb_f_uac2.ko  505c6ad0 -> 9e62451d  } build/usb32/ (channels32 + hb624 + in-close20)
#   /usr/local/sbin/setup-usb-aoip-32x32                    new (gadget/)
#   /etc/systemd/system/usb-16x16.service.d/20-usb-aoip-32x32.conf  new (gadget/)
# The replaced modules are kept beside them as *.pre-usb32. setup-usb-aoip
# (65d26567) and 10-usb-aoip.conf (91449df9) are checked and never written: the
# new drop-in sorts after the old one and overrides it, so removing it is the
# gadget half of the rollback. The two modules change u_audio's export CRCs and
# load only together. The protected baseline is not touched.
#
# Run with sudo from the staging directory (~/usb-16x16-work/gadget-usb32/),
# which holds this script, setup-usb-aoip-32x32, 20-usb-aoip-32x32.conf and
# build/usb32/ from build-usb32.sh. Every file is checked against a pin first.
#
# Why the owner gates this: the installed owner opens the gadget PCM 16 wide,
# and a 32-wide gadget refuses those hw_params, so the endpoint's USB half would
# not open. An owner started with --usb-channels 32 (start wrapper key
# USB_CHANNELS=32 in /etc/usb16x16/dante/transport.conf) is the one that can.
# `install` therefore refuses unless transport.conf's USB_CHANNELS is 32, the
# installed start wrapper knows the key and the installed owner knows
# --usb-channels; `rollback` refuses while USB_CHANNELS is 32 (the 16-wide
# gadget would refuse that owner). The wrapper reads the key only when the owner
# starts, and this script stops usb16x16-dante before the swap and starts it
# after, so setting the key without a restart just before is a clean switch.
# --force-owner-later skips the gate, for an operator who accepts the endpoint's
# USB half staying closed until the owner side is changed.
#
# Refused, nothing changed: modules or gadget files other than the pinned ones,
# loaded modules other than the installed pair, USB not configured/high-speed
# before, the hand-run experiment gadget (setup-usb-aoip-32: /run/usb-aoip-32 or
# configfs usb-aoip-32), and usb16x16-dante-candidate, usb16x16-aes67,
# usb16x16-apply or usb16x16-dante-rate running. After the swap the gadget must
# come back configured/high-speed with masks 4294967295, bInterval 1 and the four
# rates within 20 s (rollback: 65535, 0), or what was there before is put back.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
root=${USB_AOIP_TEST_ROOT:-}            # tests only: a directory standing in for /
systemctl=${USB_AOIP_TEST_SYSTEMCTL:-systemctl}
modprobe=${USB_AOIP_TEST_MODPROBE:-/usr/sbin/modprobe}
rmmod=${USB_AOIP_TEST_RMMOD:-/usr/sbin/rmmod}
depmod=${USB_AOIP_TEST_DEPMOD:-/usr/sbin/depmod}
tick=${USB_AOIP_TEST_TICK:-1}           # seconds between polls
wait_polls=${USB_AOIP_TEST_POLLS:-20}
suffix=.pre-usb32
kernel_release=6.18.34+rpt-rpi-2712
updates=$root/lib/modules/$kernel_release/updates/usb-16x16
u_audio_path=$updates/u_audio.ko
f_uac2_path=$updates/usb_f_uac2.ko
setup_old_path=$root/usr/local/sbin/setup-usb-aoip
setup_new_path=$root/usr/local/sbin/setup-usb-aoip-32x32
dropin_dir=$root/etc/systemd/system/usb-16x16.service.d
dropin_old_path=$dropin_dir/10-usb-aoip.conf
dropin_new_path=$dropin_dir/20-usb-aoip-32x32.conf
transport=$root/etc/usb16x16/dante/transport.conf
start_wrapper=$root/usr/local/libexec/usb16x16-dante/usb16x16-dante-start
owner=$root/usr/local/libexec/usb16x16-dante/usb16x16-dante-owner
marker=$root/run/usb-aoip-32
udc=$root/sys/class/udc/1000480000.usb
configfs=$root/sys/kernel/config/usb_gadget
fn=$configfs/usb-aoip/functions/uac2.usb0
unit=usb-16x16.service
dante=usb16x16-dante.service
rates=48000,44100,88200,96000

# The modules (kernel/build-usb32.sh pins the same) and their srcversions, u_audio/usb_f_uac2.
U_AUDIO_NEW=562792bd26f9952c0e090778042366f78677ebc1c1357bf28706790f5a4f63da
F_UAC2_NEW=9e62451d873b6102dbecbe3221fafbd39d313a2c13d79f772a5d9d32a9b2bd4f
SRC_NEW=BB768ABE7F31FED94A4600B/13D601B32A9DDD7D20A3C8B
U_AUDIO_OLD=ed539ca898298b3d90863db51808153f83a702f4f330d08bb12753ed7b9baf57
F_UAC2_OLD=505c6ad0bad44f92f5487988d2f192efd9bd7018b7fc60e45e86c90080e20fe2
SRC_OLD=681145C2E4636CAF77983DE/3373101B95DBCD81E04F33F
# The gadget files.
SETUP_NEW=6dece0cd0727ea46afbf99437b28850c62f3ee2ee24b07992b4dff6206d24545
DROPIN_NEW=d9f3d4c95173d2f8198100bd8a0212920703ee9718456d30fa115fceeda333a2
SETUP_OLD=65d26567a29fa22c4d61c79c155004c9faaff99012ae492368d39a998995d585
DROPIN_OLD=91449df9cbfd4c24241d25b9e403340aedf406fe5efa319d750b6581ff8b988b

say()   { echo "install-usb32-gadget: $*"; }
die()   { echo "install-usb32-gadget: $2" >&2; exit "$1"; }
sha()   { if [ ! -f "$1" ]; then echo -; elif [ ! -r "$1" ]; then echo unreadable; elif command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -c1-64; else shasum -a 256 "$1" | cut -c1-64; fi; }
short() { echo "$1" | cut -c1-8; }
rd()    { cat "$1" 2>/dev/null || echo -; }

for var in U_AUDIO_NEW F_UAC2_NEW SRC_NEW U_AUDIO_OLD F_UAC2_OLD SRC_OLD; do
  test_var=USB_AOIP_TEST_$var
  [ -n "${!test_var:-}" ] || continue
  [ -n "$root" ] || die 2 "$test_var is for the tests and is taken only with USB_AOIP_TEST_ROOT; unset it"
  printf -v "$var" '%s' "${!test_var}"
done

# name | installed path | bundle source | new hash | old hash ("" : the file is new, absent before)
files="u_audio|$u_audio_path|$here/build/usb32/u_audio.ko|$U_AUDIO_NEW|$U_AUDIO_OLD
usb_f_uac2|$f_uac2_path|$here/build/usb32/usb_f_uac2.ko|$F_UAC2_NEW|$F_UAC2_OLD
setup|$setup_new_path|$here/setup-usb-aoip-32x32|$SETUP_NEW|
dropin|$dropin_new_path|$here/20-usb-aoip-32x32.conf|$DROPIN_NEW|"
modules=$(echo "$files" | head -2)
field() { echo "$1" | cut -d'|' -f"$2"; }
state_of() {   # state_of PATH NEW OLD: new, old (absent when OLD is ""), or other
  local now; now=$(sha "$1")
  if [ "$now" = "$2" ]; then echo new
  elif [ -z "$3" ] && [ "$now" = - ]; then echo old
  elif [ -n "$3" ] && [ "$now" = "$3" ]; then echo old
  elif [ "$now" = - ]; then echo absent
  else echo "other ($(short "$now"))"; fi
}
active() { local s; s=$("$systemctl" is-active "$1" 2>/dev/null) || true; echo "${s:-inactive}"; }
loaded() { echo "$(rd "$root/sys/module/u_audio/srcversion")/$(rd "$root/sys/module/usb_f_uac2/srcversion")"; }
usb_up() { [ "$(rd "$udc/state")" = configured ] && [ "$(rd "$udc/current_speed")" = high-speed ] && [ "$(active "$unit")" = active ]; }
gadget_is() {   # gadget_is MASK BINT: the service's gadget as configfs has it
  [ "$(rd "$configfs/usb-aoip/strings/0x409/product")" = USB-AoIP ] &&
    [ "$(rd "$fn/p_chmask")/$(rd "$fn/c_chmask")" = "$1/$1" ] &&
    [ "$(rd "$fn/p_hs_bint")/$(rd "$fn/c_hs_bint")" = "$2/$2" ] &&
    [ "$(rd "$fn/p_srate")/$(rd "$fn/c_srate")" = "$rates/$rates" ]
}
wait_for() {   # wait_for COMMAND...: up to wait_polls polls
  local i
  for i in $(seq 1 "$wait_polls"); do "$@" && return 0; sleep "$tick"; done
  return 1
}
usb_channels() { [ -r "$transport" ] || return 0; sed -n 's/^USB_CHANNELS=\(.*\)$/\1/p' "$transport" | tail -1; }
owner_ready() {   # the owner side can open a 32-wide gadget
  [ "$(usb_channels)" = 32 ] && grep -q 'USB_CHANNELS' "$start_wrapper" 2>/dev/null && grep -qa -- '--usb-channels' "$owner" 2>/dev/null
}

status() {
  local line path
  while IFS= read -r line; do
    path=$(field "$line" 2)
    printf '  %-66s %-14s kept: %s   bundle: %s\n' "${path#"$root"}" "$(state_of "$path" "$(field "$line" 4)" "$(field "$line" 5)")" \
      "$( [ -n "$(field "$line" 5)" ] && short "$(sha "$path$suffix")" || echo n/a)" "$(short "$(sha "$(field "$line" 3)")")"
  done <<< "$files"
  printf '  %-66s %s\n' "${setup_old_path#"$root"}" "$( [ "$(sha "$setup_old_path")" = "$SETUP_OLD" ] && echo "65d26567 (expected, the rollback)" || echo "NOT 65d26567 ($(short "$(sha "$setup_old_path")"))")"
  printf '  %-66s %s\n' "${dropin_old_path#"$root"}" "$( [ "$(sha "$dropin_old_path")" = "$DROPIN_OLD" ] && echo "91449df9 (expected)" || echo "NOT 91449df9 ($(short "$(sha "$dropin_old_path")"))")"
  local l; l=$(loaded)
  case "$l" in
    "$SRC_NEW") echo "  loaded: usb32 pair ($l)" ;;
    "$SRC_OLD") echo "  loaded: installed 16-channel pair ($l)" ;;
    *) echo "  loaded: other ($l)" ;;
  esac
  echo "  usb: $(rd "$udc/state")/$(rd "$udc/current_speed")  gadget usb-aoip: p_chmask=$(rd "$fn/p_chmask") c_chmask=$(rd "$fn/c_chmask") p_hs_bint=$(rd "$fn/p_hs_bint") c_hs_bint=$(rd "$fn/c_hs_bint")"
  echo "  experiment gadget: $( [ -e "$marker" ] || [ -d "$configfs/usb-aoip-32" ] && echo PRESENT || echo absent)"
  echo "  transport.conf USB_CHANNELS: $(usb_channels | grep . || echo 'absent (16)');  owner side ready for 32: $(owner_ready && echo yes || echo no)"
  for u in "$unit" "$dante" usb16x16-dante-candidate.service usb16x16-aes67.service usb16x16-apply.service usb16x16-dante-rate.service; do
    printf '  %-36s %s\n' "$u" "$(active "$u")"
  done
  echo "  order: owner with USB_CHANNELS=32, then this, then the access bundle 1.17.0; roll back in the reverse order (install/dev-unit/USB32.md)"
}

mode=${1:-}
case "$mode" in
  status) status; exit 0 ;;
  install|rollback) ;;
  *) echo "usage: $0 install|rollback [--force-owner-later] | status" >&2; exit 2 ;;
esac
force=0
case "${2:-}" in
  '') ;;
  --force-owner-later) force=1 ;;
  *) echo "usage: $0 install|rollback [--force-owner-later] | status" >&2; exit 2 ;;
esac
[ -n "$root" ] || [ "$(id -u)" -eq 0 ] || die 2 "run with sudo"
[ -n "$root" ] || [ "$(uname -r)" = "$kernel_release" ] || die 3 "kernel is $(uname -r), not $kernel_release"

# Common refusals.
[ "$(sha "$setup_old_path")" = "$SETUP_OLD" ] || die 4 "${setup_old_path#"$root"} is not 65d26567 (the rollback's gadget script); nothing changed"
[ "$(sha "$dropin_old_path")" = "$DROPIN_OLD" ] || die 4 "${dropin_old_path#"$root"} is not 91449df9; nothing changed"
if [ -e "$marker" ] || [ -d "$configfs/usb-aoip-32" ]; then
  die 4 "the hand-run experiment gadget (setup-usb-aoip-32) is up: sudo setup-usb-aoip-32 rollback first; nothing changed"
fi
for u in usb16x16-dante-candidate.service usb16x16-aes67.service usb16x16-apply.service usb16x16-dante-rate.service; do
  case "$(active "$u")" in
    active|activating|deactivating|reloading) die 4 "$u is running; stop it or wait for it to finish; nothing changed" ;;
  esac
done
if [ -z "$root" ] && { pgrep -x aes67-daemon >/dev/null || pgrep -x alsaloop >/dev/null; }; then
  die 4 "aes67-daemon or alsaloop is running; nothing changed"
fi

place() {   # place SOURCE DESTINATION MODE: temp and rename
  install -m "$3" "$1" "$2.new"
  [ -n "$root" ] || chown root:root "$2.new"
  mv -f "$2.new" "$2"
}
dante_was_active=0
[ "$(active "$dante")" = active ] && dante_was_active=1
stop_usb() {
  "$systemctl" stop "$dante"
  "$systemctl" stop "$unit"
  "$rmmod" usb_f_uac2 2>/dev/null || true
  "$rmmod" u_audio 2>/dev/null || true
}
start_usb() {   # start_usb SRCVERSIONS MASK BINT
  "$systemctl" daemon-reload
  "$modprobe" usb_f_uac2
  [ "$(loaded)" = "$1" ] || { echo "loaded $(loaded), expected $1" >&2; return 1; }
  "$systemctl" reset-failed "$unit" 2>/dev/null || true
  "$systemctl" start "$unit" || { echo "$unit did not start" >&2; return 1; }
  wait_for usb_up || { echo "USB is $(rd "$udc/state")/$(rd "$udc/current_speed"), $unit $(active "$unit"), after the wait" >&2; return 1; }
  gadget_is "$2" "$3" || { echo "the gadget is not USB-AoIP with masks $2, bInterval $3 and the four rates" >&2; return 1; }
  echo "  usb-aoip: $(rd "$udc/state")/$(rd "$udc/current_speed"), chmask $(rd "$fn/p_chmask")/$(rd "$fn/c_chmask"), bInterval $(rd "$fn/p_hs_bint")/$(rd "$fn/c_hs_bint"), rates $(rd "$fn/p_srate")"
}
start_dante() {
  if [ "$dante_was_active" = 1 ]; then
    "$systemctl" start "$dante" || true
    echo "  $dante is $(active "$dante") (the start check's verdict: /run/usb16x16-dante-startcheck/status)"
  else
    echo "  $dante was not running before and is left stopped"
  fi
}
to_previous() {   # the 16-channel pair and gadget, from the kept copies
  local line path
  stop_usb
  while IFS= read -r line; do
    path=$(field "$line" 2)
    if [ "$(sha "$path$suffix")" = "$(field "$line" 5)" ]; then place "$path$suffix" "$path" 0644; fi
  done <<< "$modules"
  rm -f "$setup_new_path" "$dropin_new_path"
  "$depmod" -a "$kernel_release"
  [ "$(sha "$u_audio_path")/$(sha "$f_uac2_path")" = "$U_AUDIO_OLD/$F_UAC2_OLD" ] ||
    { echo "the modules are not the 16-channel pair after the restore" >&2; return 1; }
  start_usb "$SRC_OLD" 65535 0
}

if [ "$mode" = rollback ]; then
  while IFS= read -r line; do
    path=$(field "$line" 2); old=$(field "$line" 5)
    [ "$(sha "$path$suffix")" = "$old" ] || die 3 "no verified ${path#"$root"}$suffix ($(short "$old")); nothing changed"
  done <<< "$modules"
  while IFS= read -r line; do
    path=$(field "$line" 2)
    case "$(state_of "$path" "$(field "$line" 4)" "$(field "$line" 5)")" in
      new|old) ;;
      *) die 4 "${path#"$root"} is $(short "$(sha "$path")"), neither the usb32 nor the 16-channel file (see: $0 status); nothing changed" ;;
    esac
  done <<< "$files"
  if [ "$force" = 0 ] && [ "$(usb_channels)" = 32 ]; then
    die 4 "${transport#"$root"} has USB_CHANNELS=32: the 16-wide gadget would refuse that owner. Set USB_CHANNELS=16 first (no restart needed: this script restarts the owner), or pass --force-owner-later; nothing changed"
  fi
  to_previous || { echo "install-usb32-gadget: rollback did not complete; state:" >&2; status >&2; exit 6; }
  while IFS= read -r line; do rm -f "$(field "$line" 2)$suffix"; done <<< "$modules"
  say "rolled back: u_audio $(short "$U_AUDIO_OLD"), usb_f_uac2 $(short "$F_UAC2_OLD"), setup-usb-aoip (16 x 16)"
  start_dante
  exit 0
fi

# install
change=""
while IFS= read -r line; do
  name=$(field "$line" 1); path=$(field "$line" 2); old=$(field "$line" 5)
  case "$(state_of "$path" "$(field "$line" 4)" "$old")" in
    new) ;;
    old)
      [ -z "$old" ] || [ ! -e "$path$suffix" ] || [ "$(sha "$path$suffix")" = "$old" ] || die 5 "${path#"$root"}$suffix exists with another hash; nothing changed"
      change="$change $name" ;;
    *) die 4 "${path#"$root"} is $(short "$(sha "$path")"), not the file this replaces (see: $0 status); nothing changed" ;;
  esac
done <<< "$files"
if [ -z "$change" ]; then
  [ "$(loaded)" = "$SRC_NEW" ] && usb_up && gadget_is 4294967295 1 || die 6 "the usb32 files are installed but the gadget is not up as 32 x 32 (see: $0 status)"
  say "already installed"; status; exit 0
fi
[ "$change" = " u_audio usb_f_uac2 setup dropin" ] || die 4 "only part of the usb32 set is installed (to change:$change); see: $0 status; nothing changed"
[ "$(loaded)" = "$SRC_OLD" ] || die 5 "loaded modules are $(loaded), not the installed 16-channel pair; nothing changed"
usb_up || die 5 "USB is not configured/high-speed with $unit active before the install; nothing changed"
if [ "$force" = 0 ] && ! owner_ready; then
  die 4 "the owner side is not ready for 32 channels (${transport#"$root"} USB_CHANNELS=$(usb_channels | grep . || echo absent), a start wrapper that knows USB_CHANNELS, an owner that knows --usb-channels): install the owner first, or pass --force-owner-later; nothing changed"
fi
while IFS= read -r line; do
  src=$(field "$line" 3); new=$(field "$line" 4)
  [ -f "$src" ] || die 3 "no ${src#"$here/"}$(case "$src" in */build/*) echo ': run ./build-usb32.sh first';; esac); nothing changed"
  [ "$(sha "$src")" = "$new" ] || die 5 "${src#"$here/"} is $(short "$(sha "$src")"), not the pinned $(short "$new"); nothing changed"
done <<< "$files"

install_started=0
restore() {
  local rc=$?
  set +e
  if [ "$rc" -ne 0 ] && [ "$install_started" = 1 ]; then
    echo "install-usb32-gadget: install failed; putting the 16-channel pair and gadget back" >&2
    if to_previous; then
      while IFS= read -r line; do rm -f "$(field "$line" 2)$suffix"; done <<< "$modules"
      start_dante
      echo "install-usb32-gadget: restored; what was installed before is back" >&2
    else
      echo "install-usb32-gadget: the restore did not complete; the kept copies are *$suffix (see: $0 status)" >&2
    fi
  fi
  exit "$rc"
}
trap restore EXIT
trap 'exit 130' HUP INT TERM

while IFS= read -r line; do
  path=$(field "$line" 2)
  [ -e "$path$suffix" ] || install -m 0644 "$path" "$path$suffix"
  [ -n "$root" ] || chown root:root "$path$suffix"
done <<< "$modules"
install_started=1
stop_usb
while IFS= read -r line; do
  name=$(field "$line" 1); path=$(field "$line" 2)
  case "$name" in setup) m=0755 ;; *) m=0644 ;; esac
  place "$(field "$line" 3)" "$path" "$m"
  [ "$(sha "$path")" = "$(field "$line" 4)" ] || die 7 "${path#"$root"} did not verify after the copy"
done <<< "$files"
"$depmod" -a "$kernel_release"
start_usb "$SRC_NEW" 4294967295 1 || die 7 "the 32 x 32 gadget did not come up"

install_started=0
trap - EXIT HUP INT TERM
say "installed:$change; the replaced modules are kept as *$suffix"
start_dante
cat <<EOF
install-usb32-gadget: next, the access bundle (web / applier 1.17.0). The Mac sees USB-AoIP leave and
  come back 32 x 32 under the same name; check Audio MIDI Setup shows 32 in / 32 out at each rate.
  To accept (the gadget's data path: the full battery): the owner's status says usb 32, noise probe
  at 32, 4x800 loaded impulses, the 600 s soak. Anything wrong: sudo $0 rollback (after the access
  bundle's rollback; set USB_CHANNELS=16 first).
EOF
