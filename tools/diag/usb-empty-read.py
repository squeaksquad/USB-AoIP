#!/usr/bin/env python3
"""usb-empty-read: read a run of usb-empty-trace.sh on the Mac.

  usb-empty-read.py RUN_DIR [--mac DRIFT.jsonl ...]

First it asks whether the Pi's -ENODATA completions on the audio IN endpoint
are the Mac's empty packets: each is matched by wall time with the
"empty-packet" records of usb-drift-watch.py (default: all of its files).
Then, for each capture, it prints what CPU 0 did before the missed packet:

  late      how far behind the 125 us grid the last good completion came. dwc2
            arms the next packet right after it
  refill    completion to requeue of that request: u_audio's copy, and any wait
            for the PCM stream lock
  gap       from the last good completion to the failed one
  longest   the longest interrupt handlers and softirqs in the last 1 ms

It reports; it does not name the cause. Compare a capture with its own normal
range (median and maximum), printed beside each figure.
"""
import argparse
import bisect
import gzip
import json
import re
import statistics
import sys
from datetime import datetime
from pathlib import Path

LOGS = Path.home() / "Library/Logs/USB-AoIP"
MICROFRAME = 125e-6
MATCH_S = 1.0
LINE = re.compile(r"^\s*(.+)-(\d+)\s+\[(\d+)\]\s+(?:\S+\s+)?(\d+\.\d+): (\w+): (.*)$")
USB = re.compile(r"^(\S+): req (\S+) length (\d+)/(\d+) .* status (-?\d+) -->")


def events(text):
    """(seconds, task, event, detail) for each trace line."""
    out = []
    for line in text.splitlines():
        if m := LINE.match(line):
            out.append((float(m[4]), m[1].strip(), m[5], m[6]))
    return out


def audio_in(detail):
    """(request, status) if this is the audio data endpoint, else None."""
    m = USB.match(detail)
    if m and m[1].endswith("in") and int(m[4]) > 64:
        return m[2], int(m[5])
    return None


def missed(evs):
    return [t for t, _, name, d in evs
            if name == "usb_gadget_giveback_request" and (a := audio_in(d)) and a[1] == -61]


def spans(evs):
    """(start, seconds, label) of interrupt handlers and softirqs."""
    out, irqs, softs = [], {}, {}
    for t, _, name, d in evs:
        if name == "irq_handler_entry":
            m = re.match(r"irq=(\d+) name=(.*)", d)
            irqs[m[1]] = (t, m[2])
        elif name == "irq_handler_exit":
            key = re.match(r"irq=(\d+)", d)[1]
            if key in irqs:
                start, label = irqs.pop(key)
                out.append((start, t - start, f"irq {label}"))
        elif name in ("softirq_entry", "softirq_exit"):
            label = re.search(r"action=(\w+)", d)[1]
            if name == "softirq_entry":
                softs[label] = t
            elif label in softs:
                start = softs.pop(label)
                out.append((start, t - start, f"softirq {label}"))
    return out


def lateness(times, i, back=64):
    """Seconds times[i] is behind the 125 us grid of the completions before it."""
    before = times[max(0, i - back):i]
    if len(before) < 8:
        return None
    ref = before[-1]
    offsets = [(t - ref + MICROFRAME / 2) % MICROFRAME - MICROFRAME / 2 for t in before]
    grid = ref + statistics.median(offsets)
    return times[i] - grid - max(1, round((ref - grid) / MICROFRAME) + 1) * MICROFRAME


def capture(evs):
    """The figures for one capture, or None if the stream was not steady."""
    fails = missed(evs)
    if not evs:
        return None
    fail = fails[0] if fails else evs[-1][0]
    good, queued = [], {}
    for t, _, name, d in evs:
        a = audio_in(d) if name in ("usb_gadget_giveback_request", "usb_ep_queue") else None
        if not a or t > fail:
            continue
        if name == "usb_gadget_giveback_request" and a[1] == 0:
            good.append((t, a[0]))
        elif name == "usb_ep_queue" and good and a[0] == good[-1][1]:
            queued.setdefault(good[-1][0], t - good[-1][0])
    # An open or a close misses packets by design; 50 ms of steady packets rules them out.
    if len(good) < 400 or good[-1][0] - good[-400][0] > 401 * MICROFRAME * 1.05:
        return None
    times = [t for t, _ in good]
    late = [x for i in range(max(8, len(times) - 2000), len(times)) if (x := lateness(times, i)) is not None]
    refills = [queued[t] for t in times[:-1] if t in queued]
    recent = [s for s in spans(evs) if fail - 1e-3 <= s[0] + s[1] and s[0] <= fail]
    return {
        "fail": fail, "found": bool(fails), "gap": fail - times[-1],
        "late": late[-1], "late_max": max(late[:-1]),
        "refill": queued.get(times[-1]),
        "refill_median": statistics.median(refills) if refills else None,
        "refill_max": max(refills) if refills else None,
        "longest": sorted(recent, key=lambda s: -s[1])[:4],
        "tail": [e for e in evs if fail - 3e-4 <= e[0] <= fail],
    }


def epoch_offset(text):
    """Wall time minus the trace clock, from clocks.txt: at the start, and its change."""
    pairs = [(float(a), float(b)) for a, b in re.findall(r"mono=(\S+) epoch=(\S+)", text)]
    if not pairs:
        raise SystemExit("clocks.txt has no readings: was the run cut short?")
    return pairs[0][1] - pairs[0][0], (pairs[-1][1] - pairs[-1][0]) - (pairs[0][1] - pairs[0][0])


def match(pi, mac, within=MATCH_S):
    """Pair each Mac time with the nearest unused Pi time. (pairs, mac only, pi only)"""
    left, pairs, alone = sorted(pi), [], []
    for m in sorted(mac):
        i = bisect.bisect(left, m)
        near = min(left[max(0, i - 1):i + 1], key=lambda p: abs(p - m), default=None)
        if near is None or abs(near - m) > within:
            alone.append(m)
        else:
            left.remove(near)
            pairs.append((near, m))
    return pairs, alone, left


def mac_empties(paths, start, end):
    out = []
    for path in paths:
        for line in Path(path).read_text().splitlines():
            r = json.loads(line)
            if r.get("event") == "empty-packet":
                t = datetime.fromisoformat(r["time"]).timestamp()
                if start <= t <= end:
                    out += [t] * int(r.get("count", 1))
    return out


def us(seconds):
    return "-" if seconds is None else f"{seconds * 1e6:.0f} us"


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("run", type=Path)
    p.add_argument("--mac", nargs="*", type=Path)
    a = p.parse_args()
    clocks = (a.run / "clocks.txt").read_text()
    offset, moved = epoch_offset(clocks)
    monos = [float(x) for x in re.findall(r"mono=(\S+)", clocks)]
    start, end = monos[0] + offset, monos[-1] + offset
    clock = lambda t: datetime.fromtimestamp(t).strftime("%H:%M:%S.%f")[:-3]
    mac = mac_empties(a.mac if a.mac is not None else sorted(LOGS.glob("drift-*.jsonl")), start, end)
    pi = [t + offset for t in missed(events((a.run / "errors.txt").read_text()))]
    pairs, mac_only, pi_only = match(pi, mac)
    minutes = (end - start) / 60
    print(f"{clock(start)} to {clock(end)} ({minutes:.1f} min; the Pi's wall clock moved {moved * 1e3:.1f} ms)")
    print(f"Mac empty packets: {len(mac)} ({len(mac) / minutes * 60 if minutes else 0:.0f}/h)   Pi missed IN packets: {len(pi)}")
    print(f"matched within {MATCH_S:.0f} s: {len(pairs)}   on the Mac only: {len(mac_only)}   on the Pi only: {len(pi_only)}")
    for label, times in (("Mac only", mac_only), ("Pi only", pi_only)):
        if times:
            print(f"  {label}: {', '.join(clock(t) for t in times[:12])}{' ...' if len(times) > 12 else ''}")
    for path in sorted(a.run.glob("capture-*.txt.gz")):
        c = capture(events(gzip.decompress(path.read_bytes()).decode(errors="replace")))
        if c is None:
            print(f"\n{path.name}: the stream was not steady before it (an open or a close?); skipped")
            continue
        print(f"\n{path.name}: {clock(c['fail'] + offset)}{'' if c['found'] else ' (no -ENODATA line; using the end of the capture)'}")
        print(f"  late {us(c['late'])} (max before {us(c['late_max'])})   refill {us(c['refill'])} "
              f"(median {us(c['refill_median'])}, max {us(c['refill_max'])})   gap {us(c['gap'])}")
        for s, length, label in c["longest"]:
            print(f"  {us(length):>8} {label}, {us(c['fail'] - s)} before")
        print("  last 300 us on CPU 0:")
        for t, task, name, d in c["tail"]:
            print(f"    {(t - c['fail']) * 1e6:7.0f}  {task:16.16} {name} {d[:90]}")


if __name__ == "__main__":
    sys.exit(main())
