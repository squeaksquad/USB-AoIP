#!/bin/bash
# Off-Pi tests for install-usb32-gadget.sh (the 32 x 32 module pair and gadget):
# pins against the repository, install, status, rollback, every refusal, a hash
# mismatch and the automatic restore after a failed check. Against a stand-in
# root with stand-in systemctl, modprobe, rmmod and depmod that act on its
# /sys the way the gadget does (the 16-channel module refuses a 32-bit mask).
# Run: bash install/dev-unit/test-install-usb32-gadget.sh
set -uo pipefail
repo=$(cd "$(dirname "$0")/../.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/usb-aoip-usb32-gadget.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
fail=0
ok()  { echo "ok   $*"; }
bad() { echo "FAIL $*"; fail=1; }
sha() { if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -c1-64; else shasum -a 256 "$1" | cut -c1-64; fi; }
pin() { sed -n "s/^$1=\([0-9A-Za-z/]*\)\$/\1/p" "$2"; }

installer=$repo/install/dev-unit/install-usb32-gadget.sh
builder=$repo/kernel/build-usb32.sh
setup_old=$repo/gadget/setup-usb-aoip
setup_new=$repo/gadget/setup-usb-aoip-32x32
dropin_old=$repo/gadget/usb-16x16.service.d/10-usb-aoip.conf
dropin_new=$repo/gadget/usb-16x16.service.d/20-usb-aoip-32x32.conf
wrapper=$repo/dante/service/usb16x16-dante-start-transport

# --- pins
before=$fail
for f in "$installer" "$builder" "$setup_new" "$repo/install/dev-unit/test-install-usb32-gadget.sh"; do bash -n "$f" || bad "bash -n $f"; done
[ "$(pin SETUP_NEW "$installer")" = "$(sha "$setup_new")" ] || bad "SETUP_NEW is not gadget/setup-usb-aoip-32x32"
[ "$(pin DROPIN_NEW "$installer")" = "$(sha "$dropin_new")" ] || bad "DROPIN_NEW is not gadget/usb-16x16.service.d/20-usb-aoip-32x32.conf"
[ "$(pin SETUP_OLD "$installer")" = "$(sha "$setup_old")" ] || bad "SETUP_OLD is not gadget/setup-usb-aoip"
[ "$(sha "$setup_old")" = 65d26567a29fa22c4d61c79c155004c9faaff99012ae492368d39a998995d585 ] || bad "gadget/setup-usb-aoip is no longer 65d26567 (it is the rollback)"
[ "$(pin DROPIN_OLD "$installer")" = "$(sha "$dropin_old")" ] || bad "DROPIN_OLD is not gadget/usb-16x16.service.d/10-usb-aoip.conf"
[ "$(pin U_AUDIO_NEW "$installer")" = "$(pin usb32_u_audio_sha256 "$builder")" ] || bad "U_AUDIO_NEW is not build-usb32.sh's"
[ "$(pin F_UAC2_NEW "$installer")" = "$(pin usb32_f_uac2_sha256 "$builder")" ] || bad "F_UAC2_NEW is not build-usb32.sh's"
[ "$(pin SRC_NEW "$installer")" = "$(pin usb32_srcversions "$builder")" ] || bad "SRC_NEW is not build-usb32.sh's"
[ "$(pin U_AUDIO_OLD "$installer")" = "$(pin installed_u_audio_sha256 "$builder")" ] || bad "U_AUDIO_OLD is not build-usb32.sh's control"
[ "$(pin F_UAC2_OLD "$installer")" = "$(pin installed_f_uac2_sha256 "$builder")" ] || bad "F_UAC2_OLD is not build-usb32.sh's control"
[ "$(pin U_AUDIO_OLD "$installer")" = "$(pin INSTALLED_U_AUDIO "$repo/history/experiments/usb32/setup-usb-aoip-32")" ] || bad "U_AUDIO_OLD is not the installed u_audio setup-usb-aoip-32 pins"
[ "$(pin F_UAC2_OLD "$installer")" = "$(pin INSTALLED_F_UAC2 "$repo/history/experiments/usb32/setup-usb-aoip-32")" ] || bad "F_UAC2_OLD is not the installed usb_f_uac2 setup-usb-aoip-32 pins"
grep -q "CANDIDATE_F_UAC2=$(pin F_UAC2_NEW "$installer")" "$repo/history/experiments/usb32/setup-usb-aoip-32" || bad "F_UAC2_NEW is not the hb624 usb_f_uac2 setup-usb-aoip-32 pins"
for p in uac2-channels32 uac2-high-bandwidth-624 uac2-in-close20; do
  cmp -s "$repo/kernel/$p-6.18.34.patch" "$repo/history/experiments/usb32/$p-6.18.34.patch" || bad "kernel/$p-6.18.34.patch is not the experiment's"
done
for p in "$repo"/kernel/uac2-*-6.18.34.patch; do
  grep -qF "$(sha "$p")  ${p##*/}" "$builder" || bad "${p##*/} is not pinned in build-usb32.sh"
done
# The gadget script is setup-usb-aoip with two masks and two intervals changed, and a header.
d=$(diff <(grep -v '^#' "$setup_old") <(grep -v '^#' "$setup_new") | grep '^[<>]')
want="< 	printf '%s\n' 65535 > \"\$F/p_chmask\"
< 	printf '%s\n' 0 > \"\$F/p_hs_bint\"
< 	printf '%s\n' 65535 > \"\$F/c_chmask\"
< 	printf '%s\n' 0 > \"\$F/c_hs_bint\"
> 	printf '%s\n' 4294967295 > \"\$F/p_chmask\"
> 	printf '%s\n' 1 > \"\$F/p_hs_bint\"
> 	printf '%s\n' 4294967295 > \"\$F/c_chmask\"
> 	printf '%s\n' 1 > \"\$F/c_hs_bint\""
[ "$(echo "$d" | LC_ALL=C sort)" = "$(echo "$want" | LC_ALL=C sort)" ] || bad "setup-usb-aoip-32x32 differs from setup-usb-aoip in more than the masks and intervals: $d"
diff <(grep -v '^#' "$setup_old" | grep -vE 'chmask|hs_bint') <(grep -v '^#' "$setup_new" | grep -vE 'chmask|hs_bint') >/dev/null || bad "setup-usb-aoip-32x32 changes more than masks and intervals"
grep -q '^ExecStart=/usr/local/sbin/setup-usb-aoip-32x32 start$' "$dropin_new" && grep -q '^ExecStop=/usr/local/sbin/setup-usb-aoip-32x32 stop$' "$dropin_new" || bad "the drop-in does not run setup-usb-aoip-32x32"
[[ "${dropin_new##*/}" > "${dropin_old##*/}" ]] || bad "the new drop-in does not sort after 10-usb-aoip.conf"
grep -q 'USB_CHANNELS' "$wrapper" || bad "the repository's start wrapper does not know USB_CHANNELS"
grep -q 'install-usb32-gadget.sh' "$repo/.github/workflows/ci.yml" 2>/dev/null || grep -q 'test-install-usb32-gadget.sh' "$repo/.github/workflows/ci.yml" || bad "CI does not run this test"
[ $fail = $before ] && ok "pins: modules as build-usb32.sh and setup-usb-aoip-32 (hb624) pin them, gadget files as the repository's, patches copied and pinned, the gadget diff is the masks and intervals only"

# --- stand-ins
kr=6.18.34+rpt-rpi-2712
cat > "$tmp/systemctl" <<'STUB'
#!/bin/bash
echo "$*" >> "$SIM_LOG"
st=$SIM_STATE
udc=$SIM_ROOT/sys/class/udc/1000480000.usb
g=$SIM_ROOT/sys/kernel/config/usb_gadget/usb-aoip
case "$1" in
  is-active)
    if [ -e "$st/$2" ]; then echo active; exit 0; fi
    case " ${SIM_BUSY:-} " in *" $2 "*) echo activating; exit 0 ;; esac
    echo inactive; exit 3 ;;
  stop)
    rm -f "$st/$2"
    if [ "$2" = usb-16x16.service ]; then rm -rf "$g"; echo "not attached" > "$udc/state"; echo UNKNOWN > "$udc/current_speed"; fi
    exit 0 ;;
  start)
    if [ "$2" = usb-16x16.service ]; then
      if [ -e "$SIM_ROOT/etc/systemd/system/usb-16x16.service.d/20-usb-aoip-32x32.conf" ]; then m=4294967295 b=1; else m=65535 b=0; fi
      f=$(cat "$SIM_ROOT/sys/module/usb_f_uac2/srcversion" 2>/dev/null) || { echo "no usb_f_uac2" >&2; exit 1; }
      # The 16-channel module refuses a mask over 27 channels at the link.
      if [ "$m" = 4294967295 ] && [ "$f" = 3373101B95DBCD81E04F33F ]; then echo "unsupported playback channels mask" >&2; exit 1; fi
      [ -z "${SIM_START_FAILS:-}" ] || [ "$m" != 4294967295 ] || exit 1
      fn=$g/functions/uac2.usb0; mkdir -p "$fn" "$g/strings/0x409"
      echo USB-AoIP > "$g/strings/0x409/product"
      for d in p c; do echo $m > "$fn/${d}_chmask"; echo $b > "$fn/${d}_hs_bint"; echo 48000,44100,88200,96000 > "$fn/${d}_srate"; done
      if [ -n "${SIM_NO_HOST:-}" ] && [ "$m" = 4294967295 ]; then echo "not attached" > "$udc/state"
      else echo configured > "$udc/state"; echo high-speed > "$udc/current_speed"; fi
    fi
    touch "$st/$2"; exit 0 ;;
esac
exit 0
STUB
cat > "$tmp/modprobe" <<'STUB'
#!/bin/bash
echo "modprobe $*" >> "$SIM_LOG"
u=$SIM_ROOT/lib/modules/6.18.34+rpt-rpi-2712/updates/usb-16x16
for m in u_audio usb_f_uac2; do
  [ -d "$SIM_ROOT/sys/module/$m" ] && continue
  mkdir -p "$SIM_ROOT/sys/module/$m"; sed -n 's/^srcversion=//p' "$u/$m.ko" > "$SIM_ROOT/sys/module/$m/srcversion"
done
STUB
cat > "$tmp/rmmod" <<'STUB'
#!/bin/bash
echo "rmmod $*" >> "$SIM_LOG"
rm -rf "$SIM_ROOT/sys/module/$1"
STUB
cat > "$tmp/depmod" <<'STUB'
#!/bin/bash
echo "depmod $*" >> "$SIM_LOG"
STUB
chmod 755 "$tmp/systemctl" "$tmp/modprobe" "$tmp/rmmod" "$tmp/depmod"

# Stand-in modules: each says its srcversion, as modinfo would.
mod() { printf 'srcversion=%s\n%s\n' "$1" "$2"; }
mod 681145C2E4636CAF77983DE 'installed u_audio' > "$tmp/u_old"; mod 3373101B95DBCD81E04F33F 'installed usb_f_uac2' > "$tmp/f_old"
mod BB768ABE7F31FED94A4600B 'usb32 u_audio' > "$tmp/u_new"; mod 13D601B32A9DDD7D20A3C8B 'usb32 usb_f_uac2' > "$tmp/f_new"
U_OLD=$(sha "$tmp/u_old") F_OLD=$(sha "$tmp/f_old") U_NEW=$(sha "$tmp/u_new") F_NEW=$(sha "$tmp/f_new")
bundle=$tmp/bundle
mkdir -p "$bundle/build/usb32"
cp "$installer" "$setup_new" "$dropin_new" "$bundle/"
cp "$tmp/u_new" "$bundle/build/usb32/u_audio.ko"; cp "$tmp/f_new" "$bundle/build/usb32/usb_f_uac2.ko"
cp -R "$bundle" "$tmp/bundle.clean"

updates=/lib/modules/$kr/updates/usb-16x16
dropins=/etc/systemd/system/usb-16x16.service.d
fresh_root() {   # fresh_root TAG: the development unit today, the owner side ready for 32
  root=$tmp/root.$1; state=$tmp/state.$1; rm -rf "$root" "$state"; mkdir -p "$state"
  mkdir -p "$root$updates" "$root/usr/local/sbin" "$root$dropins" "$root/etc/usb16x16/dante" \
    "$root/usr/local/libexec/usb16x16-dante" "$root/run" "$root/sys/class/udc/1000480000.usb" "$root/sys/kernel/config/usb_gadget"
  cp "$tmp/u_old" "$root$updates/u_audio.ko"; cp "$tmp/f_old" "$root$updates/usb_f_uac2.ko"
  cp "$setup_old" "$root/usr/local/sbin/setup-usb-aoip"; cp "$dropin_old" "$root$dropins/10-usb-aoip.conf"
  printf 'IDLE_PHASE=60\nUSB_CHANNELS=32\n' > "$root/etc/usb16x16/dante/transport.conf"
  cp "$wrapper" "$root/usr/local/libexec/usb16x16-dante/usb16x16-dante-start"
  printf 'owner stand-in: [--usb-channels 16]\n' > "$root/usr/local/libexec/usb16x16-dante/usb16x16-dante-owner"
  : > "$tmp/log"
  sim "$tmp/modprobe" usb_f_uac2
  sim "$tmp/systemctl" start usb-16x16.service
  sim "$tmp/systemctl" start usb16x16-dante.service
  : > "$tmp/log"
  snapshot > "$tmp/before.$1"
  rm -rf "$bundle"; cp -R "$tmp/bundle.clean" "$bundle"
}
snapshot() { ( cd "$root" && find . -type f | LC_ALL=C sort | while read -r f; do printf '%s  %s\n' "$(sha "$f")" "$f"; done ); ls "$state"; }
sim() { env SIM_ROOT="$root" SIM_STATE="$state" SIM_LOG="$tmp/log" "$@"; }
run() { sim USB_AOIP_TEST_ROOT="$root" USB_AOIP_TEST_SYSTEMCTL="$tmp/systemctl" USB_AOIP_TEST_MODPROBE="$tmp/modprobe" \
  USB_AOIP_TEST_RMMOD="$tmp/rmmod" USB_AOIP_TEST_DEPMOD="$tmp/depmod" USB_AOIP_TEST_TICK=0 USB_AOIP_TEST_POLLS=3 \
  USB_AOIP_TEST_U_AUDIO_OLD="$U_OLD" USB_AOIP_TEST_F_UAC2_OLD="$F_OLD" USB_AOIP_TEST_U_AUDIO_NEW="$U_NEW" USB_AOIP_TEST_F_UAC2_NEW="$F_NEW" \
  "$bundle/install-usb32-gadget.sh" "$@"; }
unchanged() { snapshot | diff "$tmp/before.$1" - >/dev/null || bad "$2: the root changed: $(snapshot | diff "$tmp/before.$1" - | head -4 | tr '\n' ' ')"; }
refused() {   # refused TAG WHAT PATTERN [ARGS...]: fails, says PATTERN, changes nothing, stops nothing
  local tag=$1 what=$2 pat=$3 out=$tmp/refused.out; shift 3
  [ $# -gt 0 ] || set -- install
  if run "$@" > "$out" 2>&1; then bad "$what: accepted"; return; fi
  grep -q -- "$pat" "$out" || bad "$what: the refusal does not say '$pat': $(tail -1 "$out")"
  unchanged "$tag" "$what"
  grep -qE '^(stop|start) |^rmmod' "$tmp/log" && bad "$what: something was stopped, started or unloaded"
}
g=/sys/kernel/config/usb_gadget/usb-aoip/functions/uac2.usb0

# --- install
before=$fail
fresh_root a
run install > "$tmp/install.out" 2>&1 || bad "install failed: $(tail -3 "$tmp/install.out")"
[ "$(sha "$root$updates/u_audio.ko")" = "$U_NEW" ] || bad "u_audio not replaced"
[ "$(sha "$root$updates/usb_f_uac2.ko")" = "$F_NEW" ] || bad "usb_f_uac2 not replaced"
[ "$(sha "$root$updates/u_audio.ko.pre-usb32")" = "$U_OLD" ] || bad "u_audio not kept as .pre-usb32"
[ "$(sha "$root$updates/usb_f_uac2.ko.pre-usb32")" = "$F_OLD" ] || bad "usb_f_uac2 not kept as .pre-usb32"
cmp -s "$root/usr/local/sbin/setup-usb-aoip-32x32" "$setup_new" || bad "setup-usb-aoip-32x32 not installed"
[ -x "$root/usr/local/sbin/setup-usb-aoip-32x32" ] || bad "setup-usb-aoip-32x32 not executable"
cmp -s "$root$dropins/20-usb-aoip-32x32.conf" "$dropin_new" || bad "the drop-in not installed"
cmp -s "$root/usr/local/sbin/setup-usb-aoip" "$setup_old" || bad "setup-usb-aoip was written"
cmp -s "$root$dropins/10-usb-aoip.conf" "$dropin_old" || bad "10-usb-aoip.conf was written"
[ "$(cat "$root/sys/module/usb_f_uac2/srcversion")" = 13D601B32A9DDD7D20A3C8B ] || bad "usb32 usb_f_uac2 not loaded"
[ "$(cat "$root/sys/module/u_audio/srcversion")" = BB768ABE7F31FED94A4600B ] || bad "usb32 u_audio not loaded"
[ "$(cat "$root$g/p_chmask")/$(cat "$root$g/c_hs_bint")" = 4294967295/1 ] || bad "the gadget is not 32 wide"
order=$(grep -nE '^(stop|start) usb|^rmmod|^depmod|^modprobe' "$tmp/log" | cut -d: -f2 | tr '\n' ';')
[ "$order" = "stop usb16x16-dante.service;stop usb-16x16.service;rmmod usb_f_uac2;rmmod u_audio;depmod -a $kr;modprobe usb_f_uac2;start usb-16x16.service;start usb16x16-dante.service;" ] || bad "install order: $order"
grep -q 'chmask 4294967295/4294967295, bInterval 1/1' "$tmp/install.out" || bad "install does not report the gadget"
find "$root" -name '*.new' | grep -q . && bad "temp files left behind"
run status > "$tmp/status.out" 2>&1 || bad "status failed"
grep -q 'u_audio.ko  *new  *kept: '"${U_OLD:0:8}" "$tmp/status.out" || bad "status does not show u_audio new with its kept copy: $(grep u_audio.ko "$tmp/status.out")"
grep -q 'loaded: usb32 pair' "$tmp/status.out" || bad "status does not show the usb32 pair loaded"
grep -q '65d26567 (expected, the rollback)' "$tmp/status.out" || bad "status does not show setup-usb-aoip"
grep -q 'owner side ready for 32: yes' "$tmp/status.out" || bad "status does not show the owner side ready"
grep -q '^[[:space:]]*inactive$' "$tmp/status.out" && bad "status prints a unit's state on a line of its own"
snapshot > "$tmp/after.a"; : > "$tmp/log"
run install > "$tmp/again.out" 2>&1 || bad "second install failed: $(tail -2 "$tmp/again.out")"
grep -q 'already installed' "$tmp/again.out" || bad "second install did not say already installed"
snapshot | diff "$tmp/after.a" - >/dev/null || bad "second install changed the root"
grep -qE '^(stop|start) ' "$tmp/log" && bad "second install stopped or started a unit"
[ $fail = $before ] && ok "install swaps both modules and adds the gadget script and drop-in, keeps *.pre-usb32, restarts in order, comes up 32 wide; status; a second install does nothing"

# --- rollback
before=$fail
: > "$tmp/log"; snapshot > "$tmp/before.ai"
refused ai "rollback with USB_CHANNELS=32" 'Set USB_CHANNELS=16 first' rollback
: > "$tmp/log"
run rollback --force-owner-later > "$tmp/rb.out" 2>&1 || bad "rollback failed: $(tail -3 "$tmp/rb.out")"
unchanged a "rollback (every byte back, modules loaded and gadget as before)"
order=$(grep -nE '^(stop|start) usb|^rmmod|^depmod|^modprobe' "$tmp/log" | cut -d: -f2 | tr '\n' ';')
[ "$order" = "stop usb16x16-dante.service;stop usb-16x16.service;rmmod usb_f_uac2;rmmod u_audio;depmod -a $kr;modprobe usb_f_uac2;start usb-16x16.service;start usb16x16-dante.service;" ] || bad "rollback order: $order"
: > "$tmp/log"
refused a "a second rollback" 'no verified' rollback --force-owner-later
run install >/dev/null 2>&1 || bad "install after rollback failed"
sed -i.bak 's/^USB_CHANNELS=32$/USB_CHANNELS=16/' "$root/etc/usb16x16/dante/transport.conf"; rm -f "$root/etc/usb16x16/dante/transport.conf.bak"
run rollback > "$tmp/rb2.out" 2>&1 || bad "rollback with USB_CHANNELS=16 failed: $(tail -2 "$tmp/rb2.out")"
[ "$(cat "$root$g/p_chmask")" = 65535 ] || bad "rollback did not bring the 16-wide gadget back"
[ $fail = $before ] && ok "rollback refused at USB_CHANNELS=32 without --force-owner-later; restores every byte and the 16-wide gadget; a second rollback refused"

# --- dante not running before: left stopped
before=$fail
fresh_root q; rm -f "$state/usb16x16-dante.service"; snapshot > "$tmp/before.q"
run install > "$tmp/q.out" 2>&1 || bad "install with dante stopped failed"
grep -q '^start usb16x16-dante' "$tmp/log" && bad "install started dante that was not running"
grep -q 'left stopped' "$tmp/q.out" || bad "install does not say dante was left stopped"
[ $fail = $before ] && ok "usb16x16-dante not running before is left stopped"

# --- failed checks restore by themselves
before=$fail
for sim_case in SIM_NO_HOST SIM_START_FAILS; do
  fresh_root "f$sim_case"
  out=$tmp/fail.out
  export "$sim_case=1"
  if run install > "$out" 2>&1; then bad "$sim_case: install accepted"; fi
  unset "$sim_case"
  grep -q 'putting the 16-channel pair and gadget back' "$out" || bad "$sim_case: no restore message: $(tail -2 "$out")"
  grep -q 'restored; what was installed before is back' "$out" || bad "$sim_case: the restore did not complete: $(tail -3 "$out")"
  unchanged "f$sim_case" "$sim_case: after the restore"
  [ "$(grep -E '^(start|stop) ' "$tmp/log" | tail -1)" = "start usb16x16-dante.service" ] || bad "$sim_case: dante not started again last"
done
fresh_root fs; mod 0000WRONGSRCVERSION0000 'usb32 u_audio' > "$tmp/u_wrong"; U_NEW_KEEP=$U_NEW; U_NEW=$(sha "$tmp/u_wrong"); cp "$tmp/u_wrong" "$bundle/build/usb32/u_audio.ko"
run install > "$tmp/fs.out" 2>&1 && bad "a module with another srcversion: accepted"
grep -q 'loaded D7B1\|loaded 0000WRONG' "$tmp/fs.out" || bad "the srcversion failure is not reported: $(grep -m1 loaded "$tmp/fs.out")"
unchanged fs "another srcversion: after the restore"
U_NEW=$U_NEW_KEEP
[ $fail = $before ] && ok "a host that never configures, a unit that fails to start, a module that loads as another srcversion: each restored to the 16-channel set, byte for byte, dante started again"

# --- refusals, nothing changed
before=$fail
fresh_root w1; printf 'other\n' > "$root$updates/u_audio.ko"; snapshot > "$tmp/before.w1"; refused w1 "a wrong u_audio" 'not the file this replaces'
fresh_root w2; printf 'other\n' > "$root$updates/usb_f_uac2.ko"; snapshot > "$tmp/before.w2"; refused w2 "a wrong usb_f_uac2" 'not the file this replaces'
fresh_root w3; echo '# x' >> "$root/usr/local/sbin/setup-usb-aoip"; snapshot > "$tmp/before.w3"; refused w3 "another setup-usb-aoip" 'not 65d26567'
fresh_root w4; echo '# x' >> "$root$dropins/10-usb-aoip.conf"; snapshot > "$tmp/before.w4"; refused w4 "another 10-usb-aoip.conf" 'not 91449df9'
fresh_root w5; echo other > "$root$dropins/20-usb-aoip-32x32.conf"; snapshot > "$tmp/before.w5"; refused w5 "another 20-usb-aoip-32x32.conf" 'not the file this replaces'
fresh_root w6; cp "$dropin_new" "$root$dropins/20-usb-aoip-32x32.conf"; snapshot > "$tmp/before.w6"; refused w6 "a partial install" 'only part of the usb32 set'
fresh_root l1; echo SOMETHINGELSE > "$root/sys/module/usb_f_uac2/srcversion"; snapshot > "$tmp/before.l1"; refused l1 "other modules loaded" 'not the installed 16-channel pair'
fresh_root h1; echo suspended > "$root/sys/class/udc/1000480000.usb/state"; snapshot > "$tmp/before.h1"; refused h1 "USB not configured" 'not configured/high-speed'
fresh_root m1; echo 'mode=hb624' > "$root/run/usb-aoip-32"; snapshot > "$tmp/before.m1"; refused m1 "the experiment's marker" 'setup-usb-aoip-32 rollback first'
fresh_root m2; mkdir -p "$root/sys/kernel/config/usb_gadget/usb-aoip-32"; snapshot > "$tmp/before.m2"; refused m2 "the experiment's gadget" 'setup-usb-aoip-32 rollback first'
for u in usb16x16-dante-candidate usb16x16-aes67 usb16x16-apply usb16x16-dante-rate; do
  fresh_root "u$u"; touch "$state/$u.service"; snapshot > "$tmp/before.u$u"; refused "u$u" "$u running" "$u.service is running"
done
fresh_root b1; SIM_BUSY=usb16x16-apply.service; export SIM_BUSY; refused b1 "an apply activating" 'usb16x16-apply.service is running'; unset SIM_BUSY
fresh_root o1; rm "$root/etc/usb16x16/dante/transport.conf"; snapshot > "$tmp/before.o1"; refused o1 "no transport.conf" 'owner side is not ready'
fresh_root o2; printf 'USB_CHANNELS=32\nUSB_CHANNELS=16\n' > "$root/etc/usb16x16/dante/transport.conf"; snapshot > "$tmp/before.o2"; refused o2 "USB_CHANNELS=16 last" 'USB_CHANNELS=16'
fresh_root o3; cp "$repo/install/dev-unit/wrapper-dc0db95a/usb16x16-dante-start-transport" "$root/usr/local/libexec/usb16x16-dante/usb16x16-dante-start"; snapshot > "$tmp/before.o3"
grep -q USB_CHANNELS "$root/usr/local/libexec/usb16x16-dante/usb16x16-dante-start" && bad "wrapper dc0db95a knows USB_CHANNELS: pick another stand-in"
refused o3 "the start wrapper dc0db95a (no USB_CHANNELS)" 'owner side is not ready'
fresh_root o4; printf 'old owner\n' > "$root/usr/local/libexec/usb16x16-dante/usb16x16-dante-owner"; snapshot > "$tmp/before.o4"; refused o4 "an owner without --usb-channels" 'owner side is not ready'
fresh_root t1; echo '# x' >> "$bundle/setup-usb-aoip-32x32"; refused t1 "a changed gadget script in the bundle" 'not the pinned'
fresh_root t2; echo '# x' >> "$bundle/20-usb-aoip-32x32.conf"; refused t2 "a changed drop-in in the bundle" 'not the pinned'
fresh_root t3; echo x >> "$bundle/build/usb32/usb_f_uac2.ko"; refused t3 "another usb_f_uac2 build" 'not the pinned'
fresh_root t4; rm -rf "$bundle/build"; refused t4 "nothing built" 'build-usb32.sh first'
fresh_root k1; echo stale > "$root$updates/u_audio.ko.pre-usb32"; snapshot > "$tmp/before.k1"; refused k1 "a kept copy with another hash" 'exists with another hash'
fresh_root e1; refused e1 "a rollback with nothing kept" 'no verified' rollback
fresh_root e2; refused e2 "an unknown option" 'usage' install --now
USB_AOIP_TEST_U_AUDIO_NEW=$U_NEW "$bundle/install-usb32-gadget.sh" install >/dev/null 2>&1 && bad "test override accepted without USB_AOIP_TEST_ROOT"
[ $fail = $before ] && ok "refused, nothing changed: wrong modules, setup-usb-aoip, drop-ins, a partial install, other modules loaded, USB down, the experiment gadget, candidate / aes67 / apply / rate units, the owner side not ready (no key, 16, old wrapper, old owner), a changed bundle, nothing built, a stale kept copy, a rollback with nothing kept, an unknown option, the test override"

# --- --force-owner-later
before=$fail
fresh_root z; printf 'IDLE_PHASE=60\n' > "$root/etc/usb16x16/dante/transport.conf"
run install --force-owner-later > "$tmp/z.out" 2>&1 || bad "install --force-owner-later failed: $(tail -2 "$tmp/z.out")"
[ "$(cat "$root$g/p_chmask")" = 4294967295 ] || bad "--force-owner-later did not install"
run rollback > "$tmp/z2.out" 2>&1 || bad "rollback at USB_CHANNELS absent failed: $(tail -2 "$tmp/z2.out")"
[ $fail = $before ] && ok "--force-owner-later installs without the owner side; rollback with USB_CHANNELS absent needs no flag"

[ $fail = 0 ] && echo "test-install-usb32-gadget: all passed" || echo "test-install-usb32-gadget: FAILED"
exit $fail
