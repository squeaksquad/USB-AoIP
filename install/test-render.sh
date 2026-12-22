#!/bin/bash
# What can be checked of the installer without a Pi and without root:
#   1. the pins hold: every patch and source file is the pinned one, and the
#      upstream revisions are the ones dante/SOURCES.lock records;
#   2. with the development unit's values, every rendered file is byte for
#      byte the repository file that unit runs, so the installer installs the
#      point of record and not something like it;
#   3. with another unit's values, nothing rendered carries the development
#      unit's names, addresses or identities, and its own values are there;
#   4. bad config values are refused;
#   5. at USB_CHANNELS=32, the development unit renders to the repository's 32 x 32
#      files (gadget script, its drop-in, transport.conf) and another unit carries
#      nothing of it; the kernel part's pins are the development unit's.
# Run: bash install/test-render.sh
set -uo pipefail
repo=$(cd "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/usb-aoip-render.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
fail=0
ok()  { echo "ok   $*"; }
bad() { echo "FAIL $*"; fail=1; }
sha() { if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -c1-64; else shasum -a 256 "$1" | cut -c1-64; fi; }

# --- 1. pins
while read -r want path; do
  [ -n "$want" ] || continue
  [ "$(sha "$repo/$path")" = "$want" ] || bad "pin: $path is not ${want:0:8}"
done < "$repo/install/pins.sha256"
# The patched header is the one of 6408ceda (2026-12-19), tested there and built into the
# installed owner 3fc13d28; dante/owner/monitor_ctl.hpp is the development line and moves on.
cp "$repo/dante/owner/point-of-record/monitor_ctl.hpp" "$tmp/monitor_ctl.hpp"
patch -s -p1 -F 0 -d "$tmp" < "$repo/dante/owner/monitor-level96.patch" &&
  [ "$(sha "$tmp/monitor_ctl.hpp")" = 7aa61f90d5a0644495bd88b3aa3235cab545c839bfe921eef6be97b70fdf1227 ] || bad "monitor floor patch does not give the header the development unit's owner was built from"
while read -r name value; do
  case "$name" in ''|'#'*|*_url|rust_toolchain|kernel_*) continue ;; esac
  grep -q "$value" "$repo/dante/SOURCES.lock" || bad "sources.pins: $name $value is not in dante/SOURCES.lock"
done < "$repo/install/sources.pins"
grep -q "rustc *$(sed -n 's/^rust_toolchain *//p' "$repo/install/sources.pins") " "$repo/dante/SOURCES.lock" || bad "sources.pins: the Rust toolchain is not SOURCES.lock's"
# The development unit's base gadget unit, as read off it: the hash the handoff records.
[ "$(sha "$repo/history/installers/gadget/usb-16x16.service" | cut -c1-8)" = 99c87e86 ] || bad "pin: history/installers/gadget/usb-16x16.service is not 99c87e86"
# The fresh-install unit is that unit with the script named directly: same ordering, type and target.
diff <(grep -vE '^#|^Description=|^Exec' "$repo/gadget/usb-16x16.service") <(grep -vE '^#|^Description=|^Exec' "$repo/history/installers/gadget/usb-16x16.service") >/dev/null ||
  bad "gadget/usb-16x16.service differs from the development unit's in more than its description and script"
# The kernel part (USB_CHANNELS=32): the release is the one the test units pin, the patch is the
# experiment's file, and the image is the one install/dev-unit/install-dwc2wrap-kernel.sh installed.
kpin() { sed -n "s/^$1[[:space:]]\{1,\}//p" "$repo/install/sources.pins" | head -1; }
for c in development-unit fresh-unit development-unit-32; do
  grep -qx "KERNEL_PIN=$(kpin kernel_release)" "$repo/install/test/$c.conf" || bad "sources.pins: kernel_release is not $c.conf's KERNEL_PIN"
done
cmp -s "$repo/kernel/dwc2-isoc-frame-wrap-6.18.34.patch" "$repo/history/experiments/usb32/dwc2-isoc-frame-wrap-6.18.34.patch" ||
  bad "kernel/dwc2-isoc-frame-wrap-6.18.34.patch is not the experiment's patch"
grep -qx "SHA=$(kpin kernel_image_sha256)" "$repo/install/dev-unit/install-dwc2wrap-kernel.sh" || bad "sources.pins: kernel_image_sha256 is not the development unit's image"
for p in uac2-channels32 uac2-high-bandwidth-624 uac2-in-close20; do
  grep -q "^$(sha "$repo/kernel/$p-6.18.34.patch")  $p-6.18.34.patch\"\\{0,1\\}\$" "$repo/kernel/build-usb32.sh" || bad "kernel/$p-6.18.34.patch is not the one kernel/build-usb32.sh pins"
done
[ $fail = 0 ] && ok "pins: patches, sources and upstream revisions"

# --- 2. the development unit renders to the repository's own files
dev=$tmp/dev
"$repo/install/install.sh" render --root "$dev" --config "$repo/install/test/development-unit.conf" >/dev/null || bad "render (development unit) failed"
u=/etc/systemd/system; w=/home/bdimaio/usb-16x16-work
same() {   # same RENDERED-PATH REPO-FILE
  if [ ! -f "$dev$1" ]; then bad "development unit: $1 was not rendered"
  elif ! cmp -s "$dev$1" "$repo/$2"; then bad "development unit: $1 differs from $2"; fi
}
before=$fail; [ -f "$dev/manifest.rendered" ] || touch "$dev/manifest.rendered" 2>/dev/null
same $u/usb16x16-statime.service                        dante/service/usb16x16-statime.service
same $u/usb16x16-dante.service                          dante/service/usb16x16-dante-dsp-linkwait.service
same $u/usb16x16-dante-startcheck.service               dante/service/usb16x16-dante-startcheck.service
same $u/usb16x16-dante-rate.path                        dante/service/usb16x16-dante-rate.path
same $u/usb16x16-dante-rate.service                     dante/service/usb16x16-dante-rate.service
for f in dante statime dante-startcheck dante-rate; do
  same $u/usb16x16-$f.service.d/10-usb-aoip.conf        dante/service/10-usb-aoip-$f.conf
done
same /usr/local/libexec/usb16x16-dante/usb16x16-dante-start      dante/service/usb16x16-dante-start-transport
same /usr/local/libexec/usb16x16-dante/usb16x16-dante-startcheck dante/service/usb16x16-dante-startcheck
same /etc/usb16x16/dante/transport.conf                 dante/service/transport-idlephase.conf
same /etc/usb16x16/dante/startcheck.conf                dante/service/startcheck.conf
same /etc/usb16x16/dante/owner.conf                     dante/service/owner.conf.default
same /etc/usb16x16/dante/asound-inferno-owner.conf      dante/config/asound-inferno-owner-usb-aoip-rate882.conf
same /etc/usb16x16/dante/statime.toml                   dante/config/statime-first-run.toml
same /etc/NetworkManager/conf.d/90-usb16x16-eth0-carrier.conf dante/service/90-usb16x16-eth0-carrier.conf
same /etc/sysctl.d/90-usb16x16-compaction.conf          dante/service/90-usb16x16-compaction.conf
same /usr/local/sbin/setup-usb-aoip                     gadget/setup-usb-aoip
same /usr/local/sbin/usb16x16-stall-tuning              gadget/stall-tuning.sh
same $u/usb16x16-governor.service                       gadget/usb16x16-governor.service
same $u/usb16x16-wlan-keepalive.service                 gadget/usb16x16-wlan-keepalive.service
same /usr/local/bin/dante/discovery/discover.py dante/discovery/discover.py
same /usr/local/bin/dante/discovery/rate_control.py dante/discovery/rate_control.py
same /usr/local/bin/dante/discovery/decoder.py dante/discovery/decoder.py
same /usr/local/bin/grid_monitor.py                      web-control/grid_monitor.py
same /usr/local/bin/usb_volume.py                      web-control/usb_volume.py
same /usr/local/bin/usb16x16-web                        web-control/usb16x16-web
same /usr/local/bin/usb16x16-apply                      web-control/usb16x16-apply
same $u/usb16x16-web.service                            web-control/usb16x16-web.service
same $u/usb16x16-apply.path                             web-control/usb16x16-apply.path
same $u/usb16x16-apply.service                          web-control/usb16x16-apply.service
same $w/web-ui/app.mjs                                  web-ui/app.mjs
same $w/web-ui/compiler/compile.mjs                     dsp-compiler/compile.mjs
# The sudoers rule is the one the old chain's installer wrote.
sed -n "/^cat > \"\$sudoers_temporary\" <<'EOF'/,/^EOF/p" "$repo/history/installers/dante/service/install-dante-service.sh" | sed '1d;$d' > "$tmp/sudoers.chain"
cmp -s "$dev/etc/sudoers.d/usb16x16-dante" "$tmp/sudoers.chain" || bad "development unit: the sudoers rule differs from the chain's"
# The pinned hashes of the audio-path files, as the handoff records them.
pinned() { [ "$(sha "$dev$1" | cut -c1-8)" = "$2" ] || bad "development unit: $1 is $(sha "$dev$1" | cut -c1-8), the point of record has $2"; }
# The wrapper with the IDLE_PHASE key and the transport that sets it (2026-11-20), installed by
# install-owner-idlephase.sh and ACCEPTED 2026-11-24 with the owner bb3cd6ca, was 203c6fa5
# (kept as install/dev-unit/wrapper-203c6fa5/). Milestone D2 (2026-12-10) adds the Inferno
# widths, read from the Inferno config; at RX_CHANNELS/TX_CHANNELS 16 its command line is
# 203c6fa5's, argument for argument (dante/service/test-dante-start.sh transport); that
# wrapper, dc0db95a, is what the development unit runs (kept as
# install/dev-unit/wrapper-dc0db95a/). 2026-12-11 adds USB_CHANNELS (--usb-channels 32 for
# a 32 x 32 gadget); without the key the command line is dc0db95a's. 2026-12-14 adds
# PRIME_ANCHOR, TIE_PITCH and STARVE_FLOOR (install/dev-unit/install-owner-usb32.sh); without
# them the command line is still dc0db95a's.
pinned /usr/local/libexec/usb16x16-dante/usb16x16-dante-start 3b4f64f3
pinned /etc/usb16x16/dante/transport.conf                     6818176f
pinned /etc/usb16x16/dante/asound-inferno-owner.conf          85a5256f
pinned /etc/usb16x16/dante/statime.toml                       11b055df
pinned $u/usb16x16-dante.service                              27b68877
pinned /usr/local/sbin/setup-usb-aoip                         65d26567
# (The page's service and the applier changed with the access work of
# 2026-11-10 and are no longer the development unit's 6b98e7cf / 347a7062.)
[ $fail = $before ] && ok "development unit: $(wc -l < "$dev/manifest.rendered" | tr -d ' ') files rendered, each identical to the repository's; audio-path hashes are the point of record's"

# --- 3. another unit carries its own values and nothing of the development unit
new=$tmp/new
before=$fail
"$repo/install/install.sh" render --root "$new" --config "$repo/install/test/fresh-unit.conf" --with-dev-tools >/dev/null || bad "render (fresh unit) failed"
leak=$(grep -rIlE 'bdimaio|Bryan|DiMaio|192\.168\.|169\.254\.[1-9]|AUDDEV001|88a29e8b|audio-dev|/home/' "$new" 2>/dev/null | grep -v manifest.rendered)
[ -z "$leak" ] || bad "fresh unit: development-unit identifiers in: $(echo $leak | sed "s|$new||g")"
has() { grep -qF -- "$2" "$new$1" 2>/dev/null || bad "fresh unit: $1 lacks '$2'"; }
has /etc/usb16x16/dante/asound-inferno-owner.conf 'NAME "Studio-B"'
has /etc/usb16x16/dante/asound-inferno-owner.conf 'DEVICE_ID "2ccf67aabbcc0000"'
has /etc/usb16x16/dante/asound-inferno-owner.conf 'BIND_IP "end0"'
has /etc/usb16x16/dante/statime.toml              'interface = "end0"'
has $u/usb16x16-dante.service                     '/sys/class/net/end0/carrier'
has /etc/NetworkManager/conf.d/90-usb16x16-eth0-carrier.conf 'match-device=interface-name:end0'
has /usr/local/libexec/usb16x16-dante/usb16x16-dante-startcheck 'USB16X16_STARTCHECK_IFACE:-end0'
has /usr/local/sbin/setup-usb-aoip                "UA1A2B3C4D > "
has /usr/local/sbin/setup-usb-aoip                "'USB-AoIP project' > "
has /usr/local/sbin/setup-usb-aoip                "'Studio-B' > \"\$G/strings/0x409/product\""
has $u/usb16x16-web.service                       'User=usb-aoip-web'
has $u/usb16x16-web.service                       '--static /var/lib/usb-aoip/web-ui'
has $u/usb16x16-web.service                       '--management-interface wlan1'
has $u/usb16x16-web.service                       '--port 9090'
has $u/usb16x16-apply.path                        'PathExistsGlob=/var/spool/usb-aoip/inbox/*.request'
grep -q '^PathChanged=' "$new$u/usb16x16-apply.path" && bad "fresh unit: the path unit still has PathChanged"
has $u/usb16x16-apply.service                     'AllowedCPUs=0'
has $u/usb16x16-web.service                       'AllowedCPUs=0'
has $u/usb16x16-web.service                       'LogRateLimitBurst=100'
has $u/usb16x16-governor.service                  'Before=usb16x16-dante.service usb16x16-statime.service usb16x16-aes67.service'
has $u/usb16x16-web.service                       '--auth-file /etc/usb-aoip/web-auth'
has $u/usb16x16-web.service                       'ReadWritePaths=/var/lib/usb-aoip/web-presets /var/spool/usb-aoip/inbox'
has $u/usb16x16-web.service                       'RuntimeDirectory=usb-aoip-monitor'
has $u/usb16x16-web.service                       'StateDirectory=usb-aoip-monitor'
has /etc/sudoers.d/usb16x16-dante                 'pi ALL=(root) NOPASSWD:'
[ ! -e "$new$u/usb16x16-wlan-keepalive.service" ] || bad "fresh unit: a keepalive unit was rendered with no targets"
# The audio path is the same on every unit: only names and addresses differ.
for f in /usr/local/libexec/usb16x16-dante/usb16x16-dante-start /etc/usb16x16/dante/transport.conf /etc/usb16x16/dante/startcheck.conf /etc/sysctl.d/90-usb16x16-compaction.conf; do
  cmp -s "$new$f" "$dev$f" || bad "fresh unit: $f differs from the development unit's"
done
diff <(grep -vE '^[[:space:]]*(NAME|DEVICE_ID|BIND_IP) |eth0|end0' "$dev/etc/usb16x16/dante/asound-inferno-owner.conf") \
     <(grep -vE '^[[:space:]]*(NAME|DEVICE_ID|BIND_IP) |eth0|end0' "$new/etc/usb16x16/dante/asound-inferno-owner.conf") >/dev/null ||
  bad "fresh unit: the Inferno config differs in more than its name, device ID and interface"
diff <(grep -vE 'serialnumber|manufacturer|Studio-B|USB-AoIP' "$dev/usr/local/sbin/setup-usb-aoip") \
     <(grep -vE 'serialnumber|manufacturer|Studio-B|USB-AoIP' "$new/usr/local/sbin/setup-usb-aoip") >/dev/null ||
  bad "fresh unit: the gadget script differs in more than its identity strings"
[ $fail = $before ] && ok "fresh unit: its own values throughout, no development-unit identifiers, the audio-path files unchanged"

# --- 3b. the clock sandbox is opt-in and changes only what it says
before=$fail
{ grep -v '^PTP_SANDBOX=' "$repo/install/test/fresh-unit.conf"; echo PTP_SANDBOX=1; } > "$tmp/ptp.conf"
ptp=$tmp/ptp
"$repo/install/install.sh" render --root "$ptp" --config "$tmp/ptp.conf" --with-dev-tools >/dev/null || bad "render (clock sandbox) failed"
sock=/run/usb16x16-statime/ptp-usrvclock
for f in $u/usb16x16-statime.service $u/usb16x16-dante.service /etc/usb16x16/dante/statime.toml /etc/usb16x16/dante/asound-inferno-owner.conf; do
  grep -q "$sock" "$ptp$f" || bad "clock sandbox: $f does not name $sock"
  grep -q '/tmp/ptp-usrvclock' "$ptp$f" && bad "clock sandbox: $f still names the /tmp socket"
  grep -q "$sock" "$new$f" && bad "clock sandbox off: $f names $sock"
done
grep -q '^User=usb16x16-dante$' "$ptp$u/usb16x16-statime.service" || bad "clock sandbox: Statime has no User="
grep -q '^AmbientCapabilities=CAP_NET_BIND_SERVICE CAP_NET_RAW$' "$ptp$u/usb16x16-statime.service" || bad "clock sandbox: capabilities missing"
grep -q '^User=' "$new$u/usb16x16-statime.service" && bad "clock sandbox off: Statime has a User="
# Everything else is the same file by file.
( cd "$new" && find . -type f ! -name manifest.rendered | sort ) | while read -r f; do
  case "$f" in ./etc/systemd/system/usb16x16-statime.service|./etc/systemd/system/usb16x16-dante.service|./etc/usb16x16/dante/statime.toml|./etc/usb16x16/dante/asound-inferno-owner.conf|./usr/local/sbin/usb16x16-dante-candidate) continue ;; esac
  cmp -s "$new/$f" "$ptp/$f" || echo "$f"
done > "$tmp/ptp.diff"
[ -s "$tmp/ptp.diff" ] && bad "clock sandbox: other files changed: $(tr '\n' ' ' < "$tmp/ptp.diff")"
[ "$(diff "$new/etc/usb16x16/dante/asound-inferno-owner.conf" "$ptp/etc/usb16x16/dante/asound-inferno-owner.conf" | grep -c '^[<>]')" = 1 ] || bad "clock sandbox: the Inferno config differs by more than the one CLOCK_PATH line"
[ $fail = $before ] && ok "clock sandbox: off renders the accepted files; on changes four files (and the candidate launcher) and only by the socket path, the user and the sandbox lines"

# --- 3c. the clock's port state is opt-in and touches only the Statime unit
before=$fail
{ grep -v '^PTP_STATE=' "$repo/install/test/fresh-unit.conf"; echo PTP_STATE=1; } > "$tmp/state.conf"
st=$tmp/state
"$repo/install/install.sh" render --root "$st" --config "$tmp/state.conf" --with-dev-tools >/dev/null || bad "render (port state) failed"
grep -q '^Environment=STATIME_PORT_STATE_FILE=/run/usb16x16-clock/port-state$' "$st$u/usb16x16-statime.service" || bad "port state: the Statime unit does not set the file"
grep -q '^d /run/usb16x16-clock 0755 root root -$' "$st/etc/tmpfiles.d/usb-aoip-clock.conf" || bad "port state: no tmpfiles entry for the directory"
grep -q 'STATIME_PORT_STATE_FILE' "$new$u/usb16x16-statime.service" && bad "port state off: the Statime unit sets the file"
[ ! -e "$new/etc/tmpfiles.d/usb-aoip-clock.conf" ] || bad "port state off: a tmpfiles entry was rendered"
( cd "$st" && find . -type f ! -name manifest.rendered | sort ) | while read -r f; do
  case "$f" in ./etc/systemd/system/usb16x16-statime.service|./etc/tmpfiles.d/usb-aoip-clock.conf) continue ;; esac
  cmp -s "$new/$f" "$st/$f" || echo "$f"
done > "$tmp/state.diff"
[ -s "$tmp/state.diff" ] && bad "port state: other files changed: $(tr '\n' ' ' < "$tmp/state.diff")"
[ "$(diff "$new$u/usb16x16-statime.service" "$st$u/usb16x16-statime.service" | grep -c '^>')" = 3 ] || bad "port state: the Statime unit differs by more than its three added lines"
[ $fail = $before ] && ok "clock port state: off renders the accepted Statime unit; on adds three lines to it and one tmpfiles entry, nothing else"

# --- 3d. PTP timestamp modes (software, auto, hardware, and combined with sandbox)
before=$fail
grep -q '^hardware-clock = "none"$' "$new/etc/usb16x16/dante/statime.toml" || bad "timestamps software: statime.toml is not hardware-clock = \"none\""
[ ! -e "$new/etc/udev/rules.d/90-usb-aoip-ptp.rules" ] || bad "timestamps software: udev rule was rendered"
for pair in "auto:auto" "hardware:required"; do
  mode=${pair%%:*}; want=${pair#*:}
  { grep -v '^PTP_TIMESTAMPS=' "$repo/install/test/fresh-unit.conf"; echo "PTP_TIMESTAMPS=$mode"; } > "$tmp/ts-$mode.conf"
  ts=$tmp/ts-$mode
  "$repo/install/install.sh" render --root "$ts" --config "$tmp/ts-$mode.conf" --with-dev-tools >/dev/null || bad "render (timestamps=$mode) failed"
  grep -q "^hardware-clock = \"$want\"\$" "$ts/etc/usb16x16/dante/statime.toml" || bad "timestamps $mode: statime.toml lacks hardware-clock = \"$want\""
  [ ! -e "$ts/etc/udev/rules.d/90-usb-aoip-ptp.rules" ] || bad "timestamps $mode (no sandbox): udev rule was rendered"
  ( cd "$ts" && find . -type f ! -name manifest.rendered | sort ) | while read -r f; do
    case "$f" in ./etc/usb16x16/dante/statime.toml) continue ;; esac
    cmp -s "$new/$f" "$ts/$f" || echo "$f"
  done > "$tmp/ts-$mode.diff"
  [ -s "$tmp/ts-$mode.diff" ] && bad "timestamps $mode: other files changed: $(tr '\n' ' ' < "$tmp/ts-$mode.diff")"
  [ "$(diff "$new/etc/usb16x16/dante/statime.toml" "$ts/etc/usb16x16/dante/statime.toml" | grep -c '^[<>]')" = 2 ] || bad "timestamps $mode: statime.toml differs by more than hardware-clock"
done
# Combined with PTP_SANDBOX=1: gains CAP_NET_ADMIN CAP_SYS_TIME, DeviceAllow=char-ptp rw, and the udev rule.
{ grep -vE '^(PTP_TIMESTAMPS|PTP_SANDBOX)=' "$repo/install/test/fresh-unit.conf"; echo "PTP_TIMESTAMPS=hardware"; echo "PTP_SANDBOX=1"; } > "$tmp/ts-sb.conf"
tssb=$tmp/ts-sb
"$repo/install/install.sh" render --root "$tssb" --config "$tmp/ts-sb.conf" --with-dev-tools >/dev/null || bad "render (timestamps=hardware + sandbox) failed"
grep -q '^hardware-clock = "required"$' "$tssb/etc/usb16x16/dante/statime.toml" || bad "timestamps+sandbox: statime.toml lacks hardware-clock = \"required\""
grep -q '^AmbientCapabilities=CAP_NET_BIND_SERVICE CAP_NET_RAW CAP_NET_ADMIN CAP_SYS_TIME$' "$tssb$u/usb16x16-statime.service" || bad "timestamps+sandbox: capabilities missing"
grep -q '^DevicePolicy=closed$' "$tssb$u/usb16x16-statime.service" || bad "timestamps+sandbox: DevicePolicy=closed missing"
grep -q '^DeviceAllow=char-ptp rw$' "$tssb$u/usb16x16-statime.service" || bad "timestamps+sandbox: DeviceAllow=char-ptp rw missing"
grep -q '^PrivateDevices=yes$' "$tssb$u/usb16x16-statime.service" && bad "timestamps+sandbox: PrivateDevices=yes blocks /dev/ptp*"
grep -q '^SUBSYSTEM=="ptp", GROUP="usb16x16-dante", MODE="0660"$' "$tssb/etc/udev/rules.d/90-usb-aoip-ptp.rules" || bad "timestamps+sandbox: udev rule missing or wrong"
[ $fail = $before ] && ok "PTP timestamps: software renders the accepted config; auto/hardware change only statime.toml; with sandbox adds PHC capabilities, DeviceAllow and udev rule"

# --- 3e. a 32-wide Dante receive side changes the Inferno config's RX_CHANNELS and nothing else
before=$fail
{ grep -v '^DANTE_RX_CHANNELS=' "$repo/install/test/fresh-unit.conf"; echo DANTE_RX_CHANNELS=32; } > "$tmp/rx32.conf"
rx32=$tmp/rx32
"$repo/install/install.sh" render --root "$rx32" --config "$tmp/rx32.conf" --with-dev-tools >/dev/null || bad "render (DANTE_RX_CHANNELS=32) failed"
grep -q '^[[:space:]]*RX_CHANNELS "32"$' "$rx32/etc/usb16x16/dante/asound-inferno-owner.conf" || bad "rx32: the Inferno config lacks RX_CHANNELS \"32\""
grep -q '^[[:space:]]*TX_CHANNELS "16"$' "$rx32/etc/usb16x16/dante/asound-inferno-owner.conf" || bad "rx32: TX_CHANNELS is not 16"
grep -q '^[[:space:]]*RX_CHANNELS "16"$' "$new/etc/usb16x16/dante/asound-inferno-owner.conf" || bad "rx32 off: the Inferno config is not RX_CHANNELS \"16\""
[ "$(diff "$new/etc/usb16x16/dante/asound-inferno-owner.conf" "$rx32/etc/usb16x16/dante/asound-inferno-owner.conf" | grep -c '^[<>]')" = 2 ] || bad "rx32: the Inferno config differs by more than RX_CHANNELS"
( cd "$new" && find . -type f ! -name manifest.rendered | sort ) | while read -r f; do
  case "$f" in ./etc/usb16x16/dante/asound-inferno-owner.conf) continue ;; esac
  cmp -s "$new/$f" "$rx32/$f" || echo "$f"
done > "$tmp/rx32.diff"
[ -s "$tmp/rx32.diff" ] && bad "rx32: other files changed: $(tr '\n' ' ' < "$tmp/rx32.diff")"
# The rendered wrapper turns that config into --dante-rx-channels 32.
printf 'METERS=1\n' > "$tmp/rx32-owner.conf"
line=$(USB16X16_DANTE_CONF="$tmp/rx32-owner.conf" USB16X16_DANTE_TRANSPORT=/nonexistent USB16X16_DANTE_INFERNO_CONF="$rx32/etc/usb16x16/dante/asound-inferno-owner.conf" \
       bash "$rx32/usr/local/libexec/usb16x16-dante/usb16x16-dante-start" --print | tr '\n' ' ')
[[ $line == *"--dante-rx-channels 32 "* && $line != *dante-tx-channels* ]] || bad "rx32: the wrapper's command line lacks --dante-rx-channels 32: $line"
line=$(USB16X16_DANTE_CONF="$tmp/rx32-owner.conf" USB16X16_DANTE_TRANSPORT=/nonexistent USB16X16_DANTE_INFERNO_CONF="$new/etc/usb16x16/dante/asound-inferno-owner.conf" \
       bash "$new/usr/local/libexec/usb16x16-dante/usb16x16-dante-start" --print | tr '\n' ' ')
[[ $line != *dante-rx-channels* ]] || bad "rx32 off: the wrapper adds a width at 16: $line"
# 'install' refuses 32 while the point of record's owner has no USB return selector; 'render' does not.
# Since 2026-12-11 the point of record (owner 22f73f2f, then 201667ed) carries it, so 'install' takes 32; the guard stays.
grep -q 'por_has_usb_return' "$repo/install/install.sh" || bad "rx32: install.sh does not check the point of record for the selector"
grep -rqF 'usb16x16 usb-return v1' "$repo/dante/owner/point-of-record/" || bad "rx32: the point of record's owner (201667ed) lacks the USB return selector"
[ $fail = $before ] && ok "Dante receive width: 16 renders the accepted config; 32 changes only its RX_CHANNELS line, and the wrapper passes it on"

# --- 3f. a 32-wide Dante transmit side changes the Inferno config's TX_CHANNELS and nothing else
before=$fail
{ grep -v '^DANTE_TX_CHANNELS=' "$repo/install/test/fresh-unit.conf"; echo DANTE_TX_CHANNELS=32; } > "$tmp/tx32.conf"
tx32=$tmp/tx32
"$repo/install/install.sh" render --root "$tx32" --config "$tmp/tx32.conf" --with-dev-tools >/dev/null || bad "render (DANTE_TX_CHANNELS=32) failed"
grep -q '^[[:space:]]*TX_CHANNELS "32"$' "$tx32/etc/usb16x16/dante/asound-inferno-owner.conf" || bad "tx32: the Inferno config lacks TX_CHANNELS \"32\""
grep -q '^[[:space:]]*RX_CHANNELS "16"$' "$tx32/etc/usb16x16/dante/asound-inferno-owner.conf" || bad "tx32: RX_CHANNELS is not 16"
grep -q '^[[:space:]]*TX_CHANNELS "16"$' "$new/etc/usb16x16/dante/asound-inferno-owner.conf" || bad "tx32 off: the Inferno config is not TX_CHANNELS \"16\""
grep -q '^[[:space:]]*TX_CHANNELS "16"$' "$dev/etc/usb16x16/dante/asound-inferno-owner.conf" || bad "tx32 off: the development unit's Inferno config is not TX_CHANNELS \"16\""
[ "$(diff "$new/etc/usb16x16/dante/asound-inferno-owner.conf" "$tx32/etc/usb16x16/dante/asound-inferno-owner.conf" | grep -c '^[<>]')" = 2 ] || bad "tx32: the Inferno config differs by more than TX_CHANNELS"
( cd "$new" && find . -type f ! -name manifest.rendered | sort ) | while read -r f; do
  case "$f" in ./etc/usb16x16/dante/asound-inferno-owner.conf) continue ;; esac
  cmp -s "$new/$f" "$tx32/$f" || echo "$f"
done > "$tmp/tx32.diff"
[ -s "$tmp/tx32.diff" ] && bad "tx32: other files changed: $(tr '\n' ' ' < "$tmp/tx32.diff")"
# The rendered wrapper turns that config into --dante-tx-channels 32.
line=$(USB16X16_DANTE_CONF="$tmp/rx32-owner.conf" USB16X16_DANTE_TRANSPORT=/nonexistent USB16X16_DANTE_INFERNO_CONF="$tx32/etc/usb16x16/dante/asound-inferno-owner.conf" \
       bash "$tx32/usr/local/libexec/usb16x16-dante/usb16x16-dante-start" --print | tr '\n' ' ')
[[ $line == *"--dante-tx-channels 32 "* && $line != *dante-rx-channels* ]] || bad "tx32: the wrapper's command line lacks --dante-tx-channels 32: $line"
line=$(USB16X16_DANTE_CONF="$tmp/rx32-owner.conf" USB16X16_DANTE_TRANSPORT=/nonexistent USB16X16_DANTE_INFERNO_CONF="$new/etc/usb16x16/dante/asound-inferno-owner.conf" \
       bash "$new/usr/local/libexec/usb16x16-dante/usb16x16-dante-start" --print | tr '\n' ' ')
[[ $line != *dante-tx-channels* ]] || bad "tx32 off: the wrapper adds a width at 16: $line"
# Both 32: two lines change, and the wrapper passes both widths.
{ grep -v '^DANTE_[RT]X_CHANNELS=' "$repo/install/test/fresh-unit.conf"; echo DANTE_RX_CHANNELS=32; echo DANTE_TX_CHANNELS=32; } > "$tmp/both32.conf"
both32=$tmp/both32
"$repo/install/install.sh" render --root "$both32" --config "$tmp/both32.conf" --with-dev-tools >/dev/null || bad "render (both 32) failed"
[ "$(diff "$new/etc/usb16x16/dante/asound-inferno-owner.conf" "$both32/etc/usb16x16/dante/asound-inferno-owner.conf" | grep -c '^[<>]')" = 4 ] || bad "both32: the Inferno config differs by more than RX_CHANNELS and TX_CHANNELS"
line=$(USB16X16_DANTE_CONF="$tmp/rx32-owner.conf" USB16X16_DANTE_TRANSPORT=/nonexistent USB16X16_DANTE_INFERNO_CONF="$both32/etc/usb16x16/dante/asound-inferno-owner.conf" \
       bash "$both32/usr/local/libexec/usb16x16-dante/usb16x16-dante-start" --print | tr '\n' ' ')
[[ $line == *"--dante-rx-channels 32 "* && $line == *"--dante-tx-channels 32 "* ]] || bad "both32: the wrapper's command line lacks a width: $line"
# 'install' refuses 32 while the point of record's owner has no Dante TX matrix; 'render' does not.
# Since 2026-12-11 the point of record (owner 201667ed) carries it, so 'install' takes 32; the guard stays.
grep -q 'por_has_dante_tx' "$repo/install/install.sh" || bad "tx32: install.sh does not check the point of record for the TX matrix"
grep -q '"$DANTE_TX_CHANNELS" != 16 ] && ! por_has_dante_tx' "$repo/install/install.sh" || bad "tx32: cmd_install does not guard DANTE_TX_CHANNELS"
grep -rqF 'usb16x16 dante-tx v1' "$repo/dante/owner/point-of-record/" || bad "tx32: the point of record's owner (201667ed) lacks the Dante TX matrix"
# The guard itself: with a point of record lacking the mark, the function says no.
guard=$(sed -n '/^dante_tx_mark=/p;/^por_has_dante_tx()/p' "$repo/install/install.sh")
( eval "$guard"; por_has_dante_tx ) || bad "tx32: the guard refuses the point of record, which carries the mark"
( mkdir -p "$tmp/no-por/dante/owner/point-of-record"; echo 'int main(){}' > "$tmp/no-por/dante/owner/point-of-record/main.cpp"
  repo=$tmp/no-por; eval "$guard"; ! por_has_dante_tx ) || bad "tx32: the guard accepts a point of record without the mark"
[ $fail = $before ] && ok "Dante transmit width: 16 renders the accepted config; 32 changes only its TX_CHANNELS line, and the wrapper passes it on; install guards it on the point of record"

# --- 4. bad values are refused
before=$fail
refused() {   # refused KEY VALUE
  sed "s|^$1=.*|$1=$2|" "$repo/install/test/fresh-unit.conf" > "$tmp/bad.conf"
  if "$repo/install/install.sh" render --root "$tmp/bad" --config "$tmp/bad.conf" >/dev/null 2>&1; then bad "config: $1='$2' was accepted"; fi
}
refused AUDIO_IF 'eth0; reboot'
refused WORK_DIR '/var/lib/../etc'
refused WORK_DIR 'relative/path'
refused OPERATOR_USER 'root ALL=(ALL) NOPASSWD: ALL'
refused DEVICE_NAME 'a"b'
refused USB_MANUFACTURER "it's"
refused USB_SERIAL ''
refused DANTE_DEVICE_ID 'XYZ'
refused DANTE_RATES '48000'
refused WEB_PORT '80'
refused KERNEL_PIN '$(id)'
refused WEB_TLS 'yes'
refused WEB_BIND 'localhost; id'
refused PTP_TIMESTAMPS 'yes'
refused PTP_TIMESTAMPS 'required'
refused PTP_SANDBOX '2'
refused PTP_STATE 'yes'
refused MONITOR_OPEN 'yes'
{ cat "$repo/install/test/fresh-unit.conf"; echo "DANTE_RX_CHANNELS=24"; } > "$tmp/bad.conf"
"$repo/install/install.sh" render --root "$tmp/bad" --config "$tmp/bad.conf" >/dev/null 2>&1 && bad "config: DANTE_RX_CHANNELS=24 was accepted"
for v in 24 8 64 '32 ' 'x'; do
  { cat "$repo/install/test/fresh-unit.conf"; echo "DANTE_TX_CHANNELS=$v"; } > "$tmp/bad.conf"
  "$repo/install/install.sh" render --root "$tmp/bad" --config "$tmp/bad.conf" >/dev/null 2>&1 && bad "config: DANTE_TX_CHANNELS='$v' was accepted"
done
{ cat "$repo/install/test/fresh-unit.conf"; echo "NOT_A_KEY=1"; } > "$tmp/bad.conf"
"$repo/install/install.sh" render --root "$tmp/bad" --config "$tmp/bad.conf" >/dev/null 2>&1 && bad "config: an unknown key was accepted"
[ $fail = $before ] && ok "config: bad values and unknown keys are refused"

# --- 5. USB 32 x 32: the development unit renders to the repository's 32 x 32 files
before=$fail
d32=$tmp/dev32
"$repo/install/install.sh" render --root "$d32" --config "$repo/install/test/development-unit-32.conf" >/dev/null || bad "render (development unit at 32) failed"
same32() {   # same32 RENDERED-PATH REPO-FILE
  if [ ! -f "$d32$1" ]; then bad "development unit at 32: $1 was not rendered"
  elif ! cmp -s "$d32$1" "$repo/$2"; then bad "development unit at 32: $1 differs from $2"; fi
}
same32 /usr/local/sbin/setup-usb-aoip-32x32             gadget/setup-usb-aoip-32x32
same32 $u/usb-16x16.service.d/20-usb-aoip-32x32.conf     gadget/usb-16x16.service.d/20-usb-aoip-32x32.conf
same32 /etc/usb16x16/dante/transport.conf               dante/service/transport-usb32.conf
same32 /usr/local/sbin/setup-usb-aoip                   gadget/setup-usb-aoip
# The hashes ACCEPTED on audio-dev 2026-12-14 (install-usb32-gadget.sh, install-owner-usb32.sh).
pinned32() { [ "$(sha "$d32$1" | cut -c1-8)" = "$2" ] || bad "development unit at 32: $1 is $(sha "$d32$1" | cut -c1-8), the point of record has $2"; }
pinned32 /usr/local/sbin/setup-usb-aoip-32x32                   6dece0cd
pinned32 $u/usb-16x16.service.d/20-usb-aoip-32x32.conf           d9f3d4c9
pinned32 /etc/usb16x16/dante/transport.conf                     34356349
pinned32 /usr/local/libexec/usb16x16-dante/usb16x16-dante-start 3b4f64f3
pinned32 /usr/local/sbin/setup-usb-aoip                         65d26567
# Everything else is the 16 x 16 render, file for file.
( cd "$d32" && find . -type f ! -name manifest.rendered | sort ) > "$tmp/d32.list"
( cd "$dev" && find . -type f ! -name manifest.rendered | sort ) > "$tmp/d16.list"
[ "$(comm -13 "$tmp/d16.list" "$tmp/d32.list" | tr '\n' ' ')" = "./etc/systemd/system/usb-16x16.service.d/20-usb-aoip-32x32.conf ./usr/local/sbin/setup-usb-aoip-32x32 " ] ||
  bad "development unit at 32: other files added: $(comm -13 "$tmp/d16.list" "$tmp/d32.list" | tr '\n' ' ')"
[ -z "$(comm -23 "$tmp/d16.list" "$tmp/d32.list")" ] || bad "development unit at 32: files missing: $(comm -23 "$tmp/d16.list" "$tmp/d32.list" | tr '\n' ' ')"
while read -r f; do
  [ "$f" = ./etc/usb16x16/dante/transport.conf ] && continue
  [ -f "$d32/$f" ] || continue
  cmp -s "$dev/$f" "$d32/$f" || bad "development unit at 32: $f differs from the 16 render"
done < "$tmp/d16.list"
# The wrapper turns that transport.conf into the measured command line (build-owner-usb32.sh checks the same).
printf 'RATE=96000\nMETERS=1\n' > "$tmp/d32-owner.conf"
line=$(USB16X16_DANTE_CONF="$tmp/d32-owner.conf" USB16X16_DANTE_TRANSPORT="$d32/etc/usb16x16/dante/transport.conf" \
       USB16X16_DANTE_INFERNO_CONF="$d32/etc/usb16x16/dante/asound-inferno-owner.conf" \
       bash "$d32/usr/local/libexec/usb16x16-dante/usb16x16-dante-start" --print | tr '\n' ' ')
[[ $line == *"--usb-channels 32 --prime-anchor --tie-pitch --starve-floor 41 "* ]] || bad "development unit at 32: the wrapper's line lacks the 32 x 32 options: $line"
line=$(USB16X16_DANTE_CONF="$tmp/d32-owner.conf" USB16X16_DANTE_TRANSPORT="$dev/etc/usb16x16/dante/transport.conf" \
       USB16X16_DANTE_INFERNO_CONF="$dev/etc/usb16x16/dante/asound-inferno-owner.conf" \
       bash "$dev/usr/local/libexec/usb16x16-dante/usb16x16-dante-start" --print | tr '\n' ' ')
[[ $line != *usb-channels* && $line != *prime-anchor* ]] || bad "at 16 the wrapper adds a 32 x 32 option: $line"
# Another unit at 32: its own identity in the 32 x 32 script, nothing of the development unit.
{ grep -v '^USB_CHANNELS=' "$repo/install/test/fresh-unit.conf"; echo USB_CHANNELS=32; } > "$tmp/fresh32.conf"
n32=$tmp/new32
"$repo/install/install.sh" render --root "$n32" --config "$tmp/fresh32.conf" --with-dev-tools >/dev/null || bad "render (fresh unit at 32) failed"
leak=$(grep -rIlE 'bdimaio|Bryan|DiMaio|192\.168\.|169\.254\.[1-9]|AUDDEV001|88a29e8b|audio-dev|/home/' "$n32" 2>/dev/null | grep -v manifest.rendered)
[ -z "$leak" ] || bad "fresh unit at 32: development-unit identifiers in: $(echo $leak | sed "s|$n32||g")"
grep -qF "UA1A2B3C4D > " "$n32/usr/local/sbin/setup-usb-aoip-32x32" || bad "fresh unit at 32: the 32 x 32 script lacks its serial"
grep -qF "'Studio-B' > \"\$G/strings/0x409/product\"" "$n32/usr/local/sbin/setup-usb-aoip-32x32" || bad "fresh unit at 32: the 32 x 32 script lacks its name"
diff <(grep -vE 'chmask|hs_bint|^#' "$n32/usr/local/sbin/setup-usb-aoip") <(grep -vE 'chmask|hs_bint|^#' "$n32/usr/local/sbin/setup-usb-aoip-32x32") >/dev/null ||
  bad "fresh unit at 32: the 32 x 32 script differs from its 16 x 16 one in more than the masks and bInterval"
for f in /etc/usb16x16/dante/transport.conf $u/usb-16x16.service.d/20-usb-aoip-32x32.conf; do
  cmp -s "$n32$f" "$d32$f" || bad "fresh unit at 32: $f differs from the development unit's"
done
[ ! -e "$new/usr/local/sbin/setup-usb-aoip-32x32" ] && [ ! -e "$new$u/usb-16x16.service.d" ] || bad "fresh unit at 16: a 32 x 32 file was rendered"
# transport.conf follows the width: the other width's accepted file, untouched, is replaced; an edited one is refused.
cp -R "$dev" "$tmp/switch"
"$repo/install/install.sh" render --root "$tmp/switch" --config "$repo/install/test/development-unit-32.conf" >/dev/null 2>&1 || bad "16 -> 32: a render over the 16 files failed"
cmp -s "$tmp/switch/etc/usb16x16/dante/transport.conf" "$repo/dante/service/transport-usb32.conf" || bad "16 -> 32: the accepted 16 transport.conf was not replaced by the 32 one"
"$repo/install/install.sh" render --root "$tmp/switch" --config "$repo/install/test/development-unit.conf" >/dev/null 2>&1 || bad "32 -> 16: a render over the 32 files failed"
cmp -s "$tmp/switch/etc/usb16x16/dante/transport.conf" "$repo/dante/service/transport-idlephase.conf" || bad "32 -> 16: the accepted 32 transport.conf was not replaced by the 16 one"
echo "# edited" >> "$tmp/switch/etc/usb16x16/dante/transport.conf"
"$repo/install/install.sh" render --root "$tmp/switch" --config "$repo/install/test/development-unit.conf" >/dev/null 2>&1 || bad "16 kept: a render over an edited 16 transport.conf at 16 failed"
grep -q '^# edited$' "$tmp/switch/etc/usb16x16/dante/transport.conf" || bad "16 kept: the operator's transport.conf was not kept"
"$repo/install/install.sh" render --root "$tmp/switch" --config "$repo/install/test/development-unit-32.conf" > "$tmp/switch.out" 2>&1 && bad "16 -> 32: an edited 16 transport.conf was taken"
grep -q 'USB_CHANNELS=16 and install.conf USB_CHANNELS=32' "$tmp/switch.out" || bad "16 -> 32: the refusal does not say why: $(head -2 "$tmp/switch.out")"
grep -q '^# edited$' "$tmp/switch/etc/usb16x16/dante/transport.conf" || bad "16 -> 32: the edited transport.conf was changed by the refusal"
# install's guard: the point of record knows --usb-channels.
grep -q '"$USB_CHANNELS" = 32 ]; then' "$repo/install/install.sh" && grep -q 'por_has_usb_channels ||' "$repo/install/install.sh" || bad "install does not guard USB_CHANNELS=32 on the point of record"
grep -qF -- '--usb-channels' "$repo/dante/owner/point-of-record/main.cpp" || bad "the point of record's owner lacks --usb-channels"
for v in 24 8 64 '32 ' x; do
  { grep -v '^USB_CHANNELS=' "$repo/install/test/fresh-unit.conf"; echo "USB_CHANNELS=$v"; } > "$tmp/bad.conf"
  "$repo/install/install.sh" render --root "$tmp/bad" --config "$tmp/bad.conf" >/dev/null 2>&1 && bad "config: USB_CHANNELS='$v' was accepted"
done
# The default is 32: a config without the key renders the fresh unit's 32 x 32 files.
grep -v '^USB_CHANNELS=' "$repo/install/test/fresh-unit.conf" > "$tmp/nokey.conf"
"$repo/install/install.sh" render --root "$tmp/nokey" --config "$tmp/nokey.conf" --with-dev-tools >/dev/null || bad "render without USB_CHANNELS failed"
diff -r "$tmp/nokey" "$n32" >/dev/null || bad "without USB_CHANNELS the render is not the 32 x 32 one (the default is 32)"
[ $fail = $before ] && ok "USB 32 x 32: the development unit renders the 16 x 16 files plus setup-usb-aoip-32x32 6dece0cd and its drop-in d9f3d4c9, with transport.conf 34356349; another unit carries its own identity; transport.conf follows the width; bad widths refused; no key means 32"

[ $fail = 0 ] && echo "test-render: all passed" || echo "test-render: FAILED"
exit $fail
