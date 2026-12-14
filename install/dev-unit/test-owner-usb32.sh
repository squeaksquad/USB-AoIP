#!/bin/bash
# Off-Pi tests for the USB 32 x 32 owner bundle (owner e30b5639, the start
# wrapper with PRIME_ANCHOR / TIE_PITCH / STARVE_FLOOR, transport-usb32.conf):
# staging, install without a restart, install-usb32-gadget.sh's owner gate,
# rollback and its guards, and the refusals. Against a stand-in root.
# Run: bash install/dev-unit/test-owner-usb32.sh
set -uo pipefail
repo=$(cd "$(dirname "$0")/../.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/usb-aoip-owner-usb32.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
fail=0
ok()  { echo "ok   $*"; }
bad() { echo "FAIL $*"; fail=1; }
sha() { if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -c1-64; else shasum -a 256 "$1" | cut -c1-64; fi; }
pin() { sed -n "s/^$1=\([0-9a-f]*\)\$/\1/p" "$2"; }

installer=$repo/install/dev-unit/install-owner-usb32.sh
gadget_installer=$repo/install/dev-unit/install-usb32-gadget.sh
old_wrapper=$repo/install/dev-unit/wrapper-dc0db95a/usb16x16-dante-start-transport
new_wrapper=$repo/dante/service/usb16x16-dante-start-transport
old_transport=$repo/dante/service/transport-idlephase.conf
new_transport=$repo/dante/service/transport-usb32.conf

# --- pins
before=$fail
[ "$(pin OWNER_NEW "$installer")" = e30b5639085a276d29f3086791ee8acbaee3554683fbd57f8de7ca3e600d2563 ] || bad "OWNER_NEW is not e30b5639"
[ "$(pin OWNER_OLD "$installer")" = "$(pin OWNER_NEW "$repo/install/dev-unit/install-owner-txtalk.sh")" ] || bad "OWNER_OLD is not install-owner-txtalk.sh's OWNER_NEW"
[ "$(pin WRAPPER_OLD "$installer")" = "$(sha "$old_wrapper")" ] || bad "WRAPPER_OLD is not wrapper-dc0db95a"
[ "$(pin WRAPPER_OLD "$installer")" = "$(pin START_WRAPPER "$repo/install/dev-unit/install-owner-txtalk.sh")" ] || bad "WRAPPER_OLD is not install-owner-txtalk.sh's START_WRAPPER"
[ "$(pin WRAPPER_NEW "$installer")" = "$(sha "$new_wrapper")" ] || bad "WRAPPER_NEW is not dante/service/usb16x16-dante-start-transport ($(sha "$new_wrapper" | cut -c1-8))"
[ "$(pin TRANSPORT_OLD "$installer")" = "$(sha "$old_transport")" ] || bad "TRANSPORT_OLD is not transport-idlephase.conf"
[ "$(pin TRANSPORT_NEW "$installer")" = "$(sha "$new_transport")" ] || bad "TRANSPORT_NEW is not transport-usb32.conf ($(sha "$new_transport" | cut -c1-8))"
grep -v '^USB_CHANNELS=' "$new_transport" > "$tmp/base.conf"
[ "$(pin TRANSPORT_NEW_BASE "$installer")" = "$(sha "$tmp/base.conf")" ] || bad "TRANSPORT_NEW_BASE is not transport-usb32.conf without USB_CHANNELS"
[ "$(pin U_AUDIO_USB32 "$installer")" = "$(pin U_AUDIO_NEW "$gadget_installer")" ] || bad "U_AUDIO_USB32 is not install-usb32-gadget.sh's U_AUDIO_NEW"
grep -q '^suffix=\.pre-usb32$' "$installer" || bad "the kept copies are not *.pre-usb32"
grep -q '^USB_CHANNELS=32$' "$new_transport" || bad "transport-usb32.conf does not set USB_CHANNELS=32 as install-usb32-gadget.sh reads it"
[ $fail = $before ] && ok "pins: owner e30b5639, the repository's wrapper and transport-usb32.conf, replacing 201667ed / dc0db95a / 6818176f; kept as *.pre-usb32"

# --- staging
before=$fail
bash "$repo/install/dev-unit/stage-owner-usb32.sh" "$tmp/bundle" > "$tmp/stage.out" 2>&1 || bad "staging failed (is owner-usb32.sha256 current?): $(head -3 "$tmp/stage.out")"
[ -x "$tmp/bundle/install-owner-usb32.sh" ] || { echo "test-owner-usb32: FAILED"; exit 1; }
cmp -s "$tmp/bundle/owner-usb32.sha256" "$repo/install/dev-unit/owner-usb32.sha256" || bad "the staged list is not the repository's"
grep -q "^manifest_sha256=$(sha "$tmp/bundle/owner-usb32.sha256")\$" "$tmp/bundle/install-owner-usb32.sh" || bad "the installer does not carry the list's hash"
for f in src/dante/owner/main.cpp src/dante/owner/prime_anchor.hpp src/dante/owner/starve.hpp src/dante/owner/servo.hpp \
         src/dsp-core/include/usb16x16/bridge_core.hpp src/dsp-core/src/bridge_core.cpp src/dsp-core/src/input_strip.cpp \
         usb16x16-dante-start-transport transport-usb32.conf build-owner-usb32.sh; do
  grep -q "  $f\$" "$tmp/bundle/owner-usb32.sha256" || bad "$f is not pinned in the list"
done
listed=$(wc -l < "$tmp/bundle/owner-usb32.sha256" | tr -d ' ')
present=$(cd "$tmp/bundle" && find build-owner-usb32.sh usb16x16-dante-start-transport transport-usb32.conf src -type f | wc -l | tr -d ' ')
[ "$listed" = "$present" ] || bad "the list has $listed entries for $present files"
[ "$present" = 24 ] || bad "the bundle has $present files, not 21 sources and 3 others"
mkdir -p "$tmp/repo/install" "$tmp/repo/dante"
cp -R "$repo/install/dev-unit" "$tmp/repo/install/"
cp -R "$repo/dante/service" "$tmp/repo/dante/"
bash "$tmp/repo/install/dev-unit/stage-owner-usb32.sh" "$tmp/copy-bundle" >/dev/null 2>&1 || bad "a copy of the repository (frozen sources and dante/service only) does not stage as is"
cp "$tmp/repo/install/dev-unit/owner-usb32-src/dante/owner/prime_anchor.hpp" "$tmp/keep"
echo "// changed" >> "$tmp/repo/install/dev-unit/owner-usb32-src/dante/owner/prime_anchor.hpp"
bash "$tmp/repo/install/dev-unit/stage-owner-usb32.sh" "$tmp/copy-bundle" > "$tmp/changed.out" 2>&1 && bad "a changed frozen prime_anchor.hpp staged"
grep -q 'prime_anchor.hpp' "$tmp/changed.out" || bad "the refusal does not name prime_anchor.hpp"
cp "$tmp/keep" "$tmp/repo/install/dev-unit/owner-usb32-src/dante/owner/prime_anchor.hpp"
echo "# changed" >> "$tmp/repo/dante/service/usb16x16-dante-start-transport"
bash "$tmp/repo/install/dev-unit/stage-owner-usb32.sh" "$tmp/copy-bundle" > "$tmp/changed.out" 2>&1 && bad "a changed wrapper staged"
grep -q 'usb16x16-dante-start-transport' "$tmp/changed.out" || bad "the refusal does not name the wrapper"
[ $fail = $before ] && ok "the bundle stages ($listed files, list $(sha "$tmp/bundle/owner-usb32.sha256" | cut -c1-8)), is the pinned one, and a changed source or wrapper fails staging"

# --- stand-in unit
cat > "$tmp/systemctl" <<'STUB'
#!/bin/bash
echo "$*" >> "$SYSTEMCTL_LOG"
if [ "$1" = is-active ]; then
  case " ${SYSTEMCTL_ACTIVE-usb16x16-dante.service usb-16x16.service} " in *" $2 "*) echo active; exit 0 ;; *) echo inactive; exit 3 ;; esac
fi
exit 0
STUB
cat > "$tmp/journalctl" <<'STUB'
#!/bin/bash
echo "$*" >> "$SYSTEMCTL_LOG"
echo "OWNER start"
STUB
chmod 755 "$tmp/systemctl" "$tmp/journalctl"
printf 'old owner stand-in --dante-tx-channels\n' > "$tmp/old-owner"
mkdir -p "$tmp/bundle/out"
printf 'new owner stand-in --usb-channels --prime-anchor\n' > "$tmp/bundle/out/usb16x16-dante-owner"
OWNER_OLD=$(sha "$tmp/old-owner") OWNER_NEW=$(sha "$tmp/bundle/out/usb16x16-dante-owner")
printf 'usb32 u_audio stand-in\n' > "$tmp/u_audio-usb32"; U_AUDIO_USB32=$(sha "$tmp/u_audio-usb32")
owner=/usr/local/libexec/usb16x16-dante/usb16x16-dante-owner start=/usr/local/libexec/usb16x16-dante/usb16x16-dante-start
transport=/etc/usb16x16/dante/transport.conf
dropin=/etc/systemd/system/usb-16x16.service.d/20-usb-aoip-32x32.conf
u_audio=/lib/modules/6.18.34+rpt-rpi-2712/updates/usb-16x16/u_audio.ko
fn=/sys/kernel/config/usb_gadget/usb-aoip/functions/uac2.usb0
fresh_root() {
  root=$tmp/root.$1; rm -rf "$root"
  mkdir -p "$root/usr/local/libexec/usb16x16-dante" "$root/etc/usb16x16/dante" "$root/run/usb16x16-dante" \
           "$root/etc/systemd/system/usb-16x16.service.d" "$root${u_audio%/*}" "$root$fn"
  cp "$tmp/old-owner" "$root$owner"
  cp "$old_wrapper" "$root$start"
  cp "$old_transport" "$root$transport"
  printf 'old u_audio stand-in\n' > "$root$u_audio"
  printf 'METERS=1\n' > "$root/etc/usb16x16/dante/owner.conf"
  ( cd "$root" && find . -type f | LC_ALL=C sort | while read -r f; do printf '%s  %s\n' "$(sha "$f")" "$f"; done ) > "$tmp/before.$1"
  : > "$tmp/systemctl.log"
}
snapshot() { ( cd "$root" && find . -type f | LC_ALL=C sort | while read -r f; do printf '%s  %s\n' "$(sha "$f")" "$f"; done ); }
env_test() { env USB_AOIP_TEST_ROOT="$root" USB_AOIP_TEST_SYSTEMCTL="$tmp/systemctl" USB_AOIP_TEST_JOURNALCTL="$tmp/journalctl" \
  USB_AOIP_TEST_SETTLE=0 SYSTEMCTL_LOG="$tmp/systemctl.log" "$@"; }
run() { env_test USB_AOIP_TEST_OWNER_OLD="$OWNER_OLD" USB_AOIP_TEST_OWNER_NEW="$OWNER_NEW" USB_AOIP_TEST_U_AUDIO_USB32="$U_AUDIO_USB32" \
  "${bundle:-$tmp/bundle}/install-owner-usb32.sh" "$@"; }
gate() { env_test "$gadget_installer" status 2>/dev/null | sed -n 's/.*owner side ready for 32: //p'; }
unchanged() { snapshot | diff "$tmp/before.$1" - >/dev/null || bad "$2: the root changed"; }
no_restart() { grep -qE '^(stop|start|restart) ' "$tmp/systemctl.log" && bad "$1: the unit was stopped or started"; }
refused() {   # refused TAG WHAT PATTERN [mode]: the run fails, says PATTERN, and changes nothing
  local out=$tmp/refused.out
  if run "${4:-install}" > "$out" 2>&1; then bad "$2: accepted"; return; fi
  grep -q -- "$3" "$out" || bad "$2: the refusal does not say '$3': $(tail -1 "$out")"
  unchanged "$1" "$2"
  no_restart "$2"
}

# --- empty pins & override guard
before=$fail
fresh_root p
env_test USB_AOIP_TEST_OWNER_OLD="$OWNER_OLD" USB_AOIP_TEST_OWNER_NEW=EMPTY "$tmp/bundle/install-owner-usb32.sh" install > "$tmp/nopins.out" 2>&1 && bad "installed with OWNER_NEW empty"
grep -q 'not pinned' "$tmp/nopins.out" || bad "the empty-pins refusal does not say so"
unchanged p "empty pins"
USB_AOIP_TEST_OWNER_NEW=$OWNER_NEW "$tmp/bundle/install-owner-usb32.sh" install >/dev/null 2>&1 && bad "test override accepted without USB_AOIP_TEST_ROOT"
[ $fail = $before ] && ok "empty pins refused and the test override guard holds"

# --- install: no restart, the gadget installer's gate opens
before=$fail
fresh_root a
[ "$(gate)" = no ] || bad "install-usb32-gadget.sh's gate is open before the install: $(gate)"
run install > "$tmp/install.out" 2>&1 || bad "install failed: $(tail -3 "$tmp/install.out")"
[ "$(sha "$root$owner")" = "$OWNER_NEW" ] || bad "owner not replaced"
[ "$(sha "$root$start")" = "$(sha "$new_wrapper")" ] || bad "wrapper not replaced"
[ "$(sha "$root$transport")" = "$(sha "$new_transport")" ] || bad "transport.conf not replaced"
[ "$(sha "$root$owner.pre-usb32")" = "$OWNER_OLD" ] || bad "old owner not kept"
[ "$(sha "$root$start.pre-usb32")" = "$(sha "$old_wrapper")" ] || bad "old wrapper not kept"
[ "$(sha "$root$transport.pre-usb32")" = "$(sha "$old_transport")" ] || bad "old transport.conf not kept"
[ -x "$root$start" ] || bad "the wrapper is not executable"
[ "$(stat -c %a "$root$transport" 2>/dev/null || stat -f %Lp "$root$transport")" = 644 ] || bad "transport.conf is not 644"
find "$root" -name '*undo*' -o -name '*.new' | grep -q . && bad "undo or .new files left behind"
no_restart "install"
grep -q 'install-usb32-gadget.sh install' "$tmp/install.out" || bad "install does not name the next step"
[ "$(gate)" = yes ] || bad "install-usb32-gadget.sh's gate is not open after the install: $(gate)"
USB16X16_DANTE_CONF="$root/etc/usb16x16/dante/owner.conf" USB16X16_DANTE_TRANSPORT="$root$transport" USB16X16_DANTE_INFERNO_CONF=/nonexistent \
  "$root$start" --print | tr '\n' ' ' | grep -q -- '--usb-channels 32 --prime-anchor --tie-pitch --starve-floor 41 ' || bad "the installed wrapper and transport.conf do not give the measured flags"
snapshot > "$tmp/after.a"; : > "$tmp/systemctl.log"
run install > "$tmp/again.out" 2>&1 || bad "second install failed"
grep -q 'already installed' "$tmp/again.out" || bad "second install did not say already installed"
snapshot | diff "$tmp/after.a" - >/dev/null || bad "second install changed the root"
no_restart "second install"
[ $fail = $before ] && ok "install replaces the three, keeps *.pre-usb32, restarts nothing, opens install-usb32-gadget.sh's gate; a second install does nothing"

# --- install with the gadget already 32 wide (--force-owner-later): installs, says restart, does not
before=$fail
fresh_root f; printf '[Service]\n' > "$root$dropin"
run install > "$tmp/f.out" 2>&1 || bad "install with a 32-wide gadget failed: $(tail -2 "$tmp/f.out")"
grep -q 'systemctl restart usb16x16-dante.service' "$tmp/f.out" || bad "install with a 32-wide gadget does not say to restart"
no_restart "install with a 32-wide gadget"
[ $fail = $before ] && ok "with the gadget already 32 wide, install goes ahead and says to restart the owner"

# --- rollback guards, then rollback
before=$fail
root=$tmp/root.a
cp "$root$transport" "$tmp/t.keep"
printf '[Service]\n' > "$root$dropin"; snapshot > "$tmp/before.a2"; : > "$tmp/systemctl.log"
refused a2 "rollback with the usb32 drop-in" 'gadget is 32 wide' rollback
rm "$root$dropin"; cp "$tmp/u_audio-usb32" "$root$u_audio"; snapshot > "$tmp/before.a2"
refused a2 "rollback with the usb32 u_audio" 'u_audio.ko is the usb32' rollback
printf 'old u_audio stand-in\n' > "$root$u_audio"; echo 4294967295 > "$root$fn/p_chmask"; snapshot > "$tmp/before.a2"
refused a2 "rollback with a 32-wide gadget in configfs" 'p_chmask is 4294967295' rollback
echo 65535 > "$root$fn/p_chmask"
echo '# edited' >> "$root$transport"; snapshot > "$tmp/before.a2"
refused a2 "rollback with transport.conf edited elsewhere" 'only its USB_CHANNELS line may differ' rollback
sed 's/^USB_CHANNELS=32$/USB_CHANNELS=16/' "$tmp/t.keep" > "$root$transport"
run status > "$tmp/st.out" 2>&1; grep -q 'new, USB_CHANNELS=16' "$tmp/st.out" || bad "status does not show transport.conf at USB_CHANNELS=16: $(grep transport.conf "$tmp/st.out" | head -1)"
: > "$tmp/systemctl.log"
run rollback > "$tmp/rb.out" 2>&1 || bad "rollback at USB_CHANNELS=16 failed: $(tail -2 "$tmp/rb.out")"
grep -q '^stop usb16x16-dante.service$' "$tmp/systemctl.log" && grep -q '^start usb16x16-dante.service$' "$tmp/systemctl.log" || bad "rollback did not stop and start the unit"
rm -f "$root$fn/p_chmask"
snapshot | diff "$tmp/before.a" - >/dev/null || bad "rollback did not restore every byte"
[ -e "$root$owner.pre-usb32" ] && bad "rollback left the kept owner"
snapshot > "$tmp/before.a"; : > "$tmp/systemctl.log"
refused a "a second rollback" 'no verified' rollback
run install >/dev/null 2>&1 || bad "install after rollback failed"
grep -v '^USB_CHANNELS=' "$root$transport" > "$tmp/t2"; cp "$tmp/t2" "$root$transport"
run rollback > "$tmp/rb2.out" 2>&1 || bad "rollback with USB_CHANNELS removed failed: $(tail -2 "$tmp/rb2.out")"
[ "$(sha "$root$transport")" = "$(sha "$old_transport")" ] || bad "rollback with USB_CHANNELS removed did not restore transport.conf"
[ $fail = $before ] && ok "rollback refused while the gadget is 32 wide (drop-in, module, configfs) or transport.conf was edited otherwise; at USB_CHANNELS=16 or without it, restores every byte and restarts"

# --- refusals
before=$fail
fresh_root w; printf 'other\n' > "$root$owner"; snapshot > "$tmp/before.w"; refused w "a wrong owner" 'not the'
fresh_root s; echo '# other' >> "$root$start"; snapshot > "$tmp/before.s"; refused s "another start wrapper" 'not the dc0db95a'
fresh_root t; echo 'USB_CHANNELS=32' >> "$root$transport"; snapshot > "$tmp/before.t"; refused t "USB_CHANNELS added by hand" 'added by hand'
fresh_root c; SYSTEMCTL_ACTIVE="usb16x16-dante.service usb16x16-dante-candidate.service" refused c "the candidate launcher running" 'candidate is running'
fresh_root y; SYSTEMCTL_ACTIVE="usb16x16-dante.service usb16x16-apply.service" refused y "an apply in progress" 'usb16x16-apply.service is running'
fresh_root z; SYSTEMCTL_ACTIVE="usb16x16-dante.service usb16x16-dante-rate.service" refused z "a rate change in progress" 'usb16x16-dante-rate.service is running'
fresh_root m; cp -R "$tmp/bundle" "$tmp/tampered"; echo "// x" >> "$tmp/tampered/src/dante/owner/main.cpp"
bundle=$tmp/tampered refused m "a tampered bundle" 'stage the bundle again'
fresh_root l; cp -R "$tmp/bundle" "$tmp/relisted"; echo "0000  extra" >> "$tmp/relisted/owner-usb32.sha256"
bundle=$tmp/relisted refused l "a changed list" 'not the list this script pins'
fresh_root n; cp -R "$tmp/bundle" "$tmp/unbuilt"; rm -rf "$tmp/unbuilt/out"
bundle=$tmp/unbuilt refused n "nothing built" 'build-owner-usb32.sh first'
fresh_root o; cp -R "$tmp/bundle" "$tmp/otherbuild"; printf 'another build\n' > "$tmp/otherbuild/out/usb16x16-dante-owner"
bundle=$tmp/otherbuild refused o "another build" 'not the pinned'
fresh_root k; printf 'stale\n' > "$root$start.pre-usb32"; snapshot > "$tmp/before.k"; refused k "a kept copy with another hash" 'exists with another hash'
fresh_root e; refused e "a rollback with nothing kept" 'no verified' rollback
[ $fail = $before ] && ok "refused, nothing changed: a wrong owner, wrapper or transport.conf, the candidate, an apply, a rate change, a tampered bundle or list, nothing built, another build, a stale kept copy, a rollback with nothing kept"

[ $fail = 0 ] && echo "test-owner-usb32: all passed" || echo "test-owner-usb32: FAILED"
exit $fail
