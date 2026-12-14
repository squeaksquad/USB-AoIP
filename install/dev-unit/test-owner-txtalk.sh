#!/bin/bash
# Off-Pi tests for the owner 201667ed (Dante TX matrix + Talkback) dev-unit
# bundle: staging, install, the unit as the one-off deploy-root.sh left it,
# rollback and its guards, and the refusals. Against a stand-in root.
# Run: bash install/dev-unit/test-owner-txtalk.sh
set -uo pipefail
repo=$(cd "$(dirname "$0")/../.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/usb-aoip-owner-txtalk.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
fail=0
ok()  { echo "ok   $*"; }
bad() { echo "FAIL $*"; fail=1; }
sha() { if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -c1-64; else shasum -a 256 "$1" | cut -c1-64; fi; }
pin() { sed -n "s/^$1=\([0-9a-f]*\)\$/\1/p" "$2"; }

installer=$repo/install/dev-unit/install-owner-txtalk.sh
start_wrapper=$repo/install/dev-unit/wrapper-dc0db95a/usb16x16-dante-start-transport
inferno_src=$repo/dante/config/asound-inferno-owner-usb-aoip-rate882.conf

# --- pins
before=$fail
[ "$(pin OWNER_NEW "$installer")" = 201667ed6314a8588f4173bec25721832ffcc076868c926e02fa392daca97145 ] || bad "OWNER_NEW is not 201667ed"
[ "$(pin RUNNER_NEW "$installer")" = e7e9fcb6801764f0fd78654056240f0f4a4c6df1c504c82acfbb9694c439f16b ] || bad "RUNNER_NEW is not e7e9fcb6"
[ "$(pin OWNER_OLD "$installer")" = "$(pin OWNER_NEW "$repo/install/dev-unit/install-owner-strips.sh")" ] || bad "OWNER_OLD is not install-owner-strips.sh's OWNER_NEW"
[ "$(pin RUNNER_OLD "$installer")" = "$(pin RUNNER_NEW "$repo/install/dev-unit/install-owner-strips.sh")" ] || bad "RUNNER_OLD is not install-owner-strips.sh's RUNNER_NEW"
[ "$(pin START_WRAPPER "$installer")" = "$(sha "$start_wrapper")" ] || bad "START_WRAPPER is not install/dev-unit/wrapper-dc0db95a/usb16x16-dante-start-transport"
[ "$(pin START_WRAPPER "$installer")" = "$(pin WRAPPER_NEW "$repo/install/dev-unit/install-dante-rx32.sh")" ] || bad "START_WRAPPER is not install-dante-rx32.sh's WRAPPER_NEW"
grep -q '^suffix=\.pre-tx-talkback$' "$installer" || bad "the kept copies are not *.pre-tx-talkback"
[ $fail = $before ] && ok "pins: owner 201667ed, runner e7e9fcb6, replacing strips' 22f73f2f / e3e5900f under wrapper dc0db95a; kept as *.pre-tx-talkback"

# --- staging
before=$fail
bash "$repo/install/dev-unit/stage-owner-txtalk.sh" "$tmp/bundle" > "$tmp/stage.out" 2>&1 || bad "staging failed (is owner-txtalk.sha256 current?): $(head -3 "$tmp/stage.out")"
[ -x "$tmp/bundle/install-owner-txtalk.sh" ] || { echo "test-owner-txtalk: FAILED"; exit 1; }
cmp -s "$tmp/bundle/owner-txtalk.sha256" "$repo/install/dev-unit/owner-txtalk.sha256" || bad "the staged list is not the repository's"
grep -q "^manifest_sha256=$(sha "$tmp/bundle/owner-txtalk.sha256")\$" "$tmp/bundle/install-owner-txtalk.sh" || bad "the installer does not carry the list's hash"
for f in src/dante/owner/main.cpp src/dante/owner/dante_tx.hpp src/dante/owner/monitor_ctl.hpp src/dante/owner/usb_return.hpp \
         src/dsp-core/include/usb16x16/bridge_core.hpp src/dsp-core/include/usb16x16/input_strip.hpp \
         src/dsp-core/src/bridge_core.cpp src/dsp-core/src/input_strip.cpp src/dsp-core/src/dsp_offline.cpp \
         src/dsp-core/CMakeLists.txt src/dsp-compiler/fixtures/pinned-strips-vector.dsp build-owner-txtalk.sh; do
  grep -q "  $f\$" "$tmp/bundle/owner-txtalk.sha256" || bad "$f is not pinned in the list"
done
listed=$(wc -l < "$tmp/bundle/owner-txtalk.sha256" | tr -d ' ')
present=$(cd "$tmp/bundle" && find build-owner-txtalk.sh src -type f | wc -l | tr -d ' ')
[ "$listed" = "$present" ] || bad "the list has $listed entries for $present files"
# Each owner source is 201667ed's, frozen in owner-txtalk-src/ when the point of record moved to
# e30b5639 (2026-12-14): main.cpp bea0188c, and the rest as install/pins.sha256 pinned them then.
grep -q '^bea0188cd2c552ac8f91126b3d63b0939617f45c1627fb1aeecc1421c524c204  src/dante/owner/main.cpp$' "$tmp/bundle/owner-txtalk.sha256" ||
  bad "the bundle's main.cpp is not 201667ed's bea0188c"
( cd "$repo/install/dev-unit/owner-txtalk-src" && find dante dsp-core/include dsp-core/src/bridge_core.cpp dsp-core/src/input_strip.cpp -type f ) | while read -r f; do
  grep -q "^$(sha "$repo/install/dev-unit/owner-txtalk-src/$f")  src/$f\$" "$tmp/bundle/owner-txtalk.sha256" || bad "frozen $f is not in the bundle as is"
done

mkdir -p "$tmp/repo/install"
cp -R "$repo/install/dev-unit" "$tmp/repo/install/"
bash "$tmp/repo/install/dev-unit/stage-owner-txtalk.sh" "$tmp/copy-bundle" >/dev/null 2>&1 || bad "a copy of the repository (the frozen files only) does not stage as is"
cp "$tmp/repo/install/dev-unit/owner-txtalk-src/dsp-core/src/dsp_offline.cpp" "$tmp/keep.cpp"
echo "// changed" >> "$tmp/repo/install/dev-unit/owner-txtalk-src/dsp-core/src/dsp_offline.cpp"
bash "$tmp/repo/install/dev-unit/stage-owner-txtalk.sh" "$tmp/copy-bundle" > "$tmp/changed.out" 2>&1 && bad "a changed frozen dsp_offline.cpp staged"
grep -q 'dsp_offline.cpp' "$tmp/changed.out" || bad "the refusal does not name dsp_offline.cpp"
cp "$tmp/keep.cpp" "$tmp/repo/install/dev-unit/owner-txtalk-src/dsp-core/src/dsp_offline.cpp"
echo "// changed" >> "$tmp/repo/install/dev-unit/owner-txtalk-src/dante/owner/dante_tx.hpp"
bash "$tmp/repo/install/dev-unit/stage-owner-txtalk.sh" "$tmp/copy-bundle" > "$tmp/changed.out" 2>&1 && bad "a changed frozen dante_tx.hpp staged"
grep -q 'dante_tx.hpp' "$tmp/changed.out" || bad "the refusal does not name dante_tx.hpp"
[ $fail = $before ] && ok "the bundle stages ($listed files, list $(sha "$tmp/bundle/owner-txtalk.sha256" | cut -c1-8)), is the pinned one, holds 201667ed's frozen sources, and a changed source fails staging"

# --- stand-in unit
cat > "$tmp/systemctl" <<'STUB'
#!/bin/bash
echo "$*" >> "$SYSTEMCTL_LOG"
if [ "$1" = is-active ]; then
  # As the real one: prints the state, exits 3 for anything not active.
  case " ${SYSTEMCTL_ACTIVE-usb16x16-dante.service} " in *" $2 "*) echo active; exit 0 ;; *) echo inactive; exit 3 ;; esac
fi
exit 0
STUB
cat > "$tmp/journalctl" <<'STUB'
#!/bin/bash
echo "$*" >> "$SYSTEMCTL_LOG"
echo "OWNER start"
echo "MONITOR following state=/run/usb-aoip-monitor/state mark=\"usb16x16 talkback v1\""
echo "DANTETX first state=default map=0..15 playback=16"
STUB
chmod 755 "$tmp/systemctl" "$tmp/journalctl"
printf 'old owner stand-in\n' > "$tmp/old-owner"; printf 'old runner stand-in\n' > "$tmp/old-runner"
mkdir -p "$tmp/bundle/out"
printf 'new owner stand-in\n' > "$tmp/bundle/out/usb16x16-dante-owner"; printf 'new runner stand-in\n' > "$tmp/bundle/out/usb16x16-dsp-offline"
OWNER_OLD=$(sha "$tmp/old-owner") RUNNER_OLD=$(sha "$tmp/old-runner")
OWNER_NEW=$(sha "$tmp/bundle/out/usb16x16-dante-owner") RUNNER_NEW=$(sha "$tmp/bundle/out/usb16x16-dsp-offline")
owner=/usr/local/libexec/usb16x16-dante/usb16x16-dante-owner runner=/usr/local/libexec/usb16x16-dsp-offline
inferno=/etc/usb16x16/dante/asound-inferno-owner.conf dante_tx=/var/lib/usb16x16-apply/dante-tx
fresh_root() {
  root=$tmp/root.$1; rm -rf "$root"
  mkdir -p "$root/usr/local/libexec/usb16x16-dante" "$root/etc/usb16x16/dante" "$root/var/lib/usb16x16-apply" "$root/run/usb16x16-dante"
  cp "$tmp/old-owner" "$root$owner"
  cp "$tmp/old-runner" "$root$runner"
  cp "$start_wrapper" "$root/usr/local/libexec/usb16x16-dante/usb16x16-dante-start"
  cp "$inferno_src" "$root$inferno"
  printf 'METERS=1\n' > "$root/etc/usb16x16/dante/owner.conf"
  ( cd "$root" && find . -type f | LC_ALL=C sort | while read -r f; do printf '%s  %s\n' "$(sha "$f")" "$f"; done ) > "$tmp/before.$1"
  : > "$tmp/systemctl.log"
}
snapshot() { ( cd "$root" && find . -type f | LC_ALL=C sort | while read -r f; do printf '%s  %s\n' "$(sha "$f")" "$f"; done ); }
env_test() { env USB_AOIP_TEST_ROOT="$root" USB_AOIP_TEST_SYSTEMCTL="$tmp/systemctl" USB_AOIP_TEST_JOURNALCTL="$tmp/journalctl" \
  USB_AOIP_TEST_SETTLE=0 SYSTEMCTL_LOG="$tmp/systemctl.log" "$@"; }
run_nopins() { env_test USB_AOIP_TEST_OWNER_OLD="$OWNER_OLD" USB_AOIP_TEST_RUNNER_OLD="$RUNNER_OLD" \
  USB_AOIP_TEST_OWNER_NEW=EMPTY USB_AOIP_TEST_RUNNER_NEW=EMPTY "${bundle:-$tmp/bundle}/install-owner-txtalk.sh" "$@"; }
run() { env_test USB_AOIP_TEST_OWNER_OLD="$OWNER_OLD" USB_AOIP_TEST_RUNNER_OLD="$RUNNER_OLD" \
  USB_AOIP_TEST_OWNER_NEW="$OWNER_NEW" USB_AOIP_TEST_RUNNER_NEW="$RUNNER_NEW" "${bundle:-$tmp/bundle}/install-owner-txtalk.sh" "$@"; }
unchanged() { snapshot | diff "$tmp/before.$1" - >/dev/null || bad "$2: the root changed"; }
refused() {   # refused TAG WHAT PATTERN [mode]: the run fails, says PATTERN, and changes nothing
  local out=$tmp/refused.out
  if run "${4:-install}" > "$out" 2>&1; then bad "$2: accepted"; return; fi
  grep -q -- "$3" "$out" || bad "$2: the refusal does not say '$3': $(tail -1 "$out")"
  unchanged "$1" "$2"
  grep -qE '^(stop|start) ' "$tmp/systemctl.log" && bad "$2: the unit was stopped or started"
}

# --- empty pins & override guard
before=$fail
fresh_root p
run_nopins install > "$tmp/nopins.out" 2>&1 && bad "installed with OWNER_NEW / RUNNER_NEW empty"
grep -q 'not pinned' "$tmp/nopins.out" || bad "the empty-pins refusal does not say so"
unchanged p "empty pins"
USB_AOIP_TEST_OWNER_NEW=$OWNER_NEW "$tmp/bundle/install-owner-txtalk.sh" install >/dev/null 2>&1 && bad "test override accepted without USB_AOIP_TEST_ROOT"
[ $fail = $before ] && ok "empty pins refused and the test override guard holds"

# --- install
before=$fail
fresh_root a
run install > "$tmp/install.out" 2>&1 || bad "install failed: $(tail -3 "$tmp/install.out")"
[ "$(sha "$root$owner")" = "$OWNER_NEW" ] || bad "owner not replaced"
[ "$(sha "$root$runner")" = "$RUNNER_NEW" ] || bad "runner not replaced"
[ "$(sha "$root$owner.pre-tx-talkback")" = "$OWNER_OLD" ] || bad "old owner not kept as .pre-tx-talkback"
[ "$(sha "$root$runner.pre-tx-talkback")" = "$RUNNER_OLD" ] || bad "old runner not kept as .pre-tx-talkback"
ls "$root/usr/local/libexec/usb16x16-dante/" "$root/usr/local/libexec/" | grep -q 'undo' && bad "undo copies left behind"
grep -q '^stop usb16x16-dante.service$' "$tmp/systemctl.log" && grep -q '^start usb16x16-dante.service$' "$tmp/systemctl.log" || bad "the unit was not stopped and started"
grep -q 'DANTETX first' "$tmp/install.out" || bad "install does not show the owner's DANTETX line"
grep -q 'usb16x16-dante.service is active' "$tmp/install.out" || bad "install does not report the unit active"
snapshot > "$tmp/after.a"
: > "$tmp/systemctl.log"
run install > "$tmp/again.out" 2>&1 || bad "second install failed"
grep -q 'already installed' "$tmp/again.out" || bad "second install did not say already installed"
snapshot | diff "$tmp/after.a" - >/dev/null || bad "second install changed the root"
grep -qE '^(stop|start) ' "$tmp/systemctl.log" && bad "second install stopped or started the unit"
[ $fail = $before ] && ok "install replaces both, keeps *.pre-tx-talkback, restarts once; a second install does nothing"

# --- the unit as deploy-root.sh left it: new binaries, kept copies, no build in the bundle
before=$fail
fresh_root d
cp "$tmp/bundle/out/usb16x16-dante-owner" "$root$owner"; cp "$tmp/bundle/out/usb16x16-dsp-offline" "$root$runner"
cp "$tmp/old-owner" "$root$owner.pre-tx-talkback"; cp "$tmp/old-runner" "$root$runner.pre-tx-talkback"
sed 's/TX_CHANNELS "16"/TX_CHANNELS "32"/' "$inferno_src" > "$root$inferno"
printf 'usb16x16 dante-tx v1\nplayback 32\n' > "$root/run/usb16x16-dante/dante-tx.status"
printf 'MONITOR v=3 gen=1 seq=1 state=applied reason="" t_us=1\nend\n' > "$root/run/usb16x16-dante/monitor.status"
snapshot > "$tmp/before.d"
cp -R "$tmp/bundle" "$tmp/unbuilt"; rm -rf "$tmp/unbuilt/out"
bundle=$tmp/unbuilt run status > "$tmp/status.out" 2>&1 || bad "status failed"
grep -q "usb16x16-dante-owner  *new  *kept: $(echo "$OWNER_OLD" | cut -c1-8)" "$tmp/status.out" || bad "status does not show the owner new with the kept copy: $(grep dante-owner "$tmp/status.out")"
grep -q "usb16x16-dsp-offline  *new  *kept: $(echo "$RUNNER_OLD" | cut -c1-8)" "$tmp/status.out" || bad "status does not show the runner new with the kept copy"
grep -q 'TX_CHANNELS "32"' "$tmp/status.out" || bad "status does not show TX_CHANNELS"
grep -q 'dc0db95a (expected)' "$tmp/status.out" || bad "status does not show the wrapper"
grep -q 'usb16x16-dante-candidate.service *inactive$' "$tmp/status.out" || bad "status does not read an inactive unit as one word: $(grep candidate "$tmp/status.out")"
grep -q 'MONITOR v=3' "$tmp/status.out" || bad "status does not show the monitor status"
grep -q '^[[:space:]]*inactive$' "$tmp/status.out" && bad "status prints a unit's state on a line of its own (systemctl is-active exits 3 when inactive)"
bundle=$tmp/unbuilt run install > "$tmp/d-install.out" 2>&1 || bad "install on the deployed unit failed: $(tail -2 "$tmp/d-install.out")"
grep -q 'already installed' "$tmp/d-install.out" || bad "install on the deployed unit did not say already installed"
unchanged d "install on the deployed unit"
[ $fail = $before ] && ok "the unit as deploy-root.sh left it: status shows new with the kept copies; install does nothing without a build"

# --- rollback guards (on that unit), then rollback
before=$fail
bundle=$tmp/unbuilt refused d "rollback at TX_CHANNELS 32" 'install-dante-tx32.sh rollback first' rollback
cp "$inferno_src" "$root$inferno"; snapshot > "$tmp/before.d"
printf 'DANTE_TX v=1\nmap 16 17 2 3 4 5 6 7 8 9 10 11 12 13 14 15\n' > "$root$dante_tx"; snapshot > "$tmp/before.d"
bundle=$tmp/unbuilt refused d "rollback with a custom Dante TX map" 'Dante outputs back to 1-16' rollback
printf 'DANTE_TX v=1\nmap 0 1 2 - 4 5 6 7 8 9 10 11 12 13 14 15\n' > "$root$dante_tx"; snapshot > "$tmp/before.d"
bundle=$tmp/unbuilt refused d "rollback with an output unassigned" 'Dante outputs back to 1-16' rollback
printf 'garbage\nmap 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15\n' > "$root$dante_tx"; snapshot > "$tmp/before.d"
bundle=$tmp/unbuilt refused d "rollback with an invalid Dante TX file" 'Dante outputs back to 1-16' rollback
printf 'DANTE_TX v=1\nmap 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15\n' > "$root$dante_tx"
: > "$tmp/systemctl.log"
bundle=$tmp/unbuilt run rollback > "$tmp/rb.out" 2>&1 || bad "rollback with the default map and a v3 monitor status failed: $(tail -2 "$tmp/rb.out")"
[ "$(sha "$root$owner")" = "$OWNER_OLD" ] || bad "rollback did not restore the owner"
[ "$(sha "$root$runner")" = "$RUNNER_OLD" ] || bad "rollback did not restore the runner"
[ -e "$root$owner.pre-tx-talkback" ] && bad "rollback left the kept owner"
grep -q '^start usb16x16-dante.service$' "$tmp/systemctl.log" || bad "rollback did not start the unit"
snapshot > "$tmp/before.d"; : > "$tmp/systemctl.log"
bundle=$tmp/unbuilt refused d "a second rollback" 'no verified' rollback
# From a fresh install: rollback restores every byte.
root=$tmp/root.a; : > "$tmp/systemctl.log"
run rollback > "$tmp/rb-a.out" 2>&1 || bad "rollback after install failed: $(tail -2 "$tmp/rb-a.out")"
snapshot | diff "$tmp/before.a" - >/dev/null || bad "rollback did not restore every byte"
run install >/dev/null 2>&1 || bad "install after rollback failed"
[ $fail = $before ] && ok "rollback refused at TX 32, with a non-default, unassigned or invalid Dante TX map; allowed on the default map and a v3 monitor; restores every byte"

# --- refusals
before=$fail
fresh_root w; printf 'other\n' > "$root$owner"; snapshot > "$tmp/before.w"; refused w "a wrong owner" 'not the'
fresh_root r; printf 'other\n' > "$root$runner"; snapshot > "$tmp/before.r"; refused r "a wrong runner" 'not the'
fresh_root s; echo '# other' >> "$root/usr/local/libexec/usb16x16-dante/usb16x16-dante-start"; snapshot > "$tmp/before.s"; refused s "another start wrapper" 'not the dc0db95a'
fresh_root c; SYSTEMCTL_ACTIVE="usb16x16-dante.service usb16x16-dante-candidate.service" refused c "the candidate launcher running" 'candidate is running'
fresh_root y; SYSTEMCTL_ACTIVE="usb16x16-dante.service usb16x16-apply.service" refused y "an apply in progress" 'usb16x16-apply.service is running'
fresh_root z; SYSTEMCTL_ACTIVE="usb16x16-dante.service usb16x16-dante-rate.service" refused z "a rate change in progress" 'usb16x16-dante-rate.service is running'
fresh_root t; cp -R "$tmp/bundle" "$tmp/tampered"; echo "// x" >> "$tmp/tampered/src/dante/owner/dante_tx.hpp"
bundle=$tmp/tampered refused t "a tampered bundle" 'stage the bundle again'
fresh_root l; cp -R "$tmp/bundle" "$tmp/relisted"; echo "0000  extra" >> "$tmp/relisted/owner-txtalk.sha256"
bundle=$tmp/relisted refused l "a changed list" 'not the list this script pins'
fresh_root n; bundle=$tmp/unbuilt refused n "nothing built" 'build-owner-txtalk.sh first'
fresh_root o; cp -R "$tmp/bundle" "$tmp/otherbuild"; printf 'another build\n' > "$tmp/otherbuild/out/usb16x16-dante-owner"
bundle=$tmp/otherbuild refused o "another build" 'not the pinned'
fresh_root k; printf 'stale\n' > "$root$owner.pre-tx-talkback"; snapshot > "$tmp/before.k"; refused k "a kept copy with another hash" 'exists with another hash'
fresh_root e; refused e "a rollback with nothing kept" 'no verified' rollback
[ $fail = $before ] && ok "refused, nothing changed: a wrong owner, runner or wrapper, the candidate, an apply, a rate change, a tampered bundle or list, nothing built, another build, a stale kept copy, a rollback with nothing kept"

[ $fail = 0 ] && echo "test-owner-txtalk: all passed" || echo "test-owner-txtalk: FAILED"
exit $fail
