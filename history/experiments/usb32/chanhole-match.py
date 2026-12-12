#!/usr/bin/env python3
"""Pair the owner's outgoing CHANHOLE lines (point=out, --chan-holes-out) with
the return's (point=back, --chan-holes) offline.

Each line is one channel's zero run: wall clock when the run ended (the
block that ended it was read), start frame in that point's own count, length.
Lines of one point whose start frames and lengths agree within --frame-tol and
whose wall clocks are within --group-ms form a group: one event on a set of
channels. Every back group is then judged against the out groups:

  matched    exactly one out group lies --min-delay-ms..--max-delay-ms before
             it with the same length (within --len-tol) and, after --map, the
             same channel set, and no other back group claims that out group
  partial    as matched, but the channel sets only overlap
  ambiguous  more than one candidate, or its candidate is claimed twice
  unmatched  no qualifying candidate in this trace, including when out tracing was off

Out groups no back group took are listed as unmatched_out (an outgoing run on
a channel the loop does not return, a run the far side filled, or a log cut).
Consecutive matched pairs have their frame spacing compared on both sides:
the counts have different origins, but the distance between two events in one
session is the same audio on both sides when the path dropped nothing.

Nothing is resolved by guesswork: ambiguous and unmatched groups are reported
as such. Usage is bounded by --max-lines.

  chanhole-match.py owner.log [--map 2:2,3:3] [--json]
"""
from __future__ import annotations

import argparse
import json
import re
import sys
from bisect import bisect_left, bisect_right

LINE = re.compile(
    r"CHANHOLE n=(\d+) wall=([0-9.]+) point=(out|back) ch=(\d+) frame=(\d+) frames=(\d+)")


def parse(lines, max_lines=2_000_000):
    events = []
    for i, line in enumerate(lines):
        if i >= max_lines:
            raise SystemExit(f"more than {max_lines} lines; raise --max-lines or cut the log")
        m = LINE.search(line)
        if m:
            events.append({"wall": float(m.group(2)), "point": m.group(3), "ch": int(m.group(4)),
                           "frame": int(m.group(5)), "frames": int(m.group(6))})
    return events


def group(events, point, frame_tol=2, group_ms=5.0):
    """One group per event on several channels of one point, in wall order."""
    groups = []
    for e in sorted((e for e in events if e["point"] == point), key=lambda e: (e["wall"], e["frame"])):
        for g in reversed(groups[-8:]):
            if (abs(e["frame"] - g["frame"]) <= frame_tol and abs(e["frames"] - g["frames"]) <= frame_tol
                    and (e["wall"] - g["wall_last"]) * 1000.0 <= group_ms and e["ch"] not in g["channels"]):
                g["channels"].add(e["ch"])
                g["wall_last"] = max(g["wall_last"], e["wall"])
                g["lengths"].append(e["frames"])
                break
        else:
            groups.append({"point": point, "wall": e["wall"], "wall_last": e["wall"], "frame": e["frame"],
                           "frames": e["frames"], "lengths": [e["frames"]], "channels": {e["ch"]}})
    for g in groups:
        g["frames"] = sorted(g["lengths"])[len(g["lengths"]) // 2]
    return groups


def parse_map(text):
    if not text:
        return {}
    out = {}
    for pair in text.split(","):
        a, b = pair.split(":")
        out[int(a)] = int(b)
    return out


def match(events, chmap=None, min_delay_ms=0.0, max_delay_ms=20.0, len_tol=2, frame_tol=2, group_ms=5.0,
          spacing_tol=4):
    chmap = chmap or {}
    outs = group(events, "out", frame_tol, group_ms)
    backs = group(events, "back", frame_tol, group_ms)
    out_walls = [g["wall"] for g in outs]
    candidates = []
    for b in backs:
        lo = bisect_left(out_walls, b["wall"] - max_delay_ms / 1000.0)
        hi = bisect_right(out_walls, b["wall"] - min_delay_ms / 1000.0)
        found = []
        for j in range(lo, hi):
            o = outs[j]
            if abs(o["frames"] - b["frames"]) > len_tol:
                continue
            mapped = {chmap.get(c, c) for c in o["channels"]}
            if mapped & b["channels"]:
                found.append((j, mapped == b["channels"]))
        candidates.append(found)
    claims = {}
    for found in candidates:
        for j, _ in found:
            claims[j] = claims.get(j, 0) + 1
    results, taken = [], set()
    for b, found in zip(backs, candidates):
        r = {"back": summary(b), "out": None, "delay_ms": None}
        if not found:
            r["verdict"] = "unmatched"
        elif len(found) > 1 or claims.get(found[0][0], 0) > 1:
            r["verdict"] = "ambiguous"
            r["candidates"] = [summary(outs[j]) for j, _ in found]
        else:
            j, exact = found[0]
            taken.add(j)
            r["verdict"] = "matched" if exact else "partial"
            r["out"] = summary(outs[j])
            r["delay_ms"] = round((b["wall"] - outs[j]["wall"]) * 1000.0, 3)
            r["frame_offset"] = b["frame"] - outs[j]["frame"]
        results.append(r)
    # Spacing between consecutive matched pairs, where neither side's count can have restarted.
    paired = [r for r in results if r["out"] is not None]
    for prev, cur in zip(paired, paired[1:]):
        d_out = cur["out"]["frame"] - prev["out"]["frame"]
        d_back = cur["back"]["frame"] - prev["back"]["frame"]
        if d_out <= 0 or d_back <= 0:
            cur["spacing"] = "restart"
        else:
            cur["spacing"] = "same" if abs(d_out - d_back) <= spacing_tol else f"differs out={d_out} back={d_back}"
    unmatched_out = [summary(o) for j, o in enumerate(outs) if j not in taken]
    return {"groups_out": len(outs), "groups_back": len(backs), "back": results, "unmatched_out": unmatched_out}


def summary(g):
    return {"wall": g["wall"], "frame": g["frame"], "frames": g["frames"], "channels": sorted(g["channels"])}


def fmt_group(g):
    chans = ",".join(str(c) for c in g["channels"])
    return f"wall={g['wall']:.6f} frame={g['frame']} frames={g['frames']} ch={chans}"


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("log", nargs="+")
    ap.add_argument("--map", default="", help="out:back channel pairs, default identity")
    ap.add_argument("--min-delay-ms", type=float, default=0.0)
    ap.add_argument("--max-delay-ms", type=float, default=20.0)
    ap.add_argument("--len-tol", type=int, default=2)
    ap.add_argument("--frame-tol", type=int, default=2)
    ap.add_argument("--group-ms", type=float, default=5.0)
    ap.add_argument("--max-lines", type=int, default=2_000_000)
    ap.add_argument("--json", action="store_true")
    a = ap.parse_args(argv)
    events = []
    for path in a.log:
        with open(path, errors="replace") as f:
            events += parse(f, a.max_lines)
    report = match(events, parse_map(a.map), a.min_delay_ms, a.max_delay_ms, a.len_tol, a.frame_tol, a.group_ms)
    if a.json:
        json.dump(report, sys.stdout, indent=1)
        print()
        return 0
    print(f"groups out={report['groups_out']} back={report['groups_back']}")
    for r in report["back"]:
        line = f"{r['verdict']:<9} back {fmt_group(r['back'])}"
        if r["out"]:
            line += f" <- out {fmt_group(r['out'])} delay_ms={r['delay_ms']} offset={r['frame_offset']}"
            if "spacing" in r:
                line += f" spacing={r['spacing']}"
        elif r.get("candidates"):
            line += f" candidates={len(r['candidates'])}"
        print(line)
    for o in report["unmatched_out"]:
        print(f"unmatched_out {fmt_group(o)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
