#!/bin/bash
# Off-Pi tests for the Phase B owner-strips dev-unit bundle scripts.
# Run: bash install/dev-unit/test-owner-strips.sh
set -uo pipefail
repo=$(cd "$(dirname "$0")/../.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/usb-aoip-owner-strips.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
fail=0
ok()  { echo "ok   $*"; }
bad() { echo "FAIL $*"; fail=1; }
sha() { if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -c1-64; else shasum -a 256 "$1" | cut -c1-64; fi; }
pin() { sed -n "s/^$1=\([0-9a-f]*\)\$/\1/p" "$2"; }

installer=$repo/install/dev-unit/install-owner-strips.sh
start_wrapper=$repo/install/dev-unit/wrapper-203c6fa5/usb16x16-dante-start-transport

# --- staging
before=$fail
bash "$repo/install/dev-unit/stage-owner-strips.sh" "$tmp/bundle" > "$tmp/stage.out" 2>&1 || bad "staging failed (is owner-strips.sha256 current?): $(head -3 "$tmp/stage.out")"
[ -x "$tmp/bundle/install-owner-strips.sh" ] || { echo "test-owner-strips: FAILED"; exit 1; }
cmp -s "$tmp/bundle/owner-strips.sha256" "$repo/install/dev-unit/owner-strips.sha256" || bad "the staged list is not the repository's"
grep -q "^manifest_sha256=$(sha "$tmp/bundle/owner-strips.sha256")\$" "$tmp/bundle/install-owner-strips.sh" || bad "the installer does not carry the list's hash"
for f in src/dante/owner/net_mix.hpp src/dante/owner/main.cpp src/dante/owner/dsp_path.hpp \
         src/dante/owner/dsp_live.hpp src/dante/owner/monitor_ctl.hpp src/dante/owner/meter_tap.hpp \
         src/dante/owner/usb_return.hpp \
         src/dsp-core/include/usb16x16/bridge_core.hpp src/dsp-core/include/usb16x16/input_strip.hpp \
         src/dsp-core/src/bridge_core.cpp src/dsp-core/src/input_strip.cpp \
         src/dsp-core/src/dsp_offline.cpp src/dsp-core/src/strip_offline.cpp \
         src/dsp-core/CMakeLists.txt src/dsp-compiler/fixtures/pinned-strips-vector.dsp \
         build-owner-strips.sh; do
  grep -q "  $f\$" "$tmp/bundle/owner-strips.sha256" || bad "$f is not pinned in the list"
done
listed=$(wc -l < "$tmp/bundle/owner-strips.sha256" | tr -d ' ')
present=$(cd "$tmp/bundle" && find build-owner-strips.sh src -type f | wc -l | tr -d ' ')
[ "$listed" = "$present" ] || bad "the list has $listed entries for $present files"
[ "$(pin OWNER_OLD "$installer")" = "$(pin OWNER_NEW "$repo/install/dev-unit/install-owner-sources.sh")" ] || bad "OWNER_OLD is not install-owner-sources.sh's OWNER_NEW"
[ "$(pin RUNNER_OLD "$installer")" = "$(pin RUNNER_NEW "$repo/install/dev-unit/install-owner-sources.sh")" ] || bad "RUNNER_OLD is not install-owner-sources.sh's RUNNER_NEW"
[ "$(pin START_WRAPPER "$installer")" = "$(sha "$start_wrapper")" ] || bad "START_WRAPPER is not install/dev-unit/wrapper-203c6fa5/usb16x16-dante-start-transport"

mkdir -p "$tmp/repo/install" "$tmp/repo/dante" "$tmp/repo/dsp-compiler/fixtures"
cp -R "$repo/install/dev-unit" "$tmp/repo/install/"
cp -R "$repo/dante/owner" "$tmp/repo/dante/"
cp -R "$repo/dsp-core" "$tmp/repo/"
cp "$repo/dsp-compiler/fixtures/pinned-strips-vector.dsp" "$tmp/repo/dsp-compiler/fixtures/"
bash "$tmp/repo/install/dev-unit/stage-owner-strips.sh" "$tmp/copy-bundle" >/dev/null 2>&1 || bad "the copy of the repository does not stage as is"
echo "// changed" >> "$tmp/repo/install/dev-unit/owner-strips-src/dsp-core/src/input_strip.cpp"
bash "$tmp/repo/install/dev-unit/stage-owner-strips.sh" "$tmp/copy-bundle" > "$tmp/changed.out" 2>&1 && bad "a changed input_strip.cpp staged"
grep -q 'input_strip.cpp' "$tmp/changed.out" || bad "the refusal does not name input_strip.cpp"
[ $fail = $before ] && ok "the bundle stages ($listed files, list $(sha "$tmp/bundle/owner-strips.sha256" | cut -c1-8)), is the pinned one, and a changed source fails staging"

# --- stand-in unit
cat > "$tmp/systemctl" <<'STUB'
#!/bin/bash
echo "$*" >> "$SYSTEMCTL_LOG"
if [ "$1" = is-active ]; then
  case " ${SYSTEMCTL_ACTIVE-usb16x16-dante.service} " in *" $2 "*) echo active ;; *) echo inactive ;; esac
fi
exit 0
STUB
cat > "$tmp/journalctl" <<'STUB'
#!/bin/bash
echo "$*" >> "$SYSTEMCTL_LOG"
echo "OWNER start"
echo "MONITOR following state=/run/usb-aoip-monitor/state saved=/var/lib/usb-aoip-monitor/state limits=/var/lib/usb16x16-apply/monitor-limits status=/run/usb16x16-dante/monitor.status sets=0"
echo "MONITOR first state=idle"
STUB
chmod 755 "$tmp/systemctl" "$tmp/journalctl"
printf 'old owner stand-in\n' > "$tmp/old-owner"; printf 'old runner stand-in\n' > "$tmp/old-runner"
mkdir -p "$tmp/bundle/out"
printf 'new owner stand-in\n' > "$tmp/bundle/out/usb16x16-dante-owner"; printf 'new runner stand-in\n' > "$tmp/bundle/out/usb16x16-dsp-offline"
OWNER_OLD=$(sha "$tmp/old-owner") RUNNER_OLD=$(sha "$tmp/old-runner")
OWNER_NEW=$(sha "$tmp/bundle/out/usb16x16-dante-owner") RUNNER_NEW=$(sha "$tmp/bundle/out/usb16x16-dsp-offline")
fresh_root() {
  root=$tmp/root.$1; rm -rf "$root"
  mkdir -p "$root/usr/local/libexec/usb16x16-dante" "$root/etc/usb16x16/dante" "$root/etc/usb16x16/dsp"
  cp "$tmp/old-owner" "$root/usr/local/libexec/usb16x16-dante/usb16x16-dante-owner"
  cp "$tmp/old-runner" "$root/usr/local/libexec/usb16x16-dsp-offline"
  cp "$start_wrapper" "$root/usr/local/libexec/usb16x16-dante/usb16x16-dante-start"
  printf 'METERS=1\n' > "$root/etc/usb16x16/dante/owner.conf"
  ( cd "$root" && find . -type f | LC_ALL=C sort | while read -r f; do printf '%s  %s\n' "$(sha "$f")" "$f"; done ) > "$tmp/before.$1"
  : > "$tmp/systemctl.log"
}
snapshot() { ( cd "$root" && find . -type f | LC_ALL=C sort | while read -r f; do printf '%s  %s\n' "$(sha "$f")" "$f"; done ); }
env_test() { env USB_AOIP_TEST_ROOT="$root" USB_AOIP_TEST_SYSTEMCTL="$tmp/systemctl" USB_AOIP_TEST_JOURNALCTL="$tmp/journalctl" \
  USB_AOIP_TEST_SETTLE=0 SYSTEMCTL_LOG="$tmp/systemctl.log" "$@"; }
run_nopins() { env_test USB_AOIP_TEST_OWNER_OLD="$OWNER_OLD" USB_AOIP_TEST_RUNNER_OLD="$RUNNER_OLD" \
  USB_AOIP_TEST_OWNER_NEW=EMPTY USB_AOIP_TEST_RUNNER_NEW=EMPTY "${bundle:-$tmp/bundle}/install-owner-strips.sh" "$@"; }
run() { env_test USB_AOIP_TEST_OWNER_OLD="$OWNER_OLD" USB_AOIP_TEST_RUNNER_OLD="$RUNNER_OLD" \
  USB_AOIP_TEST_OWNER_NEW="$OWNER_NEW" USB_AOIP_TEST_RUNNER_NEW="$RUNNER_NEW" "${bundle:-$tmp/bundle}/install-owner-strips.sh" "$@"; }
owner=/usr/local/libexec/usb16x16-dante/usb16x16-dante-owner runner=/usr/local/libexec/usb16x16-dsp-offline

# --- empty pins & override guard
before=$fail
fresh_root p
run_nopins install > "$tmp/nopins.out" 2>&1 && bad "installed with OWNER_NEW / RUNNER_NEW empty"
grep -q 'build-owner-strips.sh' "$tmp/nopins.out" || bad "empty-pins refusal does not mention build-owner-strips.sh"
USB_AOIP_TEST_OWNER_NEW=$OWNER_NEW "$tmp/bundle/install-owner-strips.sh" install >/dev/null 2>&1 && bad "test override accepted without USB_AOIP_TEST_ROOT"
[ $fail = $before ] && ok "empty pins refused and test override guard works"

# --- install
before=$fail
fresh_root a
run install > "$tmp/install.out" 2>&1 || bad "install failed: $(tail -3 "$tmp/install.out")"
[ "$(sha "$root$owner")" = "$OWNER_NEW" ] || bad "owner not replaced"
[ "$(sha "$root$runner")" = "$RUNNER_NEW" ] || bad "runner not replaced"
[ "$(sha "$root$owner.pre-strips")" = "$OWNER_OLD" ] || bad "old owner not kept as .pre-strips"
[ "$(sha "$root$runner.pre-strips")" = "$RUNNER_OLD" ] || bad "old runner not kept as .pre-strips"
run install > "$tmp/again.out" 2>&1; grep -q 'already installed' "$tmp/again.out" || bad "second install did not say already installed"
[ $fail = $before ] && ok "install replaces both, keeps *.pre-strips, and is idempotent"

# --- rollback refused on strips 1, allowed on monitor 2
before=$fail
root=$tmp/root.a
conf_before=$(cat "$root/etc/usb16x16/dante/owner.conf")
cp "$repo/dsp-compiler/fixtures/pinned-strips-vector.dsp" "$root/etc/usb16x16/dsp/dante-room.dsp"
printf 'METERS=1\nDSP_PRESET=/etc/usb16x16/dsp/dante-room.dsp\nDSP_SHA256=%s\nDSP_LIVE=1\n' "$(sha "$root/etc/usb16x16/dsp/dante-room.dsp")" > "$root/etc/usb16x16/dante/owner.conf"
run rollback > "$tmp/rb-strips.out" 2>&1 && bad "rolled back with a strips 1 preset running"
grep -q 'strips 1 section' "$tmp/rb-strips.out" || bad "refusal did not mention strips 1 section"
# monitor 2 without strips: rollback succeeds because 5f85ffc1 supports monitor 2
cp "$repo/dsp-compiler/fixtures/pinned-sources-vector.dsp" "$root/etc/usb16x16/dsp/dante-room.dsp"
run rollback > "$tmp/rb-ok.out" 2>&1 || bad "rollback with monitor 2 (no strips) failed: $(tail -3 "$tmp/rb-ok.out")"
rm -f "$root"/etc/usb16x16/dsp/*; printf '%s\n' "$conf_before" > "$root/etc/usb16x16/dante/owner.conf"
snapshot | diff "$tmp/before.a" - >/dev/null || bad "rollback did not restore every byte"
run rollback >/dev/null 2>&1 && bad "second rollback succeeded"
run install >/dev/null 2>&1 || bad "install after rollback failed"
[ $fail = $before ] && ok "rollback refused on strips 1, succeeds on monitor 2, restores every byte"

# --- refusals
before=$fail
fresh_root w; printf 'other\n' > "$root$owner"
run install >/dev/null 2>&1 && bad "installed over wrong owner"
fresh_root c
SYSTEMCTL_ACTIVE="usb16x16-dante.service usb16x16-dante-candidate.service" run install >/dev/null 2>&1 && bad "installed while candidate running"
fresh_root b
cp -R "$tmp/bundle" "$tmp/tampered"; echo "// x" >> "$tmp/tampered/src/dsp-core/src/input_strip.cpp"
bundle=$tmp/tampered run install >/dev/null 2>&1 && bad "tampered bundle installed"
[ $fail = $before ] && ok "refusals (wrong owner, active candidate, tampered bundle) hold"

[ $fail = 0 ] && echo "test-owner-strips: all passed" || echo "test-owner-strips: FAILED"
exit $fail
