#!/usr/bin/env python3
"""out-trace.py: read /proc/usb_aoip_out_trace (uac2-out-trace-6.18.34.patch).

Reads both formats: v1 (the trace patch alone) and v2 (with
uac2-out-span-6.18.34.patch on top, which appends a `span` column).

Usage: out-trace.py TRACE.tsv [--owner-log OWNER.log] [--json] [--list N]
                    [--maxpacket B] [--frame-mod M] [--window S]

TRACE.tsv is the proc file as read (OUT-TRACE.md has the format). Prints:
  - the header and how the read ended (complete, or truncated by a new start);
  - status, requeue and flag counts and the distribution of `actual`;
  - frame gaps: consecutive completions whose req->frame_number differs by
    other than the service interval (modulo the frame counter's wrap);
  - time gaps: completions more than 1.5 service intervals apart on the
    monotonic clock;
  - the full-transaction hypothesis: a packet whose last transaction is a
    full one (actual > 0 and actual % maxpacket == 0). H1: every frame gap
    immediately follows such a packet. H2: every such packet is followed by
    a frame gap. Each is reported as HOLDS or FAILS with counterexamples;
  - with --owner-log, the owner's FLOWTRACE lines within --window seconds of
    each gap, matched on the wall clock (the trace's start anchor);
  - v2 only, the span (a lower bound on the bytes the UDC wrote into the
    request, whatever `actual` says): its distribution on expired (-ENODATA)
    completions, span against actual on successful ones, and the spans of
    each expired run.

Completions taken during teardown (ep_disabled, shutdown) or after the stop
are counted but left out of the gap analysis. Exit status 0, or 2 on a file
that is not a trace.
"""
import argparse
import json
import re
import sys

FLAGS = {
    0x01: "ep_disabled", 0x02: "shutdown", 0x04: "no_substream",
    0x08: "not_running", 0x10: "copied", 0x20: "period", 0x40: "requeued",
}
COLUMNS = ["gen", "idx", "mono_ns", "frame", "length", "actual", "status",
           "qret", "req", "hw_ptr", "flags"]
COLUMNS_V2 = COLUMNS + ["span"]
VERSIONS = {"v1": COLUMNS, "v2": COLUMNS_V2}
ENODATA = -61
TEARDOWN = 0x01 | 0x02


class NotATrace(Exception):
    pass


def parse(text):
    """Header dict, list of entry dicts, trailer dict."""
    header, entries, trailer = {}, [], None
    lines = text.splitlines()
    first = lines[0].split() if lines else []
    if first[:2] != ["#", "usb_aoip_out_trace"] or len(first) < 3 \
            or first[2] not in VERSIONS:
        raise NotATrace("first line is not '# usb_aoip_out_trace v1' or v2")
    header["version"] = first[2]
    columns = VERSIONS[first[2]]
    for line in lines[1:]:
        if not line:
            continue
        if line.startswith("# end "):
            kind = line.split()[2]
            trailer = {"kind": kind}
            trailer.update(dict(kv.split("=", 1) for kv in line.split()[3:]))
            continue
        if line.startswith("# flags:"):
            continue
        if line.startswith("# span "):
            header["span"] = dict(kv.split("=", 1) for kv in line.split()[2:]
                                  if "=" in kv)
            continue
        if line.startswith("#"):
            for kv in line[1:].split():
                if "=" in kv:
                    k, v = kv.split("=", 1)
                    header[k] = int(v)
            continue
        if line.startswith("gen\t"):
            if line.split("\t") != columns:
                raise NotATrace("unexpected columns: %s" % line)
            continue
        f = line.split("\t")
        if len(f) != len(columns):
            raise NotATrace("bad row: %r" % line)
        e = {k: int(v, 0) for k, v in zip(columns, f)}
        entries.append(e)
    if "gen" not in header:
        raise NotATrace("no gen= header line")
    return header, entries, trailer


def flag_names(v):
    return [n for b, n in FLAGS.items() if v & b]


def frame_modulus(header, entries, override):
    if override:
        return override
    # dwc2 numbers microframes in 14 bits at high speed; frames in 11 below
    top = max((e["frame"] for e in entries), default=0)
    return 16384 if top >= 2048 or header.get("speed", 3) >= 3 else 2048


def interval_units(header):
    """Expected frame_number step per completion, and its length in ns."""
    b = header.get("binterval", 1) or 1
    if header.get("speed", 3) >= 3:  # high speed and above: microframes
        step = 1 << (b - 1)
        return step, step * 125000
    return 1 << (b - 1), (1 << (b - 1)) * 1000000


def wall(header, mono_ns):
    return (header["start_real_ns"] + (mono_ns - header["start_mono_ns"])) / 1e9


def read_owner(path):
    out = []
    pat = re.compile(r"\bwall=([0-9.]+)")
    with open(path, errors="replace") as fh:
        for line in fh:
            if "FLOWTRACE" not in line:
                continue
            m = pat.search(line)
            if m:
                out.append((float(m.group(1)), line.rstrip("\n")))
    return out


def span_summary(live):
    """v2: spans of live completions; -1 (not measured) kept apart."""
    s = {"measured": 0, "unmeasured": 0, "expired": {}, "expired_unmeasured": 0,
         "ok_equal": 0, "ok_over": {}, "ok_under": {}, "ok_unmeasured": 0,
         "other": {}}
    for e in live:
        sp = e["span"]
        if sp < 0:
            s["unmeasured"] += 1
            if e["status"] == ENODATA:
                s["expired_unmeasured"] += 1
            elif e["status"] == 0:
                s["ok_unmeasured"] += 1
            continue
        s["measured"] += 1
        if e["status"] == ENODATA:
            s["expired"][sp] = s["expired"].get(sp, 0) + 1
        elif e["status"] == 0:
            if sp == e["actual"]:
                s["ok_equal"] += 1
            else:
                key = "ok_over" if sp > e["actual"] else "ok_under"
                d = (e["actual"], sp)
                s[key][d] = s[key].get(d, 0) + 1
        else:
            d = (e["status"], sp)
            s["other"][d] = s["other"].get(d, 0) + 1
    s["expired_written"] = sum(n for sp, n in s["expired"].items() if sp > 0)
    return s


def analyse(header, entries, trailer, maxpacket=None, frame_mod=None,
            owner=None, window=0.05, listn=20):
    r = {"header": header, "trailer": trailer, "entries": len(entries)}
    mp = maxpacket or header.get("maxpacket") or 0
    framesize = header.get("ssize", 0) * header.get("channels", 0)
    step, period_ns = interval_units(header)
    mod = frame_modulus(header, entries, frame_mod)
    r.update(maxpacket=mp, framesize=framesize, step=step, period_ns=period_ns,
             frame_mod=mod)

    stop = header.get("stop_mono_ns") or 0
    live = [e for e in entries
            if not (e["flags"] & TEARDOWN) and not (stop and e["mono_ns"] >= stop)]
    r["live"] = len(live)
    r["teardown_or_after_stop"] = len(entries) - len(live)

    status, qret, flags, actual = {}, {}, {}, {}
    for e in entries:
        status[e["status"]] = status.get(e["status"], 0) + 1
        if e["flags"] & 0x40:
            qret[e["qret"]] = qret.get(e["qret"], 0) + 1
        for n in flag_names(e["flags"]):
            flags[n] = flags.get(n, 0) + 1
    for e in live:
        actual[e["actual"]] = actual.get(e["actual"], 0) + 1
    r["status"] = status
    r["qret"] = qret
    r["flags"] = flags
    r["actual"] = actual
    if live:
        r["duration_s"] = (live[-1]["mono_ns"] - live[0]["mono_ns"]) / 1e9

    def full(e):
        return mp > 0 and e["actual"] > 0 and e["actual"] % mp == 0

    frames_ok = any(e["frame"] for e in live)
    r["frame_number_populated"] = frames_ok
    # dwc2 returns expired requests with a valid target number and -ENODATA.
    # Keep the initial synchronization separate from losses within the audio.
    expired = []
    for i, e in enumerate(live):
        if e["status"] != -61:
            continue
        if not i or live[i-1]["status"] != -61 or e["idx"] != live[i-1]["idx"] + 1:
            expired.append(dict(idx=e["idx"], frame=e["frame"], count=0,
                                wall=wall(header, e["mono_ns"]),
                                prev_actual=live[i-1]["actual"] if i else None,
                                spans=[]))
        expired[-1]["count"] += 1
        if "span" in e:
            expired[-1]["spans"].append(e["span"])
    r["expired_runs"] = expired
    r["span"] = span_summary(live) if header.get("version") == "v2" else None
    fgaps, tgaps = [], []
    for a, b in zip(live, live[1:]):
        d = (b["frame"] - a["frame"]) % mod
        dt = b["mono_ns"] - a["mono_ns"]
        info = {"idx": b["idx"], "prev_idx": a["idx"], "mono_ns": b["mono_ns"],
                "wall": wall(header, b["mono_ns"]), "frame": b["frame"],
                "prev_frame": a["frame"], "delta": d, "dt_us": dt / 1e3,
                "prev_actual": a["actual"], "prev_full": full(a),
                "actual": b["actual"], "status": b["status"]}
        if frames_ok and d != step:
            info["missing"] = (d - step) // step if d > step else None
            fgaps.append(info)
        if dt > 1.5 * period_ns:
            info = dict(info, missing_by_time=round(dt / period_ns) - 1)
            tgaps.append(info)
    r["frame_gaps"] = fgaps
    r["time_gaps"] = tgaps
    r["frames_missing"] = sum(g["missing"] or 0 for g in fgaps)
    r["frames_missing_by_time"] = sum(g["missing_by_time"] for g in tgaps)

    # full-transaction hypothesis, over consecutive live pairs
    pairs = list(zip(live, live[1:]))
    gap_after = {(a["idx"]) for a, b in pairs
                 if frames_ok and (b["frame"] - a["frame"]) % mod != step}
    n_full = [a for a, _ in pairs if full(a)]
    n_part = [a for a, _ in pairs if not full(a)]
    t = {
        "full_packets": len(n_full),
        "full_then_gap": sum(1 for a in n_full if a["idx"] in gap_after),
        "other_packets": len(n_part),
        "other_then_gap": sum(1 for a in n_part if a["idx"] in gap_after),
    }
    h1_bad = [g for g in fgaps if not g["prev_full"]]
    h2_bad = [a["idx"] for a in n_full if a["idx"] not in gap_after]
    t["H1_every_gap_after_full"] = ("n/a" if not fgaps or not frames_ok
                                    else "HOLDS" if not h1_bad else "FAILS")
    t["H2_every_full_then_gap"] = ("n/a" if not n_full or not frames_ok
                                   else "HOLDS" if not h2_bad else "FAILS")
    t["H1_counterexamples"] = h1_bad[:listn]
    t["H2_counterexamples_idx"] = h2_bad[:listn]
    r["hypothesis"] = t

    if owner is not None:
        for g in fgaps + tgaps + expired:
            g["owner"] = [line for w, line in owner if abs(w - g["wall"]) <= window]
    return r


def report(r, listn):
    h = r["header"]
    p = print
    p("gen %d: %d entries held (cap %d), %d completions in all, %d errors, %d requeue errors"
      % (h["gen"], h.get("count", 0), h.get("cap", 0), h.get("total", 0),
         h.get("errors", 0), h.get("qerrors", 0)))
    tr = r["trailer"]
    if tr is None:
        p("READ: no trailer, the read was cut short")
    elif tr["kind"] != "complete":
        p("READ: TRUNCATED, a new start (gen %s) reset the trace during the read" % tr.get("reset_by_gen"))
    if h.get("total", 0) > h.get("count", 0):
        p("(%d completions past the cap are counted, not held)" % (h["total"] - h["count"]))
    p("endpoint: srate %s maxpacket %s mult %s req_bytes %s req_number %s binterval %s speed %s; "
      "%s ch x %s B = %d B/frame"
      % (h.get("srate"), h.get("maxpacket"), h.get("mult"), h.get("req_bytes"),
         h.get("req_number"), h.get("binterval"), h.get("speed"),
         h.get("channels"), h.get("ssize"), r["framesize"]))
    p("start wall %.6f, stop %s" % (h["start_real_ns"] / 1e9,
      "%.6f" % wall(h, h["stop_mono_ns"]) if h.get("stop_mono_ns") else "not stopped"))
    p("live completions %d over %.3f s; teardown or after stop %d"
      % (r["live"], r.get("duration_s", 0.0), r["teardown_or_after_stop"]))
    p("status: %s" % ", ".join("%d x%d" % kv for kv in sorted(r["status"].items())))
    p("qret: %s" % ", ".join("%d x%d" % kv for kv in sorted(r["qret"].items())))
    p("flags: %s" % ", ".join("%s %d" % kv for kv in sorted(r["flags"].items())))
    fs = r["framesize"]
    p("actual (live): %s" % ", ".join(
        "%d%s x%d" % (a, "(%gf)" % (a / fs) if fs else "", n)
        for a, n in sorted(r["actual"].items())))
    sp = r["span"]
    if sp is not None:
        hs = h.get("span", {})
        p("span (v2, lower bound on bytes written; marker %s, lengths %s): "
          "measured %d, not measured %d; generation counters measured %s unarmed %s "
          "expired %s expired_written %s"
          % (hs.get("marker_bytes"), hs.get("lengths"), sp["measured"],
             sp["unmeasured"], hs.get("measured"), hs.get("unarmed"),
             hs.get("expired"), hs.get("expired_written")))
        p("  expired (-61) spans: %s; %d written, %d not measured"
          % (", ".join("%d x%d" % kv for kv in sorted(sp["expired"].items())) or "none",
             sp["expired_written"], sp["expired_unmeasured"]))
        p("  success: span == actual %d, span > actual %d, span < actual %d, not measured %d"
          % (sp["ok_equal"], sum(sp["ok_over"].values()),
             sum(sp["ok_under"].values()), sp["ok_unmeasured"]))
        for name, key in (("span > actual", "ok_over"), ("span < actual", "ok_under")):
            if sp[key]:
                p("    %s (actual->span): %s" % (name, ", ".join(
                    "%d->%d x%d" % (a, b, n) for (a, b), n in sorted(sp[key].items()))))
        if sp["other"]:
            p("  other status (status->span): %s" % ", ".join(
                "%d->%d x%d" % (a, b, n) for (a, b), n in sorted(sp["other"].items())))
    p("live -ENODATA runs: %d" % len(r["expired_runs"]))
    for g in r["expired_runs"][:listn]:
        p("  idx %d wall %.6f target %d count %d previous bytes %s%s"
          % (g["idx"], g["wall"], g["frame"], g["count"], g["prev_actual"],
             " spans %s" % " ".join(map(str, g["spans"])) if sp is not None else ""))
        for line in g.get("owner", []):
            p("    owner: %s" % line)
    if not r["frame_number_populated"]:
        p("frame_number: always 0, the UDC does not fill it; frame analysis skipped")
    p("frame gaps (delta != %d mod %d): %d, %d service intervals missing"
      % (r["step"], r["frame_mod"], len(r["frame_gaps"]), r["frames_missing"]))
    for g in r["frame_gaps"][:listn]:
        p("  idx %d wall %.6f frame %d->%d delta %d dt %.1f us prev actual %d%s, actual %d status %d"
          % (g["idx"], g["wall"], g["prev_frame"], g["frame"], g["delta"], g["dt_us"],
             g["prev_actual"], " FULL" if g["prev_full"] else "", g["actual"], g["status"]))
        for line in g.get("owner", []):
            p("    owner: %s" % line)
    p("time gaps (> 1.5 x %.0f us): %d, about %d intervals"
      % (r["period_ns"] / 1e3, len(r["time_gaps"]), r["frames_missing_by_time"]))
    for g in r["time_gaps"][:listn]:
        p("  idx %d wall %.6f dt %.1f us frame delta %d" % (g["idx"], g["wall"], g["dt_us"], g["delta"]))
        for line in g.get("owner", []):
            p("    owner: %s" % line)
    t = r["hypothesis"]
    p("full-transaction (actual %% %d == 0): %d packets, %d followed by a frame gap; "
      "others %d, %d followed by a gap"
      % (r["maxpacket"], t["full_packets"], t["full_then_gap"],
         t["other_packets"], t["other_then_gap"]))
    p("  H1 every gap follows a full packet: %s" % t["H1_every_gap_after_full"])
    for g in t["H1_counterexamples"]:
        p("    counterexample idx %d (prev actual %d)" % (g["idx"], g["prev_actual"]))
    p("  H2 every full packet is followed by a gap: %s" % t["H2_every_full_then_gap"])
    if t["H2_counterexamples_idx"]:
        p("    counterexamples idx %s" % " ".join(map(str, t["H2_counterexamples_idx"])))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("trace")
    ap.add_argument("--owner-log")
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--list", type=int, default=20)
    ap.add_argument("--maxpacket", type=int)
    ap.add_argument("--frame-mod", type=int)
    ap.add_argument("--window", type=float, default=0.05)
    a = ap.parse_args(argv)
    try:
        with open(a.trace) as fh:
            header, entries, trailer = parse(fh.read())
    except NotATrace as exc:
        print("not a trace: %s" % exc, file=sys.stderr)
        return 2
    owner = read_owner(a.owner_log) if a.owner_log else None
    r = analyse(header, entries, trailer, a.maxpacket, a.frame_mod, owner,
                a.window, a.list)
    if a.json:
        if r["span"]:
            for k in ("ok_over", "ok_under", "other"):
                r["span"][k] = {"%d->%d" % kv: n for kv, n in r["span"][k].items()}
        json.dump(r, sys.stdout, indent=1, sort_keys=True)
        print()
    else:
        report(r, a.list)
    return 0


if __name__ == "__main__":
    sys.exit(main())
