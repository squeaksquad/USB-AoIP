#!/usr/bin/env python3
"""channel-zeros.py CAPTURE.pcap [--rate HZ] [--pi 169.254.92.97] [--min 4]: per channel, the runs
of zero samples in a capture of the Dante flows (2026-10-29, the rate-report soak).

diag/dante-pcap-zeros.py finds runs of zero bytes, so a hole on some channels of a
packet while its neighbours carry signal is invisible to it. This decodes each flow's
24-bit samples per channel, follows each channel across packets in capture order,
and prints every run of at least --min zero samples: direction, flow, channel in the
flow, start (Dante timestamp and capture time) and length. A run alone does not distinguish
silence in the source from a transport fault.
Standard library only; reuses the pcap reader and frame parser of dante-pcap-zeros.py.
"""
import argparse
import collections
import importlib.util
import struct
import sys
from pathlib import Path

tools = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("pz", tools / "diag/dante-pcap-zeros.py")
pz = importlib.util.module_from_spec(spec)
spec.loader.exec_module(pz)


def audio_packets(path):
    for when, frame, cut in pz.packets(path):
        parsed = pz.udp_payload(frame)
        if parsed is None or cut:
            continue
        src, dst, sport, dport, payload = parsed
        if len(payload) >= 12 and payload[0] == 2:
            yield when, (src, sport, dst, dport), struct.unpack(">II", payload[1:9]), payload[9:]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("capture")
    parser.add_argument("--pi", default="169.254.92.97")
    parser.add_argument("--min", type=int, default=4)
    parser.add_argument("--max", type=int, default=4800, help="longer runs are silence, not holes (100 ms at 48 kHz)")
    parser.add_argument("--rate", type=int, choices=pz.DANTE_RATES)
    o = parser.parse_args()

    # Keep a histogram per flow, not a timestamp per packet. Soak
    # captures can span gigabytes. Resolve second boundaries after inference.
    steps = collections.defaultdict(collections.Counter)
    last = {}
    limits = {}
    for _, key, (sec, sample), _ in audio_packets(o.capture):
        if key not in last:
            limits[key] = [(sec, sample), (sec, sample)]
        else:
            prev_sec, prev_sample = last[key]
            steps[key][sec - prev_sec, sample - prev_sample] += 1
            limits[key][1] = (sec, max(sample, limits[key][1][1]))
        last[key] = (sec, sample)
    inferred = pz.infer_rate(limits)
    if o.rate and inferred and inferred != o.rate:
        sys.exit(f"capture rate {inferred} contradicts --rate {o.rate}")
    rate = o.rate or inferred or 48000
    print(f"rate {rate}")
    state = {}
    for key in last:
        sizes = collections.Counter()
        for (seconds, samples), count in steps[key].items():
            delta = seconds * rate + samples
            if delta > 0:
                sizes[delta] += count
        if not sizes:
            sys.exit(f"cannot determine packet size for {key}")
        state[key] = {"frames": sizes.most_common(1)[0][0], "last": None, "breaks": 0}
    runs = []
    totals = collections.Counter()
    for when, key, (seconds, samples), audio in audio_packets(o.capture):
        s = state[key]
        frames = s["frames"]
        channels, remainder = divmod(len(audio), 3 * frames)
        if remainder or not channels or channels != s.setdefault("channels", channels):
            sys.exit(f"inconsistent 24-bit payload for {key} at {when:.6f}")
        stamp = seconds * rate + samples
        if s["last"] is None or stamp != s["last"] + frames:
            if s["last"] is not None:
                s["breaks"] += 1
                print(f"timestamp break {key} at {when:.6f} delta {stamp - s['last']} expected {frames}")
            s["open"] = [None] * channels
        s["last"] = stamp
        totals[key] += frames
        # Fast path: no run open and no three zero bytes anywhere, so no zero sample.
        if not any(s["open"]) and b"\0\0\0" not in audio:
            continue
        for f in range(frames):
            base = f * channels * 3
            for c in range(channels):
                b = audio[base + 3 * c: base + 3 * c + 3]
                run = s["open"][c]
                if b == b"\0\0\0":
                    if run is None:
                        sec, sample = divmod(stamp + f, rate)
                        s["open"][c] = [f"{sec}+{sample}", when, 1]
                    else:
                        run[2] += 1
                elif run is not None:
                    if o.min <= run[2] <= o.max:
                        runs.append((key, c, *run))
                    s["open"][c] = None
    for key, s in state.items():
        direction = "Pi sends" if key[0] == o.pi else "Pi receives"
        print(f"{direction} {key[0]}:{key[1]} -> {key[2]}:{key[3]}: {s['channels']} channels, "
              f"{s['frames']} frames a packet, {totals[key]} frames, {s['breaks']} timestamp breaks")
    print(f"zero runs of {o.min}..{o.max} samples ending in signal: {len(runs)}")
    for key, c, stamp, when, length in sorted(runs, key=lambda r: r[3]):
        direction = "sends" if key[0] == o.pi else "receives"
        print(f"  {when:.6f} Pi {direction} flow :{key[1] if key[0] == o.pi else key[3]} ch{c + 1} stamp {stamp} length {length}")


if __name__ == "__main__":
    main()
