#!/bin/bash
# On audio-dev as root. Start one short host open when READY appears.
# Only USB IRQ timing and endpoint metadata, in a private tracefs instance.
set -euo pipefail
irq=$(awk '/1000480000.usb/ {sub(/:$/, "", $1); print $1}' /proc/interrupts)
[[ $irq =~ ^[0-9]+$ && $(cat "/proc/irq/$irq/effective_affinity_list") == 0 ]]
dir=/sys/kernel/tracing/instances/aoip-$$
mkdir "$dir"
cleanup() {
    echo 0 > "$dir/tracing_on"
    rmdir "$dir"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
cd "$dir"
echo 0 > tracing_on
echo 1 > tracing_cpumask
echo mono > trace_clock
echo 32768 > per_cpu/cpu0/buffer_size_kb
for event in irq_handler_entry irq_handler_exit; do
    echo "irq == $irq" > "events/irq/$event/filter"
    echo 1 > "events/irq/$event/enable"
done
echo 1 > events/gadget/usb_gadget_giveback_request/enable
echo 1 > tracing_on
echo READY >&2
sleep 5
echo 0 > tracing_on
cat per_cpu/cpu0/stats >&2
# The 50-impulse open lasts about 13.46 s. Keep the dump off the audio
# interface until the stream closes, including host launch time.
sleep 15
cat trace
