#!/bin/zsh
# holes-opens.sh N IMPULSES : N loaded impulse runs on "USB-AoIP 32", the owner's out_holes delta and the harness figures per run
cd /Users/bryandimaio/Development/USB-AoIP
B="tools/latency-harness/.build/USB16x16 Latency.app/Contents/MacOS/usb16x16-latency"
holes() { if [ "${SVC:-0}" = 1 ]; then ssh -o HostKeyAlias=audio-dev.local bdimaio@169.254.92.97 'journalctl -u usb16x16-dante -n 400 --no-pager | grep " USB t=" | tail -1 | grep -o "out_holes=[0-9]*" | cut -d= -f2'; else ssh -o HostKeyAlias=audio-dev.local bdimaio@169.254.92.97 'L=$(ls -t /dev/shm/dante-owner-*.log | head -1); grep "^USB t" $L | tail -1 | grep -o "out_holes=[0-9]*" | cut -d= -f2'; fi; }
for k in $(seq 1 $1); do
  a=$(holes)
  "$B" measure --device "${DEV:-USB-AoIP 32}" --buffer-frames ${3:-32} --input-channel 1 --output-channel 1 --impulses $2 --other-channel-load-amplitude 0.1 --maximum-lag-ms 200 --output /tmp/ho.json >/dev/null 2>&1
  sleep 11; b=$(holes); [ -n "${KEEP:-}" ] && cp /tmp/ho.json "$KEEP-$k.json"
  python3 - <<PY
import json,collections
d=json.load(open('/tmp/ho.json'));c=d['correlation'];per=c.get('perImpulseDelaySamples') or []
first=[i for i,x in enumerate(per) if x==collections.Counter(per).most_common(1)[0][0]][:1]
print("run $k out_holes +%d levels=%s score=%.3f disc=%s/%s first_at_level=%s daw=%s"%(${b:-0}-${a:-0},collections.Counter(per).most_common(3),c.get('score',0),d.get('inputDiscontinuities'),d.get('outputDiscontinuities'),first,(c['statistics']['medianSamples']+d.get('ioOffsetMinimumSamples',0))))
PY
done
