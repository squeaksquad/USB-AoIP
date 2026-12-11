#!/bin/bash
# Off-Pi test of install-dante-rx32.sh against a stand-in root: the pins are the
# repository's files, install flips the one RX_CHANNELS line and the wrapper and
# keeps the saved subscriptions, rollback puts all three back, and every refusal
# changes nothing.
# Run: bash install/dev-unit/test-dante-rx32.sh
set -uo pipefail
repo=$(cd "$(dirname "$0")/../.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/usb-aoip-rx32.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
fail=0
ok()  { echo "ok   $*"; }
bad() { echo "FAIL $*"; fail=1; }
sha() { if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -c1-64; else shasum -a 256 "$1" | cut -c1-64; fi; }
pin() { sed -n "s/^$1=\([0-9a-f]*\)\$/\1/p" "$2"; }

installer=$repo/install/dev-unit/install-dante-rx32.sh
old_wrapper=$repo/install/dev-unit/wrapper-203c6fa5/usb16x16-dante-start-transport
config=$repo/dante/config/asound-inferno-owner-usb-aoip-rate882.conf

# --- pins
before=$fail
[ "$(pin WRAPPER_NEW "$installer")" = "$(sha "$repo/install/dev-unit/wrapper-dc0db95a/usb16x16-dante-start-transport")" ] || bad "WRAPPER_NEW is not install/dev-unit/wrapper-dc0db95a/usb16x16-dante-start-transport"
[ "$(pin WRAPPER_OLD "$installer")" = "$(sha "$old_wrapper")" ] || bad "WRAPPER_OLD is not wrapper-203c6fa5"
[ "$(pin WRAPPER_OLD "$installer")" = "$(pin WRAPPER_NEW "$repo/install/dev-unit/install-owner-idlephase.sh")" ] || bad "WRAPPER_OLD is not the wrapper install-owner-idlephase.sh installs"
grep -q 'usb16x16 usb-return v1' "$repo/dante/owner/usb_return.hpp" || bad "the owner's marker is not in usb_return.hpp"
grep -q "usb16x16 usb-return v1" "$installer" || bad "the installer does not look for the owner's marker"
[ $fail = $before ] && ok "pins: the new wrapper is the repository's, the old one idlephase's 203c6fa5"

# --- stand-in unit
cat > "$tmp/systemctl" <<'STUB'
#!/bin/bash
echo "$*" >> "$SYSTEMCTL_LOG"
if [ "$1" = is-active ]; then
  case " ${SYSTEMCTL_ACTIVE-usb16x16-dante.service} " in *" $2 "*) echo active ;; *) echo inactive ;; esac
fi
exit 0
STUB
chmod 755 "$tmp/systemctl"
export SYSTEMCTL_LOG=$tmp/systemctl.log USB_AOIP_TEST_SYSTEMCTL=$tmp/systemctl USB_AOIP_TEST_SETTLE=0
state=var/lib/usb16x16-dante/inferno_aoip/5553423136783136
fresh_root() {   # fresh_root NAME [owner-with-marker=1]
  root=$tmp/root.$1; rm -rf "$root"
  mkdir -p "$root/usr/local/libexec/usb16x16-dante" "$root/etc/usb16x16/dante" "$root/$state"
  if [ "${2:-1}" = 1 ]; then printf 'owner\0usb16x16 usb-return v1\0\n' > "$root/usr/local/libexec/usb16x16-dante/usb16x16-dante-owner"
  else printf 'old owner\n' > "$root/usr/local/libexec/usb16x16-dante/usb16x16-dante-owner"; fi
  cp "$old_wrapper" "$root/usr/local/libexec/usb16x16-dante/usb16x16-dante-start"
  cp "$config" "$root/etc/usb16x16/dante/asound-inferno-owner.conf"
  printf 'METERS=1\n' > "$root/etc/usb16x16/dante/owner.conf"
  printf 'rx 1-32 subscriptions\n' > "$root/$state/subscriptions.toml"
  : > "$SYSTEMCTL_LOG"
}
snapshot() { ( cd "$root" && find . -type f -o -type d | LC_ALL=C sort | while read -r f; do [ -f "$f" ] && printf '%s  %s\n' "$(sha "$f")" "$f" || printf 'dir  %s\n' "$f"; done ); }
run() { USB_AOIP_TEST_ROOT=$root bash "$installer" "$@" > "$tmp/out" 2>&1; }

# --- install
before=$fail
fresh_root a
snapshot > "$tmp/before"
run install || bad "install failed: $(cat "$tmp/out")"
inferno=$root/etc/usb16x16/dante/asound-inferno-owner.conf
grep -q '^[[:space:]]*RX_CHANNELS "32"$' "$inferno" || bad "install: RX_CHANNELS is not 32"
grep -q '^[[:space:]]*TX_CHANNELS "16"$' "$inferno" || bad "install: TX_CHANNELS changed"
[ "$(diff "$config" "$inferno" | grep -c '^[<>]')" = 2 ] || bad "install: the config changed by more than one line"
cmp -s "$root/usr/local/libexec/usb16x16-dante/usb16x16-dante-start" "$repo/install/dev-unit/wrapper-dc0db95a/usb16x16-dante-start-transport" || bad "install: the start wrapper is not the new one"
cmp -s "$inferno.pre-rx32" "$config" || bad "install: the old config was not kept"
cmp -s "$root/usr/local/libexec/usb16x16-dante/usb16x16-dante-start.pre-rx32" "$old_wrapper" || bad "install: the old wrapper was not kept"
cmp -s "$root/$state.pre-rx32/subscriptions.toml" "$root/$state/subscriptions.toml" || bad "install: the saved subscriptions were not kept"
grep -q '^stop usb16x16-dante.service' "$SYSTEMCTL_LOG" || bad "install: the unit was not stopped"
grep -q '^start usb16x16-dante.service' "$SYSTEMCTL_LOG" || bad "install: the unit was not started"
[ "$(grep -n '^stop ' "$SYSTEMCTL_LOG" | head -1 | cut -d: -f1)" -lt "$(grep -n '^start ' "$SYSTEMCTL_LOG" | head -1 | cut -d: -f1)" ] || bad "install: started before it stopped"
# The installed wrapper turns the installed config into --dante-rx-channels 32.
line=$(USB16X16_DANTE_CONF="$root/etc/usb16x16/dante/owner.conf" USB16X16_DANTE_TRANSPORT=/nonexistent USB16X16_DANTE_INFERNO_CONF="$inferno" \
       bash "$root/usr/local/libexec/usb16x16-dante/usb16x16-dante-start" --print | tr '\n' ' ')
[[ $line == *"--dante-rx-channels 32 "* ]] || bad "install: the wrapper does not pass the width: $line"
run install || bad "a second install failed"
grep -q 'already installed' "$tmp/out" || bad "a second install did not say it was already installed"
run status || bad "status failed"
grep -q 'knows the USB return selector' "$tmp/out" || bad "status does not report the owner's selector"
[ $fail = $before ] && ok "install: one config line and the wrapper, the old ones and the subscriptions kept, the unit stopped and started"

# --- rollback (Inferno, run 16 wide, would have dropped 17-32: the kept copy comes back)
before=$fail
printf 'rx 1-16 only\n' > "$root/$state/subscriptions.toml"
run rollback || bad "rollback failed: $(cat "$tmp/out")"
cmp -s "$inferno" "$config" || bad "rollback: the config is not the old one"
cmp -s "$root/usr/local/libexec/usb16x16-dante/usb16x16-dante-start" "$old_wrapper" || bad "rollback: the wrapper is not the old one"
grep -q '^rx 1-32 subscriptions$' "$root/$state/subscriptions.toml" || bad "rollback: the saved subscriptions were not put back"
[ ! -e "$inferno.pre-rx32" ] && [ ! -e "$root/$state.pre-rx32" ] || bad "rollback: kept copies left behind"
snapshot > "$tmp/after"
diff "$tmp/before" "$tmp/after" >/dev/null || bad "rollback: the unit is not as it was: $(diff "$tmp/before" "$tmp/after" | head -4 | tr '\n' ' ')"
run rollback && bad "a second rollback was accepted"
[ $fail = $before ] && ok "rollback: config, wrapper and saved subscriptions as before install, byte for byte"

# --- refusals change nothing
before=$fail
refused() {   # refused WHAT WANT-IN-MESSAGE
  snapshot > "$tmp/r.before"
  run install && bad "install accepted $1"
  grep -q "$2" "$tmp/out" || bad "the $1 refusal does not say why: $(cat "$tmp/out")"
  snapshot > "$tmp/r.after"
  diff "$tmp/r.before" "$tmp/r.after" >/dev/null || bad "the $1 refusal changed something"
}
fresh_root b 0;  refused "an owner without the selector" "no USB return selector"
fresh_root c; printf 'METERS=1\nRATE=96000\n' > "$root/etc/usb16x16/dante/owner.conf"; refused "a 96 kHz owner.conf" "not 48000"
fresh_root d; sed -i.x 's/SAMPLE_RATE "48000"/SAMPLE_RATE "96000"/' "$root/etc/usb16x16/dante/asound-inferno-owner.conf"; rm -f "$root/etc/usb16x16/dante/asound-inferno-owner.conf.x"; refused "a 96 kHz Inferno config" "not 48000"
fresh_root e; echo '# other' >> "$root/usr/local/libexec/usb16x16-dante/usb16x16-dante-start"; refused "another wrapper" "not the 203c6fa5"
fresh_root f; sed -i.x 's/RX_CHANNELS "16"/RX_CHANNELS "8"/' "$root/etc/usb16x16/dante/asound-inferno-owner.conf"; rm -f "$root/etc/usb16x16/dante/asound-inferno-owner.conf.x"; refused "another width" 'RX_CHANNELS "8"'
fresh_root g; SYSTEMCTL_ACTIVE="usb16x16-dante.service usb16x16-dante-candidate.service" refused "the candidate launcher" "candidate is running"
fresh_root h; SYSTEMCTL_ACTIVE="usb16x16-dante.service usb16x16-apply.service" refused "an apply" "running an operation"
fresh_root i; cp "$config" "$root/etc/usb16x16/dante/asound-inferno-owner.conf.pre-rx32"; refused "a half-made install" "exists already"
fresh_root j; run rollback && bad "a rollback with nothing installed was accepted"
[ $fail = $before ] && ok "refused, nothing changed: an owner without the selector, 96 kHz, another wrapper or width, the candidate, an apply, a half-made install, a rollback with nothing installed"

[ $fail = 0 ] && echo "test-dante-rx32: all passed" || echo "test-dante-rx32: FAILED"
exit $fail
