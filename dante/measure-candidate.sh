#!/bin/zsh
# Measure the USB round trip through the Dante endpoint with the Mac harness.
# The Dante counterpart of work/aes67-candidate/measure-under-service.sh: same
# harness, same signal gating (three consecutive 8-impulse probes agreeing
# before the main run), but the Pi-side checks are for the Dante stack: the
# AES67 service stopped, Statime running, an endpoint process running, and the
# endpoint's log read before and after for xruns and Inferno errors.
#
#   measure-candidate.sh FRAMES IMPULSES [LABEL]     impulse run on channel 1
#   measure-candidate.sh noise FRAMES [LABEL]        hole probe: out 1 / in 2, 0.1
#                                                    load on the other channels,
#                                                    capture analysed by zeros.py
#   measure-candidate.sh soak [SECONDS] [FRAMES] [LABEL]
#                                                    all-16 (or all-32) continuous load (the
#                                                    battery's soak): every channel
#                                                    must return signal with no zero
#                                                    run of 4 or more; default 600 s.
#                                                    With a preset running, zero runs
#                                                    are put to soak_reference.py: a
#                                                    low-passed output crosses zero
#                                                    slowly, and each run must be one
#                                                    the preset produces; the Mac's
#                                                    gain for that check comes from
#                                                    USB16X16_HOST_GAIN (a direct run's
#                                                    hostgain or bitexact report)
# USB16X16_OTHER_LOAD=0.1 loads the other 15 channels in the impulse run.
# USB16X16_LOOP_CHANNELS=N (soak): only channels 1..N are looped back, so only they
#                                  are judged; all 16 are still loaded. For a loop
#                                  narrower than the device (2026-10-29: 8 channels at
#                                  96 kHz, where MADI halves). Default the device's
#                                  width: 16, or 32 on a 32-channel device such as
#                                  USB16X16_DEVICE="USB-AoIP 32" (2026-12-11), where
#                                  all 32 are loaded and N may be up to 32. Passed
#                                  to a preset's zero-run check (soak_reference.py),
#                                  whose reference is 16 channels wide: on a 32-channel
#                                  capture it judges channels 1-16 only, and a zero run
#                                  on a looped channel above 16 is inconclusive (a FAIL).
# USB16X16_PI=user@host reaches another Pi (default bdimaio@169.254.92.97), and
# USB16X16_PI_KEYALIAS the name its SSH host key is recorded under (default
# audio-dev.local): a unit on another SD card has its own key (2026-12-14).
# Close RTL Utility first: the harness and RTL never share the device.
set -uo pipefail

script_dir=${0:A:h}
repo_root=${script_dir:h}
mode=impulse
if [[ "${1:-}" == noise || "${1:-}" == soak ]]; then mode=$1; shift; fi
if [[ $mode == soak ]]; then
  soak_seconds=${1:-600}; frames=${2:-32}; label=${3:-dante}; impulses=0
else
  frames=${1:-32}
  if [[ $mode == noise ]]; then impulses=100; label=${2:-dante}; else impulses=${2:-800}; label=${3:-dante}; fi
fi
maximum_lag_ms=${USB16X16_MAX_LAG_MS:-200}
ready_max_spread=${USB16X16_READY_MAX_SPREAD_SAMPLES:-9}
required_probes=${USB16X16_REQUIRED_SIGNAL_PROBES:-3}
probe_attempts=${USB16X16_SIGNAL_PROBE_ATTEMPTS:-40}
other_load=${USB16X16_OTHER_LOAD:-}
load_args=()
if [[ -n "$other_load" ]]; then load_args=(--other-channel-load-amplitude "$other_load"); fi
app_binary="$repo_root/tools/latency-harness/.build/USB16x16 Latency.app/Contents/MacOS/usb16x16-latency"
# The Mac's name for the gadget (USB 16x16 until 2026-10-30); USB16X16_DEVICE overrides it.
device=${USB16X16_DEVICE:-USB-AoIP}
zeros_py="$repo_root/tools/analysis/zeros.py"
timestamp=$(date -u +%Y%m%dT%H%M%SZ)
out_dir="$repo_root/outputs/latency"
stem="${label}-roundtrip-${frames}f-${timestamp}"
[[ $mode == noise ]] && stem="${label}-noise-ch2-${frames}f-${timestamp}"
[[ $mode == soak ]] && stem="${label}-soak-${soak_seconds}s-${frames}f-${timestamp}"
result_path="$out_dir/${stem}.json"
api_dir="$out_dir/${stem}-api"
mkdir -p "$api_dir"

# The Pi over eth0, where SSH has been since 2026-10-30 (the key is recorded as audio-dev.local);
# wlan0 (192.168.1.201) went dead twice on 2026-11-19/20 and took this script with it.
# USB16X16_PI=user@host overrides it, USB16X16_PI_KEYALIAS the host key's name.
pi() { ssh -o HostKeyAlias="${USB16X16_PI_KEYALIAS:-audio-dev.local}" -o BatchMode=yes -o ConnectTimeout=8 "${USB16X16_PI:-bdimaio@169.254.92.97}" "$@"; }

# One line of gates, then the endpoint's own account of itself.
pi_state() {
  pi 'f=$(ls -t /dev/shm/dante-alsaloop-*.log /dev/shm/dante-owner-*.log 2>/dev/null | head -1)
# Under usb16x16-dante.service the endpoint logs to the journal: read this start of it from there.
if [ "$(systemctl is-active usb16x16-dante 2>/dev/null)" = active ]; then
  f=/dev/shm/dante-service-journal.txt
  journalctl -u usb16x16-dante --no-pager -o cat _SYSTEMD_INVOCATION_ID="$(systemctl show usb16x16-dante -p InvocationID --value)" > $f 2>/dev/null
fi
# A candidate started by the launcher runs as "owner" from its staged copy and logs to /dev/shm.
echo "aes67=$(systemctl is-active usb16x16-aes67) statime=$(pgrep -xc statime) endpoint=$(( $(pgrep -xc alsaloop) + $(pgrep -xc usb16x16-dante-) + $(systemctl is-active --quiet usb16x16-dante-candidate && echo 1 || echo 0) )) udc=$(cat /sys/class/udc/*/state 2>/dev/null)"
echo "log=$f"
[ -n "$f" ] && { grep -m1 "^START" "$f"; echo "xrun_lines=$(grep -ciE "xrun|underrun" "$f") lag_lines=$(grep -ciE "lag of|dropout|clock jumped|media clock" "$f") error_lines=$(grep -c " ERROR " "$f") lines=$(wc -l < "$f")"; }
for d in pcm0c pcm0p; do echo "$d $(grep -E "state|delay" /proc/asound/UAC2Gadget/$d/sub0/status 2>/dev/null | tr -s " " | tr "\n" " ")"; done
echo "pitch $(amixer -c UAC2Gadget cget numid=1 | tail -1 | tr -d " :") $(amixer -c UAC2Gadget cget numid=2 | tail -1 | tr -d " :")"'
}

print -r -- "=== measure Dante candidate ($mode): ${frames} frames, ${impulses} impulses${soak_seconds:+, ${soak_seconds} s} ($timestamp)"
before=$(pi_state)
print -r -- "$before" | tee "$api_dir/pi-before.txt" | sed 's/^/  before: /'
gates=${before%%$'\n'*}
if [[ "$gates" != *"aes67=inactive"* || "$gates" == *"statime=0"* || "$gates" == *"endpoint=0"* ]]; then
  print -r -- "Dante stack is not up (need AES67 stopped, Statime and the endpoint running); refusing"
  print -r -- "exit=2"
  exit 2
fi
if ! "$app_binary" inspect --device "$device" >/dev/null 2>&1; then
  print -r -- "CoreAudio does not expose $device; refusing"
  print -r -- "exit=3"
  exit 3
fi

consecutive=0
signal_ready=
for attempt in $(seq 1 "$probe_attempts"); do
  probe_path="$api_dir/readiness-probe-${attempt}.json"
  if "$app_binary" measure --device "$device" --buffer-frames "$frames" \
       --input-channel 1 --output-channel 1 --impulses 8 \
       --maximum-lag-ms "$maximum_lag_ms" --output "$probe_path" \
       >/dev/null 2>"$api_dir/readiness-probe-${attempt}.log" &&
     USB16X16_PROBE="$probe_path" USB16X16_MAX_SPREAD="$ready_max_spread" /usr/bin/python3 - <<'PYEOF'
import json, os
probe = json.load(open(os.environ["USB16X16_PROBE"]))
delays = probe["correlation"]["perImpulseDelaySamples"]
peak = float(probe["capturedPeak"])
raise SystemExit(0 if peak >= 0.01 and max(delays) - min(delays) <= int(os.environ["USB16X16_MAX_SPREAD"]) else 1)
PYEOF
  then
    (( consecutive += 1 ))
    print -r -- "probe $attempt PASS consecutive=$consecutive" >> "$api_dir/settle.log"
  else
    consecutive=0
    print -r -- "probe $attempt FAIL consecutive=0 $(head -c 120 "$api_dir/readiness-probe-${attempt}.log" 2>/dev/null)" >> "$api_dir/settle.log"
  fi
  if (( consecutive >= required_probes )); then
    signal_ready=1
    print -r -- "return signal ready after $attempt probes"
    break
  fi
  sleep 1
done
if [[ -z "$signal_ready" ]]; then
  print -r -- "return signal never passed $required_probes consecutive probes"
  tail -5 "$api_dir/settle.log"
  print -r -- "exit=6"
  exit 6
fi

if [[ $mode == soak ]]; then
  "$app_binary" continuous --device "$device" --buffer-frames "$frames" \
    --seconds "$soak_seconds" --other-channel-load-amplitude 0.1 --output "$result_path" \
    >/dev/null 2>"$api_dir/measure.log"
  measure_exit=$?
  print -r -- "measure_exit=$measure_exit result=$result_path"
  if (( measure_exit == 0 )) && [[ -s "$result_path" ]]; then
    # Channels looped: USB16X16_LOOP_CHANNELS, or every channel the capture has (16, or 32 on a 32-channel device).
    loop_channels=${USB16X16_LOOP_CHANNELS:-$(/usr/bin/python3 -c 'import json, sys; print(len(json.load(open(sys.argv[1]))["channels"]))' "$result_path")}
    # The battery's criteria (work/dsp-service/validate.py): full-length capture,
    # signal on every channel, no zero run of 4 or more, nothing non-finite or at full scale.
    /usr/bin/python3 - "$result_path" "$loop_channels" <<'PYEOF'
import json, sys
d = json.load(open(sys.argv[1])); bad = []; zero_runs = []
loop = int(sys.argv[2])
if not 1 <= loop <= len(d["channels"]):
    print(f"soak: FAIL USB16X16_LOOP_CHANNELS={loop} is not 1..{len(d['channels'])}"); raise SystemExit(1)
if loop < len(d["channels"]):
    print(f"judging channels 1-{loop} of {len(d['channels'])} (USB16X16_LOOP_CHANNELS); the rest are loaded, not looped")
    d["channels"] = d["channels"][:loop]
rate = d["sampleRate"]    # the device's rate as the harness ran it (2026-10-17), not 48000
for key in ("inputDiscontinuities", "outputDiscontinuities"):
    if d.get(key): bad.append(f"{key}={d[key]}")
for i, c in enumerate(d["channels"], 1):
    why = []
    if c["samples"] < (d["seconds"] - 3) * rate: why.append("short")
    if c["peak"] < 1e-8: why.append("silent")
    if c["longestZeroRun"] >= 4: zero_runs.append(f"ch{i}: zero run {c['longestZeroRun']}")
    if c.get("nonFinite"): why.append("non-finite")
    if c.get("fullScaleSamples"): why.append("full scale")
    if why: bad.append(f"ch{i}: " + ", ".join(why))
runs = [c["longestZeroRun"] for c in d["channels"]]
peaks = [c["peak"] for c in d["channels"]]
print(f"rate={rate} channels={len(d['channels'])} seconds={d['seconds']} longest zero run max={max(runs)} peak min={min(peaks):.4f} max={max(peaks):.4f}")
print(f"discontinuities in={d.get('inputDiscontinuities')} out={d.get('outputDiscontinuities')}")
if bad:
    print("soak: FAIL " + "; ".join(bad + zero_runs)); raise SystemExit(1)
if zero_runs:
    # Not a verdict yet: with a preset running these may be the preset's own (soak_reference.py decides).
    print("zero runs: " + "; ".join(zero_runs)); raise SystemExit(3)
print("soak: PASS")
PYEOF
    verdict=$?
    if (( verdict == 3 )); then
      # Which preset the endpoint ran, from its own log; the artifact is fetched now that the audio has closed.
      preset=$(pi 'f=$(ls -t /dev/shm/dante-alsaloop-*.log /dev/shm/dante-owner-*.log 2>/dev/null | head -1)
[ "$(systemctl is-active usb16x16-dante 2>/dev/null)" = active ] && f=/dev/shm/dante-service-journal.txt
grep -m1 "^DSP loaded file=" "$f" 2>/dev/null | cut -d" " -f3 | cut -d= -f2-')
      if [[ -z "$preset" ]]; then
        print -r -- "soak: FAIL the zero runs above, with no preset running: a hole"
        measure_exit=7
      elif ! pi "cat '$preset'" > "$api_dir/preset.dsp" 2>/dev/null || [[ ! -s "$api_dir/preset.dsp" ]]; then
        print -r -- "soak: FAIL the zero runs above; the preset $preset could not be fetched to check them"
        measure_exit=7
      else
        print -r -- "preset $preset ($(shasum -a 256 "$api_dir/preset.dsp" | cut -c1-8)): checking each zero run against it"
        if (( loop_channels > 16 )); then
          print -r -- "the preset reference is 16 channels wide: it judges channels 1-16 of this capture only; a zero run on channels 17-$loop_channels cannot be checked and is inconclusive"
        fi
        # The Mac's gain each way, which the reference models. It cannot be measured now: the calibration's
        # constant codes go through the preset, which filters them (2026-10-27, loaded at 44.1). So it is the
        # hostgain or bitexact report of a direct or transparent run at this rate, named by USB16X16_HOST_GAIN.
        if [[ -n "${USB16X16_HOST_GAIN:-}" ]]; then
          cp "$USB16X16_HOST_GAIN" "$api_dir/host-gain.json"
        else
          print -r -- "host gain not given: set USB16X16_HOST_GAIN to a hostgain or bitexact report at this rate, from a direct run"
        fi
        # The monitor block (phase 3): the state and limits the owner applies after the stage, which the
        # reference models at rest, and the owner's status beside them as evidence. Absent (no monitor, an
        # older owner): nothing is passed and the reference is as before. One that exists but cannot be
        # fetched is still named, so the check reads it as missing evidence, never as the defaults.
        monitor_fetched=()
        for name src in state /run/usb-aoip-monitor/state limits /var/lib/usb16x16-apply/monitor-limits \
                        status /run/usb16x16-dante/monitor.status; do
          pi "[ -e '$src' ] || exit 3; cat '$src'" > "$api_dir/monitor-$name.txt" 2>/dev/null
          case $? in
            0) monitor_fetched+=($name) ;;
            3) rm -f "$api_dir/monitor-$name.txt" ;;
            *) rm -f "$api_dir/monitor-$name.txt"; monitor_fetched+=($name)
               print -r -- "monitor $name $src exists but could not be fetched" ;;
          esac
        done
        monitor_args=()
        if (( ${monitor_fetched[(Ie)state]} )); then
          monitor_args+=(--monitor-state "$api_dir/monitor-state.txt")
          (( ${monitor_fetched[(Ie)limits]} )) && monitor_args+=(--monitor-limits "$api_dir/monitor-limits.txt")
        fi
        /usr/bin/python3 "$script_dir/soak_reference.py" "$result_path" "$api_dir/preset.dsp" \
          --host-gain "$api_dir/host-gain.json" --output "$api_dir/reference" \
          --loop-channels "$loop_channels" "${monitor_args[@]}"
        case $? in
          0) print -r -- "soak: PASS, every zero run is the preset's own (reference in ${api_dir:t}/reference)" ;;
          1) print -r -- "soak: FAIL, a zero run the preset does not produce"; measure_exit=7 ;;
          *) print -r -- "soak: FAIL, the zero runs could not be checked against the preset (inconclusive is not a pass)"; measure_exit=7 ;;
        esac
      fi
    elif (( verdict != 0 )); then
      measure_exit=7
    fi
  else
    print -r -- "harness stderr: $(head -c 300 "$api_dir/measure.log")"
  fi
elif [[ $mode == noise ]]; then
  raw="$api_dir/capture.raw"
  USB16X16_DUMP="$raw" "$app_binary" measure --device "$device" --buffer-frames "$frames" \
    --output-channel 1 --input-channel 2 --other-channel-load-amplitude 0.1 \
    --impulses "$impulses" --maximum-lag-ms "$maximum_lag_ms" --output "$result_path" \
    >/dev/null 2>"$api_dir/measure.log"
  measure_exit=$?
  print -r -- "measure_exit=$measure_exit result=$result_path"
  if [[ -s "$raw" ]]; then
    /usr/bin/python3 "$zeros_py" "$raw" "$frames" | tee "$api_dir/zeros.txt"
    rm -f "$raw" "$raw.markers"     # several MB of floats; the analysis is what is kept
  else
    print -r -- "no capture dump; harness stderr: $(head -c 300 "$api_dir/measure.log")"
  fi
else
  "$app_binary" measure --device "$device" --buffer-frames "$frames" \
    --input-channel 1 --output-channel 1 --impulses "$impulses" "${load_args[@]}" \
    --maximum-lag-ms "$maximum_lag_ms" --output "$result_path" \
    >/dev/null 2>"$api_dir/measure.log"
  measure_exit=$?
  print -r -- "measure_exit=$measure_exit result=$result_path"
  if (( measure_exit == 0 )) && [[ -s "$result_path" ]]; then
    /usr/bin/python3 - "$result_path" <<'PYEOF'
import json, sys, collections
d = json.load(open(sys.argv[1])); c = d["correlation"]; st = c.get("statistics", {})
per = c.get("perImpulseDelaySamples") or []
levels = collections.Counter(per).most_common(4)
print(f"median={st.get('medianMilliseconds', 0):.3f} ms ({st.get('medianSamples')}) min={st.get('minimumSamples')} max={st.get('maximumSamples')} spread={(st.get('maximumSamples') or 0)-(st.get('minimumSamples') or 0)} score={c.get('score', 0):.3f} count={st.get('count')}")
print("levels=" + " ".join(f"{s}x{n}" for s, n in levels))
print(f"discontinuities in={d.get('inputDiscontinuities')} out={d.get('outputDiscontinuities')}")
lo, hi, med = d.get('ioOffsetMinimumSamples'), d.get('ioOffsetMaximumSamples'), st.get('medianSamples')
if lo is not None and med is not None:
    # What RTL Utility and a DAW read: the device-timeline lag plus the IOProc's output-minus-input offset.
    steady = "steady" if lo == hi else f"VARIED {lo}..{hi}"
    rate = d["deviceDuring"]["nominalSampleRate"]
    print(f"daw_timeline={(med + lo) * 1000 / rate:.3f} ms ({med + lo}) = {med} + io_offset {lo} ({steady}) at {rate:g} Hz")
PYEOF
  else
    print -r -- "harness stderr: $(head -c 300 "$api_dir/measure.log")"
  fi
fi

after=$(pi_state)
print -r -- "$after" | tee "$api_dir/pi-after.txt" | sed 's/^/  after: /'
count() { print -r -- "$1" | grep -o "$2=[0-9]*" | head -1 | cut -d= -f2; }
print -r -- "during run: xrun lines +$(( $(count "$after" xrun_lines) - $(count "$before" xrun_lines) )), lag lines +$(( $(count "$after" lag_lines) - $(count "$before" lag_lines) )), error lines +$(( $(count "$after" error_lines) - $(count "$before" error_lines) ))"
print -r -- ""
print -r -- "exit=$measure_exit"
