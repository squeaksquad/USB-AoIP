#!/bin/bash
# usb-empty-trace.sh check | light SECONDS | full SECONDS [CAPTURES]
#
# On the Pi as root: why does the gadget sometimes send the Mac an empty packet?
# (PROJECT_HANDOFF.md 2026-12-21; tools/diag/usb-drift-watch.py logs them on the Mac.)
#
# dwc2 arms one isochronous IN transfer at a time, so after each packet the
# interrupt handler has less than one 125 us microframe to arm the next. When a
# request's microframe passes, dwc2 gives it back with -ENODATA (-61). That is
# the expected sign of an empty packet; `light` tests it, `full` finds the cause.
#
#   check  set everything up with tracing off, then remove it
#   light  record failed USB completions only. Compare with the Mac's log first
#   full   also keep the last ~0.3 s of CPU 0 (interrupts, softirqs, task switches,
#          USB completions) in memory; each -ENODATA on the audio IN endpoint
#          freezes it, and it is saved. Default 8 captures, at most 20
#
# Stop early: touch /tmp/usb-empty-stop (any user). SECONDS is 10 to 7200.
# Output: /dev/shm/usb-empty/<mode>-<time>/ (memory, not the SD card); read it on
# the Mac with usb-empty-read.py.
#
# Uses only kernel tracepoints, in two tracefs instances of its own, removed on
# exit. No kprobes, no module, no service and no setting outside them is touched.
# `full` adds a few microseconds to each USB interrupt, so it can itself cause
# empty packets: run it when nobody needs the audio, and compare the rates.
set -euo pipefail

T=${USB_EMPTY_TRACEFS:-/sys/kernel/tracing}
OUT=${USB_EMPTY_OUT:-/dev/shm/usb-empty}
STOP=${USB_EMPTY_STOP:-/tmp/usb-empty-stop}
ERR=$T/instances/usb-empty-err
RING=$T/instances/usb-empty-ring
RING_KB=2048
GIVEBACK=events/gadget/usb_gadget_giveback_request
# The audio data endpoint: IN, and longer than the 4-byte feedback and the status endpoint.
MISSED='name ~ "*in" && length > 64 && status == -61'
RING_EVENTS="gadget/usb_gadget_giveback_request gadget/usb_ep_queue irq/irq_handler_entry irq/irq_handler_exit irq/softirq_entry irq/softirq_exit sched/sched_switch"
RING_OPTIONAL="ipi/ipi_entry ipi/ipi_exit power/cpu_idle power/cpu_frequency"

log() { echo "usb-empty-trace: $*" >&2; }
die() { log "$*"; exit 1; }
usage() { echo "usage: $0 check | light SECONDS | full SECONDS [CAPTURES]" >&2; exit 2; }

mode=${1:-}; seconds=${2:-10}; captures=${3:-8}
case "$mode" in
  check) [ $# -eq 1 ] || usage ;;
  light) [ $# -eq 2 ] || usage ;;
  full)  [ $# -eq 2 ] || [ $# -eq 3 ] || usage ;;
  *) usage ;;
esac
[[ $seconds =~ ^[1-9][0-9]{1,3}$ ]] && [ "$seconds" -le 7200 ] || usage
[[ $captures =~ ^[1-9][0-9]?$ ]] && [ "$captures" -le 20 ] || usage

[ "$(id -u)" -eq 0 ] || [ -n "${USB_EMPTY_TRACEFS:-}" ] || die "run with sudo"
[ -d "$T/instances" ] || die "$T/instances is missing"
[ ! -e "$ERR" ] && [ ! -e "$RING" ] || die "an instance of an earlier run exists; is another trace running?"
[ ! -e "$STOP" ] || die "$STOP exists; remove it first"

made=()
cleanup() {
  trap - EXIT; trap '' HUP INT TERM
  for i in ${made[@]+"${made[@]}"}; do
    echo 0 > "$i/tracing_on" || true
    echo 0 > "$i/events/enable" || true
    if [ "$i" = "$RING" ]; then echo "!traceoff" > "$i/$GIVEBACK/trigger" 2>/dev/null || true; fi
    rmdir "$i" || log "could not remove $i"
  done
  log "tracing removed"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

make_instance() {
  mkdir "$1"; made+=("$1")
  echo 0 > "$1/tracing_on"
  echo mono > "$1/trace_clock"
}

make_instance "$ERR"
echo 256 > "$ERR/buffer_size_kb"
echo 'status != 0' > "$ERR/$GIVEBACK/filter"
echo 1 > "$ERR/$GIVEBACK/enable"

if [ "$mode" != light ]; then
  make_instance "$RING"
  echo 1 > "$RING/tracing_cpumask"       # CPU 0: every USB and network interrupt
  echo "$RING_KB" > "$RING/per_cpu/cpu0/buffer_size_kb"
  echo "traceoff if $MISSED" > "$RING/$GIVEBACK/trigger"
  for e in $RING_EVENTS; do echo 1 > "$RING/events/$e/enable"; done
  for e in $RING_OPTIONAL; do
    if [ -d "$RING/events/$e" ]; then echo 1 > "$RING/events/$e/enable"; else log "no event $e; going on without it"; fi
  done
  grep -q '^traceoff' "$RING/$GIVEBACK/trigger" || die "the trigger was not accepted"
fi
if [ "$mode" = check ]; then log "check: every event, filter and trigger was accepted"; exit 0; fi

# This script's own work stays off CPU 0 (USB) and CPU 2 (the audio owner).
if command -v taskset >/dev/null; then taskset -cp 3 $$ >/dev/null || true; fi
renice -n 10 -p $$ >/dev/null 2>&1 || true

run=$OUT/$mode-$(date +%Y%m%dT%H%M%S)
mkdir -p "$run"
clocks() {   # ties the trace clock (CLOCK_MONOTONIC) to wall time
  python3 -Ic 'import sys, time; print(sys.argv[1], "mono=%.6f" % time.monotonic(), "epoch=%.6f" % time.time())' "$1" >> "$run/clocks.txt"
}
counters() { { echo "== $1"; cat /proc/interrupts /proc/softirqs; } >> "$run/counters.txt" 2>/dev/null || true; }

counters start; clocks start
echo 1 > "$ERR/tracing_on"
if [ "$mode" = full ]; then echo 1 > "$RING/tracing_on"; fi
log "$mode: tracing for $seconds s into $run; touch $STOP to end it"

end=$((SECONDS + seconds)); n=0; status=timeout
while [ "$SECONDS" -lt "$end" ]; do
  if [ -e "$STOP" ]; then status=stopped; break; fi
  if [ "$mode" = full ] && [ "$(cat "$RING/tracing_on")" = 0 ]; then
    n=$((n + 1))
    gzip -1 < "$RING/trace" > "$run/capture-$(printf %02d "$n").txt.gz"
    log "capture $n of $captures"
    if [ "$n" -ge "$captures" ]; then status=captures; break; fi
    echo > "$RING/trace"
    echo 1 > "$RING/tracing_on"
  fi
  sleep 0.2
done
echo 0 > "$ERR/tracing_on"
clocks end; counters end
cat "$ERR/trace" > "$run/errors.txt"
echo "mode=$mode seconds=$seconds captures=$n end=$status" > "$run/run.txt"
chmod -R a+rX "$OUT"
log "done ($status): $(grep -c 'status -' "$run/errors.txt" || true) failed completions, $n captures"
echo "$run"
