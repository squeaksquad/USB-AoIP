#!/bin/bash
# Test of usb16x16-dante-start's configuration handling; runs anywhere.
#   ./test-dante-start.sh             the wrapper as installed 2026-10-11
#   ./test-dante-start.sh transport   usb16x16-dante-start-transport: the same cases, which it must pass
#                                     unchanged with no transport file, and then its own
set -uo pipefail
here=$(cd "$(dirname "$0")" && pwd)
wrapper=$here/usb16x16-dante-start
[ "${1:-}" = transport ] && wrapper=$here/usb16x16-dante-start-transport
export USB16X16_DANTE_TRANSPORT=/nonexistent/transport.conf
export USB16X16_DANTE_INFERNO_CONF=/nonexistent/asound-inferno-owner.conf
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/dsp" "$work/elsewhere"
printf 'usb16x16-dsp 1\n' > "$work/dsp/a.dsp"
printf 'usb16x16-dsp 1\n' > "$work/elsewhere/b.dsp"
if command -v sha256sum >/dev/null 2>&1; then sha=$(sha256sum "$work/dsp/a.dsp" | cut -c1-64); else sha=$(shasum -a 256 "$work/dsp/a.dsp" | cut -c1-64); fi
failures=0
run() {   # the configuration text; sets $out and $code
  printf '%s' "$1" > "$work/owner.conf"
  out=$(USB16X16_DANTE_CONF="$work/owner.conf" USB16X16_DSP_DIR="$work/dsp" USB16X16_DANTE_RUN_DIR=/run/x \
        USB16X16_DANTE_STATE_DIR=/var/x USB16X16_DANTE_OWNER=/bin/owner "$wrapper" --print 2>&1 | tr '\n' ' ')
  code=${PIPESTATUS[0]}
}
expect() {   # name, wanted exit, wanted substring
  if [ "$code" != "$2" ] || [[ $out != *"$3"* ]]; then
    echo "FAIL: $1 (exit $code): $out"; failures=$((failures + 1))
  fi
}
base="/bin/owner --seconds 0 --ppm-file /var/x/usb16x16-dante-owner.ppm --log-every 60 "

rm -f "$work/owner.conf"
out=$(USB16X16_DANTE_CONF="$work/owner.conf" USB16X16_DANTE_STATE_DIR=/var/x USB16X16_DANTE_OWNER=/bin/owner "$wrapper" --print | tr '\n' ' '); code=$?
[ "$out" = "$base" ] || { echo "FAIL: no file is the old command line: $out"; failures=$((failures + 1)); }
run ""; [ "$out" = "$base" ] || { echo "FAIL: an empty file is the old command line: $out"; failures=$((failures + 1)); }
run $'# comment\n\nMETERS=1\n';                expect "meters" 0 "--log-every 60 --meter-file /run/x/meters.txt "
run $'METERS=0\n';                              [ "$out" = "$base" ] || { echo "FAIL: METERS=0: $out"; failures=$((failures + 1)); }
run "METERS=1"$'\n'"DSP_PRESET=$work/dsp/a.dsp"$'\n'"DSP_SHA256=$sha"$'\n'
expect "preset" 0 "--meter-file /run/x/meters.txt --dsp-preset $work/dsp/a.dsp "
[[ $out != *dsp-live* ]] || { echo "FAIL: no live file without DSP_LIVE=1"; failures=$((failures + 1)); }
run "DSP_PRESET=$work/dsp/a.dsp"$'\n'"DSP_SHA256=$sha"$'\n'"DSP_LIVE=1"   # no final newline
expect "live" 0 "--dsp-preset $work/dsp/a.dsp --dsp-live-file /run/x/dsp-live.dsp --dsp-live-status /run/x/dsp-live.status "

run "DSP_PRESET=$work/dsp/a.dsp"$'\n';                                          expect "preset without hash" 2 "needs DSP_SHA256"
run "DSP_PRESET=$work/dsp/a.dsp"$'\n'"DSP_SHA256=$(printf '0%.0s' {1..64})"$'\n'; expect "wrong hash" 2 "hashes to"
run "DSP_PRESET=$work/dsp/missing.dsp"$'\n'"DSP_SHA256=$sha"$'\n';              expect "missing preset" 2 "missing or unreadable"
run "DSP_PRESET=$work/elsewhere/b.dsp"$'\n'"DSP_SHA256=$sha"$'\n';              expect "preset elsewhere" 2 "directly under"
run "DSP_PRESET=$work/dsp/../elsewhere/b.dsp"$'\n'"DSP_SHA256=$sha"$'\n';       expect "preset by .." 2 "directly under"
run $'DSP_LIVE=1\n';                                                            expect "live without preset" 2 "needs DSP_PRESET"
run "DSP_SHA256=$sha"$'\n';                                                     expect "hash without preset" 2 "without DSP_PRESET"
run $'METERS=2\n';                                                              expect "bad METERS" 2 "METERS must be"
run $'DSP_SHA256=xyz\n';                                                        expect "bad hash text" 2 "64 hex digits"
run $'SOMETHING=1\n';                                                           expect "unknown key" 2 "unknown key"
run $'METERS=1; rm -rf /\n';                                                    expect "nothing is executed" 2 "METERS must be"
run $'export METERS=1\n';                                                       expect "not KEY=value" 2 "not KEY=value"
run $'RATE=48000\n';                                                            expect "rate" 0 "--log-every 60 --rate 48000 "
run "RATE=96000"$'\n'"METERS=1"$'\n'"DSP_PRESET=$work/dsp/a.dsp"$'\n'"DSP_SHA256=$sha"$'\n'
expect "rate with a preset" 0 "--log-every 60 --rate 96000 --meter-file /run/x/meters.txt --dsp-preset $work/dsp/a.dsp "
run $'RATE=32000\n';                                                            expect "not a Dante rate" 2 "RATE must be a Dante rate"
run $'RATE=48000 \n';                                                           expect "rate with trailing text" 2 "RATE must be a Dante rate"
if [ "${1:-}" = transport ]; then
  export USB16X16_DANTE_TRANSPORT=$work/transport.conf
  tr_run() { printf '%s' "$1" > "$work/transport.conf"; run "$2"; }
  tr_run $'# the return queue\nRX_QUEUE=96\n' ""
  [ "$out" = "${base}--rx-queue 96 " ] || { echo "FAIL: RX_QUEUE alone: $out"; failures=$((failures + 1)); }
  tr_run $'RX_QUEUE=96\n' $'METERS=1\n';      expect "queue with meters" 0 "--log-every 60 --rx-queue 96 --meter-file /run/x/meters.txt "
  tr_run "RX_QUEUE=112" "DSP_PRESET=$work/dsp/a.dsp"$'\n'"DSP_SHA256=$sha"$'\n'"DSP_LIVE=1"
  expect "queue with a live preset" 0 "--rx-queue 112 --dsp-preset $work/dsp/a.dsp --dsp-live-file /run/x/dsp-live.dsp "
  tr_run "" "";                                 [ "$out" = "$base" ] || { echo "FAIL: an empty transport file: $out"; failures=$((failures + 1)); }
  tr_run $'RX_QUEUE=95\n' "";                   expect "queue too small" 2 "RX_QUEUE must be"
  tr_run $'RX_QUEUE=4096\n' "";                 expect "queue too large" 2 "RX_QUEUE must be"
  tr_run $'RX_QUEUE=96; reboot\n' "";           expect "nothing is executed" 2 "RX_QUEUE must be"
  tr_run $'PERIOD=96\n' "";                     expect "unknown transport key" 2 "unknown key"
  tr_run $'PERIOD_96000=96\n' "";               expect "unknown per-rate key" 2 "unknown key PERIOD_96000"
  tr_run $'RATE_REQUESTS_96000=1\n' "";         expect "rate requests are not per rate" 2 "unknown key RATE_REQUESTS_96000"
  tr_run $'RX_QUEUE_32000=96\n' "";             expect "not a Dante rate suffix" 2 "unknown key RX_QUEUE_32000"
  tr_run $'METERS=1\n' "";                      expect "owner.conf keys do not belong there" 2 "unknown key"
  tr_run $'RX_QUEUE=96\n' $'RX_QUEUE=96\n';     expect "transport keys do not belong in owner.conf" 2 "unknown key"
  tr_run $'RX_QUEUE=96\n' $'RATE=96000\n';       expect "rate before the queue" 0 "--log-every 60 --rate 96000 --rx-queue 96 "
  tr_run $'RATE=96000\n' "";                      expect "the rate belongs in owner.conf" 2 "unknown key"
  tr_run $'RX_QUEUE=96\nRATE_REQUESTS=1\n' $'METERS=1\n'
  expect "rate requests" 0 "--rx-queue 96 --rate-request-file /run/x/rate-request --meter-file /run/x/meters.txt "
  tr_run $'RATE_REQUESTS=0\n' "";               [ "$out" = "$base" ] || { echo "FAIL: RATE_REQUESTS=0: $out"; failures=$((failures + 1)); }
  tr_run $'RATE_REQUESTS=yes\n' "";             expect "bad RATE_REQUESTS" 2 "RATE_REQUESTS must be"
  tr_run $'RX_QUEUE=96\nRATE_REQUESTS=1\nPRIME_DROP=24\nCAPTURE_DRAIN=1\n' $'METERS=1\n'
  expect "deterministic round trip" 0 "--rx-queue 96 --rate-request-file /run/x/rate-request --prime-drop 24 --capture-drain --meter-file /run/x/meters.txt "
  tr_run $'PRIME_DROP=0\n' "";                  expect "a drop of zero" 0 "--log-every 60 --prime-drop 0 "
  tr_run $'CAPTURE_DRAIN=0\n' "";               [ "$out" = "$base" ] || { echo "FAIL: CAPTURE_DRAIN=0: $out"; failures=$((failures + 1)); }
  tr_run $'PRIME_DROP=49\n' "";                 expect "drop too large" 2 "PRIME_DROP must be"
  tr_run $'PRIME_DROP=-1\n' "";                 expect "negative drop" 2 "PRIME_DROP must be"
  tr_run $'CAPTURE_DRAIN=yes\n' "";             expect "bad CAPTURE_DRAIN" 2 "CAPTURE_DRAIN must be"
  # The drop's limit is one block (2026-11-01): 48 for a plain or 48 kHz key, 96 for a 96 kHz one.
  tr_run $'PRIME_DROP_96000=96\n' $'RATE=96000\n';         expect "a drop of 96 at 96" 0 "--rate 96000 --prime-drop 96 "
  tr_run $'PRIME_DROP_96000=97\n' "";                      expect "96 kHz drop too large" 2 "PRIME_DROP_96000 must be a number of frames from 0 to 96"
  tr_run $'PRIME_DROP_48000=72\n' "";                      expect "48 kHz drop of 72" 2 "PRIME_DROP_48000 must be a number of frames from 0 to 48"
  tr_run $'PRIME_DROP=72\n' $'RATE=96000\n';               expect "a plain drop keeps 48, at 96 too" 2 "PRIME_DROP must be a number of frames from 0 to 48"
  # Per-rate keys (2026-10-31): the depths, and KEY_<rate> winning at its rate only.
  tr_run $'TX_LEAD=96\nBUFFER=1024\nGUARD=256\nRX_SLACK=96\nUSB_PERIOD=48\nUSB_BUFFER=480\n' ""
  expect "the depths" 0 "--log-every 60 --rx-slack 96 --buffer 1024 --tx-lead 96 --guard 256 --usb-period 48 --usb-buffer 480 "
  tr_run $'RX_QUEUE_96000=192\nRX_QUEUE=96\n' "";           expect "a 96 key at 48" 0 "--log-every 60 --rx-queue 96 "
  tr_run $'RX_QUEUE_96000=192\nRX_QUEUE=96\n' $'RATE=96000\n'; expect "a 96 key at 96, whatever the order" 0 "--rate 96000 --rx-queue 192 "
  tr_run $'RX_QUEUE_48000=112\n' "";                        expect "a 48000 key with no RATE=" 0 "--log-every 60 --rx-queue 112 "
  tr_run $'PRIME_DROP=28\nPRIME_DROP_96000=\n' $'RATE=96000\n'
  [ "$out" = "${base}--rate 96000 " ] || { echo "FAIL: an empty per-rate key turns the option off: $out"; failures=$((failures + 1)); }
  tr_run $'CAPTURE_DRAIN=1\nCAPTURE_DRAIN_96000=0\n' $'RATE=96000\n'
  [ "$out" = "${base}--rate 96000 " ] || { echo "FAIL: CAPTURE_DRAIN_96000=0: $out"; failures=$((failures + 1)); }
  tr_run $'RX_QUEUE_96000=4096\n' "";                       expect "a per-rate key is checked at any rate" 2 "RX_QUEUE must be"
  tr_run $'RX_QUEUE=\n' "";                                 expect "a plain key may not be empty" 2 "RX_QUEUE must be"
  tr_run $'BUFFER=100\n' "";                                expect "buffer too small" 2 "BUFFER must be"
  # The staged files: at 48 the installed command line exactly, at 96 arm A, at 44.1 the 48 figures.
  cp "$here/transport-rate96.conf" "$work/transport.conf"; run $'METERS=1\n'; at48_new=$out
  cp "$here/transport-ratepoll.conf" "$work/transport.conf"; run $'METERS=1\n'
  [ "$at48_new" = "$out" ] || { echo "FAIL: transport-rate96.conf changes the 48 kHz line: $at48_new"; failures=$((failures + 1)); }
  cp "$here/transport-rate96.conf" "$work/transport.conf"; run $'RATE=96000\nMETERS=1\n'
  [ "$out" = "${base}--rate 96000 --rx-queue 192 --rx-slack 192 --buffer 2048 --tx-lead 256 --guard 512 --usb-period 96 --usb-buffer 960 --rate-request-file /run/x/rate-request --meter-file /run/x/meters.txt " ] ||
    { echo "FAIL: transport-rate96.conf at 96: $out"; failures=$((failures + 1)); }
  run $'RATE=44100\nMETERS=1\n'
  [ "$out" = "${base}--rate 44100 --rx-queue 96 --rate-request-file /run/x/rate-request --prime-drop 28 --capture-drain --meter-file /run/x/meters.txt " ] ||
    { echo "FAIL: transport-rate96.conf at 44.1: $out"; failures=$((failures + 1)); }
  # transport-rate96-drop.conf: the 48 line unchanged, 96 with the drop and the drain.
  cp "$here/transport-rate96-drop.conf" "$work/transport.conf"; run $'METERS=1\n'
  [ "$at48_new" = "$out" ] || { echo "FAIL: transport-rate96-drop.conf changes the 48 kHz line: $out"; failures=$((failures + 1)); }
  run $'RATE=96000\nMETERS=1\n'
  [ "$out" = "${base}--rate 96000 --rx-queue 192 --rx-slack 192 --buffer 2048 --tx-lead 256 --guard 512 --usb-period 96 --usb-buffer 960 --rate-request-file /run/x/rate-request --prime-drop 48 --capture-drain --meter-file /run/x/meters.txt " ] ||
    { echo "FAIL: transport-rate96-drop.conf at 96: $out"; failures=$((failures + 1)); }
  # transport-rate96-drop96.conf (2026-11-01): the same, with a drop of 96 at 96.
  cp "$here/transport-rate96-drop96.conf" "$work/transport.conf"; run $'METERS=1\n'
  [ "$at48_new" = "$out" ] || { echo "FAIL: transport-rate96-drop96.conf changes the 48 kHz line: $out"; failures=$((failures + 1)); }
  run $'RATE=96000\nMETERS=1\n'
  [ "$out" = "${base}--rate 96000 --rx-queue 192 --rx-slack 192 --buffer 2048 --tx-lead 256 --guard 512 --usb-period 96 --usb-buffer 960 --rate-request-file /run/x/rate-request --prime-drop 96 --capture-drain --meter-file /run/x/meters.txt " ] ||
    { echo "FAIL: transport-rate96-drop96.conf at 96: $out"; failures=$((failures + 1)); }
  run $'RATE=44100\nMETERS=1\n'
  case "$out" in *"--prime-drop 28 --capture-drain"*) ;; *) echo "FAIL: transport-rate96-drop96.conf at 44.1: $out"; failures=$((failures + 1)) ;; esac
  # transport-rate882.conf (2026-11-01): 48, 96 and 44.1 as drop96's; 88.2 at arm A with a drop of 72.
  cp "$here/transport-rate96-drop96.conf" "$work/transport.conf"; run $'RATE=96000\nMETERS=1\n'; at96_drop96=$out
  run $'RATE=44100\nMETERS=1\n'; at441_drop96=$out
  cp "$here/transport-rate882.conf" "$work/transport.conf"; run $'METERS=1\n'
  [ "$at48_new" = "$out" ] || { echo "FAIL: transport-rate882.conf changes the 48 kHz line: $out"; failures=$((failures + 1)); }
  run $'RATE=96000\nMETERS=1\n'
  [ "$at96_drop96" = "$out" ] || { echo "FAIL: transport-rate882.conf changes the 96 kHz line: $out"; failures=$((failures + 1)); }
  run $'RATE=44100\nMETERS=1\n'
  [ "$at441_drop96" = "$out" ] || { echo "FAIL: transport-rate882.conf changes the 44.1 kHz line: $out"; failures=$((failures + 1)); }
  run $'RATE=88200\nMETERS=1\n'
  [ "$out" = "${base}--rate 88200 --rx-queue 192 --rx-slack 192 --buffer 2048 --tx-lead 256 --guard 512 --usb-period 96 --usb-buffer 960 --rate-request-file /run/x/rate-request --prime-drop 72 --capture-drain --meter-file /run/x/meters.txt " ] ||
    { echo "FAIL: transport-rate882.conf at 88.2: $out"; failures=$((failures + 1)); }
  at882_rate882=$out
  # IDLE_PHASE (2026-11-20): --idle-phase US after the capture drain; none without the key.
  tr_run $'IDLE_PHASE=60\n' "";                             expect "an idle phase" 0 "--log-every 60 --idle-phase 60 "
  tr_run $'IDLE_PHASE=0\n' "";                              expect "an idle phase of zero" 0 "--log-every 60 --idle-phase 0 "
  tr_run $'IDLE_PHASE=999\n' "";                            expect "the largest idle phase" 0 "--log-every 60 --idle-phase 999 "
  tr_run $'PRIME_DROP=28\nCAPTURE_DRAIN=1\nIDLE_PHASE=60\n' $'METERS=1\n'
  expect "idle phase after the drain" 0 "--prime-drop 28 --capture-drain --idle-phase 60 --meter-file /run/x/meters.txt "
  tr_run $'IDLE_PHASE=60\nIDLE_PHASE_96000=40\n' $'RATE=96000\n'; expect "a 96 idle phase at 96" 0 "--rate 96000 --idle-phase 40 "
  tr_run $'IDLE_PHASE=60\nIDLE_PHASE_96000=40\n' "";        expect "a 96 idle phase at 48" 0 "--log-every 60 --idle-phase 60 "
  tr_run $'IDLE_PHASE=60\nIDLE_PHASE_96000=\n' $'RATE=96000\n'
  [ "$out" = "${base}--rate 96000 " ] || { echo "FAIL: an empty IDLE_PHASE_96000 turns the option off: $out"; failures=$((failures + 1)); }
  tr_run $'IDLE_PHASE=1000\n' "";                           expect "idle phase too large" 2 "IDLE_PHASE must be a number of microseconds from 0 to 999"
  tr_run $'IDLE_PHASE=-1\n' "";                             expect "negative idle phase" 2 "IDLE_PHASE must be"
  tr_run $'IDLE_PHASE=60us\n' "";                           expect "idle phase not a number" 2 "IDLE_PHASE must be"
  tr_run $'IDLE_PHASE=60; reboot\n' "";                     expect "idle phase: nothing is executed" 2 "IDLE_PHASE must be"
  tr_run $'IDLE_PHASE=\n' "";                               expect "a plain idle phase may not be empty" 2 "IDLE_PHASE must be"
  tr_run $'IDLE_PHASE_96000=1000\n' "";                     expect "a per-rate idle phase is checked at any rate" 2 "IDLE_PHASE must be"
  # transport-idlephase.conf: transport-rate882.conf's line at every rate, with --idle-phase 60 after the drain.
  cp "$here/transport-idlephase.conf" "$work/transport.conf"; run $'METERS=1\n'
  [ "$out" = "${at48_new/--capture-drain /--capture-drain --idle-phase 60 }" ] || { echo "FAIL: transport-idlephase.conf at 48: $out"; failures=$((failures + 1)); }
  run $'RATE=96000\nMETERS=1\n'
  [ "$out" = "${at96_drop96/--capture-drain /--capture-drain --idle-phase 60 }" ] || { echo "FAIL: transport-idlephase.conf at 96: $out"; failures=$((failures + 1)); }
  run $'RATE=44100\nMETERS=1\n'
  [ "$out" = "${at441_drop96/--capture-drain /--capture-drain --idle-phase 60 }" ] || { echo "FAIL: transport-idlephase.conf at 44.1: $out"; failures=$((failures + 1)); }
  run $'RATE=88200\nMETERS=1\n'
  [ "$out" = "${at882_rate882/--capture-drain /--capture-drain --idle-phase 60 }" ] || { echo "FAIL: transport-idlephase.conf at 88.2: $out"; failures=$((failures + 1)); }
  [ "$(grep -v '^#' "$here/transport-idlephase.conf" | grep -v '^IDLE_PHASE=60$')" = "$(grep -v '^#' "$here/transport-rate882.conf")" ] ||
    { echo "FAIL: transport-idlephase.conf is not transport-rate882.conf plus IDLE_PHASE=60"; failures=$((failures + 1)); }
  # The Inferno widths (Milestone D2): read from the Inferno config; nothing added at 16.
  rm -f "$work/transport.conf"
  export USB16X16_DANTE_INFERNO_CONF=$work/inferno.conf
  cp "$here/../config/asound-inferno-owner-usb-aoip-rate882.conf" "$work/inferno.conf"
  run $'METERS=1\n'; expect "the installed Inferno config at 16 adds nothing" 0 "--log-every 60 --meter-file /run/x/meters.txt "
  [[ $out != *dante-rx-channels* && $out != *dante-tx-channels* ]] || { echo "FAIL: widths at 16: $out"; failures=$((failures + 1)); }
  sed 's/^\(\s*RX_CHANNELS\) "16"$/\1 "32"/' "$here/../config/asound-inferno-owner-usb-aoip-rate882.conf" > "$work/inferno.conf"
  grep -q 'RX_CHANNELS "32"' "$work/inferno.conf" || printf '\tRX_CHANNELS "32"\n' >> "$work/inferno.conf"
  run $'METERS=1\n'; expect "RX_CHANNELS 32" 0 "--meter-file /run/x/meters.txt --dante-rx-channels 32 "
  [[ $out != *dante-tx-channels* ]] || { echo "FAIL: TX at 16 added: $out"; failures=$((failures + 1)); }
  printf '\tRX_CHANNELS 32\n\tTX_CHANNELS "8"\n' > "$work/inferno.conf"
  run ""; expect "unquoted RX, TX 8" 0 "--log-every 60 --dante-rx-channels 32 --dante-tx-channels 8 "
  printf '\tRX_CHANNELS "33"\n' > "$work/inferno.conf"
  run ""; expect "RX 33 refused" 2 "RX_CHANNELS must be"
  printf '\tTX_CHANNELS "0"\n' > "$work/inferno.conf"
  run ""; expect "TX 0 refused" 2 "TX_CHANNELS must be"
  printf '\tRX_CHANNELS "x"\n' > "$work/inferno.conf"
  run ""; expect "RX not a number refused" 2 "RX_CHANNELS must be"
  printf '# no widths\n' > "$work/inferno.conf"
  run ""; [ "$out" = "$base" ] || { echo "FAIL: a config without widths: $out"; failures=$((failures + 1)); }
  export USB16X16_DANTE_INFERNO_CONF=/nonexistent/asound-inferno-owner.conf
  # USB_CHANNELS (2026-12-11): 32 adds --usb-channels 32 after the widths; 16 adds nothing.
  tr_run $'USB_CHANNELS=16\n' "";                    [ "$out" = "$base" ] || { echo "FAIL: USB_CHANNELS=16: $out"; failures=$((failures + 1)); }
  tr_run $'USB_CHANNELS=32\n' "";                    [ "$out" = "${base}--usb-channels 32 " ] || { echo "FAIL: USB_CHANNELS=32: $out"; failures=$((failures + 1)); }
  tr_run $'USB_CHANNELS=32\nIDLE_PHASE=60\n' $'METERS=1\n'
  [ "$out" = "${base}--idle-phase 60 --meter-file /run/x/meters.txt --usb-channels 32 " ] || { echo "FAIL: USB_CHANNELS=32 with meters: $out"; failures=$((failures + 1)); }
  export USB16X16_DANTE_INFERNO_CONF=$work/inferno.conf
  printf '\tRX_CHANNELS "32"\n\tTX_CHANNELS "32"\n' > "$work/inferno.conf"
  tr_run $'USB_CHANNELS=32\n' "";                    expect "32 after the Dante widths" 0 "--dante-rx-channels 32 --dante-tx-channels 32 --usb-channels 32 "
  export USB16X16_DANTE_INFERNO_CONF=/nonexistent/asound-inferno-owner.conf
  cp "$here/transport-idlephase.conf" "$work/transport.conf"; printf 'USB_CHANNELS=32\n' >> "$work/transport.conf"
  run $'RATE=96000\nMETERS=1\n'; [ "$out" = "${at96_drop96/--capture-drain /--capture-drain --idle-phase 60 }--usb-channels 32 " ] ||
    { echo "FAIL: transport-idlephase.conf plus USB_CHANNELS=32 at 96: $out"; failures=$((failures + 1)); }
  tr_run $'USB_CHANNELS=24\n' "";                    expect "USB_CHANNELS 24 refused" 2 "USB_CHANNELS must be 16 or 32"
  tr_run $'USB_CHANNELS=\n' "";                      expect "an empty USB_CHANNELS refused" 2 "USB_CHANNELS must be 16 or 32"
  tr_run $'USB_CHANNELS=32; reboot\n' "";            expect "USB_CHANNELS: nothing is executed" 2 "USB_CHANNELS must be"
  tr_run $'USB_CHANNELS_96000=32\n' "";              expect "USB_CHANNELS is not per rate" 2 "unknown key USB_CHANNELS_96000"
  tr_run $'USB_CHANNELS=32\n' $'USB_CHANNELS=32\n'; expect "USB_CHANNELS does not belong in owner.conf" 2 "unknown key"
  # PRIME_ANCHOR, TIE_PITCH, STARVE_FLOOR (2026-12-14): after --usb-channels; none without the keys.
  # Without them the line is the installed wrapper's (dc0db95a) at every rate.
  frozen=$here/../../install/dev-unit/wrapper-dc0db95a/usb16x16-dante-start-transport
  cp "$here/transport-idlephase.conf" "$work/transport.conf"
  for conf in "" $'RATE=44100\n' $'RATE=88200\n' $'RATE=96000\n'; do
    run "${conf}METERS=1"$'\n'; mine=$out; w=$wrapper; wrapper=$frozen; run "${conf}METERS=1"$'\n'; wrapper=$w
    [ "$mine" = "$out" ] || { echo "FAIL: transport-idlephase.conf ${conf:-48}: not dc0db95a's line: $mine"; failures=$((failures + 1)); }
  done
  tr_run $'PRIME_ANCHOR=0\nTIE_PITCH=0\n' "";        [ "$out" = "$base" ] || { echo "FAIL: PRIME_ANCHOR=0 TIE_PITCH=0: $out"; failures=$((failures + 1)); }
  tr_run $'CAPTURE_DRAIN=1\nPRIME_ANCHOR=1\n' "";     [ "$out" = "${base}--capture-drain --prime-anchor " ] || { echo "FAIL: PRIME_ANCHOR=1: $out"; failures=$((failures + 1)); }
  tr_run $'TIE_PITCH=1\n' "";                         [ "$out" = "${base}--tie-pitch " ] || { echo "FAIL: TIE_PITCH=1: $out"; failures=$((failures + 1)); }
  tr_run $'STARVE_FLOOR=41\n' "";                     [ "$out" = "${base}--starve-floor 41 " ] || { echo "FAIL: STARVE_FLOOR=41: $out"; failures=$((failures + 1)); }
  tr_run $'STARVE_FLOOR=32\n' "";                     expect "the smallest starve floor" 0 "--starve-floor 32 "
  tr_run $'STARVE_FLOOR=1024\n' "";                   expect "the largest starve floor" 0 "--starve-floor 1024 "
  tr_run $'STARVE_FLOOR=41\nTIE_PITCH=1\nPRIME_ANCHOR=1\nCAPTURE_DRAIN=1\nUSB_CHANNELS=32\n' "METERS=1"$'\n'"DSP_PRESET=$work/dsp/a.dsp"$'\n'"DSP_SHA256=$sha"$'\n'
  expect "the three after --usb-channels, before the preset" 0 "--capture-drain --meter-file /run/x/meters.txt --usb-channels 32 --prime-anchor --tie-pitch --starve-floor 41 --dsp-preset $work/dsp/a.dsp "
  tr_run $'PRIME_ANCHOR=1\n' "";                      expect "an anchor without the drain" 2 "PRIME_ANCHOR=1 needs CAPTURE_DRAIN=1"
  tr_run $'PRIME_ANCHOR=1\nCAPTURE_DRAIN=0\n' "";     expect "an anchor with the drain off" 2 "PRIME_ANCHOR=1 needs CAPTURE_DRAIN=1"
  tr_run $'PRIME_ANCHOR=1\nCAPTURE_DRAIN=1\nCAPTURE_DRAIN_96000=0\n' ""
  expect "an anchor without the drain at another rate is refused at 48 too" 2 "at 96000 Hz"
  tr_run $'PRIME_ANCHOR=1\nCAPTURE_DRAIN_48000=1\n' ""
  expect "an anchor with the drain at 48 only is refused for 44.1" 2 "at 44100 Hz"
  tr_run $'PRIME_ANCHOR=1\nCAPTURE_DRAIN=1\nCAPTURE_DRAIN_96000=0\nPRIME_ANCHOR_96000=0\n' $'RATE=96000\n'
  [ "$out" = "${base}--rate 96000 " ] || { echo "FAIL: anchor and drain both off at 96: $out"; failures=$((failures + 1)); }
  tr_run $'PRIME_ANCHOR=1\nCAPTURE_DRAIN=1\nPRIME_ANCHOR_96000=\n' $'RATE=96000\n'
  [ "$out" = "${base}--rate 96000 --capture-drain " ] || { echo "FAIL: an empty PRIME_ANCHOR_96000 turns it off: $out"; failures=$((failures + 1)); }
  tr_run $'STARVE_FLOOR=41\nSTARVE_FLOOR_96000=\n' $'RATE=96000\n'
  [ "$out" = "${base}--rate 96000 " ] || { echo "FAIL: an empty STARVE_FLOOR_96000 turns it off: $out"; failures=$((failures + 1)); }
  tr_run $'STARVE_FLOOR=41\nSTARVE_FLOOR_96000=82\n' $'RATE=96000\n'; expect "a 96 starve floor at 96" 0 "--rate 96000 --starve-floor 82 "
  tr_run $'PRIME_ANCHOR=yes\n' "";                    expect "bad PRIME_ANCHOR" 2 "PRIME_ANCHOR must be 0 or 1"
  tr_run $'PRIME_ANCHOR=\n' "";                       expect "an empty PRIME_ANCHOR" 2 "PRIME_ANCHOR must be 0 or 1"
  tr_run $'TIE_PITCH=2\n' "";                         expect "bad TIE_PITCH" 2 "TIE_PITCH must be 0 or 1"
  tr_run $'TIE_PITCH=1; reboot\n' "";                 expect "tie pitch: nothing is executed" 2 "TIE_PITCH must be"
  for v in 0 31 1025 041 -41 41f '' '41; reboot'; do
    tr_run "STARVE_FLOOR=$v"$'\n' "";                 expect "STARVE_FLOOR=$v refused" 2 "STARVE_FLOOR must be a number of frames from 32 to 1024"
  done
  tr_run $'STARVE_FLOOR_96000=31\n' "";               expect "a per-rate starve floor is checked at any rate" 2 "STARVE_FLOOR must be"
  tr_run $'TIE_PITCH=1\n' $'TIE_PITCH=1\n';           expect "TIE_PITCH does not belong in owner.conf" 2 "unknown key"
  # transport-usb32.conf (2026-12-14): transport-idlephase.conf's line at every rate, then the four.
  [ "$(grep -v '^#' "$here/transport-usb32.conf")" = "$(grep -v '^#' "$here/transport-idlephase.conf")"$'\nUSB_CHANNELS=32\nPRIME_ANCHOR=1\nTIE_PITCH=1\nSTARVE_FLOOR=41' ] ||
    { echo "FAIL: transport-usb32.conf is not transport-idlephase.conf plus the four keys"; failures=$((failures + 1)); }
  for conf in "" $'RATE=44100\n' $'RATE=88200\n' $'RATE=96000\n'; do
    cp "$here/transport-idlephase.conf" "$work/transport.conf"; run "${conf}METERS=1"$'\n'; idle=$out
    cp "$here/transport-usb32.conf" "$work/transport.conf"; run "${conf}METERS=1"$'\n'
    [ "$code" = 0 ] && [ "$out" = "${idle}--usb-channels 32 --prime-anchor --tie-pitch --starve-floor 41 " ] ||
      { echo "FAIL: transport-usb32.conf ${conf:-48}: $out"; failures=$((failures + 1)); }
    case "$out" in *"--capture-drain "*) ;; *) echo "FAIL: transport-usb32.conf ${conf:-48} without --capture-drain: $out"; failures=$((failures + 1)) ;; esac
  done
fi
if [ "$failures" -eq 0 ]; then echo "test-dante-start: all passed"; else echo "test-dante-start: $failures FAILED"; exit 1; fi
