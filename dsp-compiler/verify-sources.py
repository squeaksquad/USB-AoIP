#!/usr/bin/env python3
"""Check the bridge's source mix (a `monitor 2` artifact's sources) file to
file, against an independent implementation of the arithmetic DspStage's
header documents.

With sources the stage has more inputs than the computer's 16: each set has
its own 16-wide programme, mixed from the sources it plays, ahead of its
fold-down and of everything else. What has to hold, and what this measures
through `usb16x16-dsp-offline` (--net-input, --source-script):

  (a) passthrough: left on its default (the computer on every set, at unity)
      a `monitor 2` artifact gives the bytes its `monitor 1` twin gives,
      whatever the Dante side carries, with no script and with a script that
      only ever asks for the default. Checked on an artifact written here with
      nothing in the way, and on the shipped 7.2.4 verification preset (bass
      management, a PEQ on every speaker, a delay, headphones) compiled both
      ways;
  (b) the layouts: each standard layout (1.0, 1.0-c, 2.0, 5.1, 7.1, 5.1.4,
      7.1.4, 9.1.4, 9.1.6), built here from the written table, alone on a set
      that plays all 16 programme slots, reaches the slots the table names at
      the gains it names;
  (c) the reference. One run moves through an exclusive switch (one source
      ramps out as another ramps in), a sum of three sources with their own
      gains, a retarget in the middle of a ramp, a headphones cue mix of its
      own, a fold-down crossfade on top of a mix, the computer's side fading
      in under a Dante source (fade_in_domain), a snap, and a return to the
      default. The reference below is written from the header's description,
      not from the C++: per (set, source) a gain accumulated by repeated
      addition, per side a fade, per sample
          P[dest] = P[dest] + ((g * f) * row_gain) * in[row_in]
      then the fold-down and the (filterless) pipeline behind it. The runner
      may fuse a multiply and an add where Python does not, so the comparison
      allows one float32 unit in the last place per sample (plus 1e-12); the
      share of samples that are identical is printed. Three block sizes must
      give the same bytes as each other;
  (d) the tail: once every set is back on the default and the ramps are over,
      the output is the no-script output byte for byte: at rest the mix is
      not there;
  (e) no click: on DC, an exclusive switch moves each output by no more than
      |new - old| / N per sample, and a fade-in by no more than level / N
      (plus one float32 ulp); nothing moves outside the ramps, and a set on
      the Dante side alone does not move during the computer's fade-in;
  (f) routing through the real pipeline: the 7.2.4 preset with a 16-wide
      Dante source added. The same signal on the computer with every set on
      the default, and on the Dante side with every set on that source (and
      something else on the computer), must give the same bytes, through bass
      management, EQ, delay, a fold-down and the headphones.

Offline: no ALSA device is opened and no service is touched. Needs the runner
(built from dsp-core) and node to compile the preset of (a) and (f). Exit
status 0 when every check passes, 1 otherwise.
"""

import argparse
import importlib.util
import json
import math
import subprocess
import sys
import tempfile
from pathlib import Path

CHANNELS = 16
NET = 32
HERE = Path(__file__).resolve().parent

# The shared file helpers live in verify-monitor.py.
_spec = importlib.util.spec_from_file_location("verify_monitor", HERE / "verify-monitor.py")
vm = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(vm)
write_f64, read_f64, float32, ulp32 = vm.write_f64, vm.read_f64, vm.float32, vm.ulp32

MONO_GAIN = 10 ** (-3.01 / 20)

# Source channel -> programme slot (L R C LFE Ls Rs Lrs Rrs Ltf Rtf Ltr Rtr Lw
# Rw Ltm Rtm), from the written table: (slot, gain) per source channel.
LAYOUTS = {
    "1.0": [[(0, MONO_GAIN), (1, MONO_GAIN)]],
    "1.0-c": [[(2, 1.0)]],
    "2.0": [[(s, 1.0)] for s in range(2)],
    "5.1": [[(s, 1.0)] for s in range(6)],
    "7.1": [[(s, 1.0)] for s in range(8)],
    "5.1.4": [[(s, 1.0)] for s in (0, 1, 2, 3, 4, 5, 8, 9, 10, 11)],
    "7.1.4": [[(s, 1.0)] for s in range(12)],
    "9.1.4": [[(s, 1.0)] for s in range(14)],
    # Pro Tools' Dolby order: Lw Rw, then Ltf Rtf, Ltm Rtm, Ltr Rtr.
    "9.1.6": [[(s, 1.0)] for s in (0, 1, 2, 3, 4, 5, 6, 7, 12, 13, 8, 9, 14, 15, 10, 11)],
}


def source(ident, domain, first, layout, level=1.0):
    """A source: its rows as (dest, stage input, gain), in channel order."""
    offset = CHANNELS if domain == "net" else 0
    rows = [(slot, offset + first + channel, gain * level)
            for channel, pairs in enumerate(LAYOUTS[layout]) for slot, gain in pairs]
    return {"id": ident, "domain": domain, "width": len(LAYOUTS[layout]), "rows": rows}


USB = {"id": "usb", "domain": "usb", "width": 16, "rows": [(c, c, 1.0) for c in range(CHANNELS)]}

# The rooms of the main run. Mains: outputs 1-12 play programme slots 1-12 at
# one half, and slots 13-16 come in on outputs 9-12 at a quarter, so every
# slot is heard; output gain 0.8. Nearfields: outputs 13-14, L and R.
# Headphones: outputs 15-16, L and R at three quarters.
ROOM_SETS = [("mains", "speakers"), ("near", "speakers"), ("phones", "headphones")]
ROOM_EXPAND = ([(k, k, 0.5, 0) for k in range(12)] + [(k, k + 4, 0.25, 0) for k in range(8, 12)] +
               [(12, 0, 1.0, 1), (13, 1, 1.0, 1), (14, 0, 0.75, 2), (15, 1, 0.75, 2)])
ROOM_OUTPUT_GAIN = [0.8] * 12 + [1.0] * 4
ROOM_OUT_SET = [0] * 12 + [1, 1, 2, 2]
R = math.sqrt(0.5)
ROOM_FOLDS = {(0, "stereo"): [(0, 0, 1.0), (1, 1, 1.0), (0, 2, R), (1, 2, R), (0, 4, R), (1, 5, R), (3, 3, 1.0)]}
ROOM_SOURCES = [
    USB,
    source("music", "usb", 8, "2.0", 0.7),
    source("desk", "net", 0, "7.1.4"),
    source("atmos", "net", 16, "9.1.6"),
    source("talk", "net", 13, "1.0"),
    source("centre", "net", 14, "1.0-c"),
    source("film", "net", 6, "5.1", 0.5),
]


def artifact_text(rate, sets, expand, output_gain, out_set, folds, sources, version=2):
    """A pipeline with nothing in the way: expand, identity assign, output gains."""
    lines = ["usb16x16-dsp 1", "preset verify-sources", f"rate {rate}", "channels 16", "internal 16",
             f"maxdelay {rate // 100}", f"expand {len(expand)}"]
    lines += [f"{dest} {src} {gain!r}" for dest, src, gain, _ in expand]
    lines += ["branch 0", "assign 16"] + [f"{k} {k} 1" for k in range(CHANNELS)]
    lines += ["output 16"] + [f"{k} 0 {output_gain[k]!r} 0" for k in range(CHANNELS)]
    lines += [f"monitor {version}"]
    if version == 2:
        lines += [f"inputs usb 16 net {NET} ext 0"]
    lines += [f"sets {len(sets)}"] + [f"set {ident} {kind}" for ident, kind in sets]
    lines += [f"outs {CHANNELS}"] + [f"out {k} speaker {out_set[k]}" for k in range(CHANNELS)]
    if version == 2:
        lines += [f"sources {len(sources)}"]
        for entry in sources:
            lines += [f"source {entry['id']} {entry['domain']} {entry['width']} {len(entry['rows'])}"]
            lines += [f"{dest} {src} {gain!r}" for dest, src, gain in entry["rows"]]
        lines += [f"offers {len(sets) * len(sources)}"]
        lines += [f"{s} {i}" for s in range(len(sets)) for i in range(len(sources))]
    lines += [f"expandsets {len(expand)}"]
    # Version 1: a headphones row reads the inputs ('-').
    lines += [str(tag) if version == 2 or sets[tag][1] == "speakers" else "-" for _, _, _, tag in expand]
    lines += [f"folds {len(folds)}"]
    for (set_index, name), rows in folds.items():
        lines += [f"fold {set_index} {name} {len(rows)}"] + [f"{d} {s} {g!r}" for d, s, g in rows]
    return "\n".join(lines + ["end"]) + "\n"


# ------------------------------------------------------------------ scripts

def gains(frame, ramp, **pairs):
    return {"frame": frame, "kind": "gains", "ramp": ramp, "pairs": pairs}


def snap(frame, **pairs):
    return {"frame": frame, "kind": "snap", "ramp": 0, "pairs": pairs}


def fade(frame, domain, ramp):
    return {"frame": frame, "kind": "fade", "ramp": ramp, "domain": domain}


def fold(frame, set_id, name):
    return {"frame": frame, "kind": "fold", "set": set_id, "name": name}


def write_scripts(work, stem, events):
    """The source script, and the monitor script for the fold events (or None)."""
    source_lines, fold_lines = [f"# verify-sources.py: {stem}"], [f"# verify-sources.py: {stem}"]
    for event in events:
        if event["kind"] == "fold":
            fold_lines.append(f"{event['frame']} fold {event['set']} {event['name']}")
            continue
        if event["kind"] == "fade":
            source_lines.append(f"{event['frame']} fade {event['domain']} ramp={event['ramp']}")
            continue
        # A pair is SET__SOURCE here; repr round-trips a double exactly.
        pairs = " ".join(f"{key.replace('__', '/')}={float(value)!r}" for key, value in event["pairs"].items())
        head = "snap" if event["kind"] == "snap" else f"ramp={event['ramp']}"
        source_lines.append(f"{event['frame']} {head} {pairs}")
    source_script = work / f"{stem}.sources"
    source_script.write_text("\n".join(source_lines) + "\n")
    monitor_script = None
    if len(fold_lines) > 1:
        monitor_script = work / f"{stem}.monitor"
        monitor_script.write_text("\n".join(fold_lines) + "\n")
    return source_script, monitor_script


def run_runner(runner, artifact, rate, usb, dest, block, net=None, source_script=None, monitor_script=None):
    command = [runner, str(artifact), "--in", str(usb), "--out", str(dest),
               "--format", "f64le", "--rate", str(rate), "--block", str(block)]
    if net is not None:
        command += ["--net-input", str(net)]
    if source_script is not None:
        command += ["--source-script", str(source_script)]
    if monitor_script is not None:
        command += ["--monitor-script", str(monitor_script)]
    done = subprocess.run(command, capture_output=True, text=True)
    if done.returncode != 0:
        raise RuntimeError(f"{' '.join(command)} exited {done.returncode}: {done.stderr.strip()}")
    return Path(dest).read_bytes()


def main_script(ramp):
    """The events of the main run; frame numbers assume a ramp of at most 480."""
    return [
        # An exclusive switch on the mains: the computer out, the 7.1.4 desk in.
        gains(1000, ramp, mains__usb=0.0, mains__desk=1.0),
        # A sum: the desk, a stereo pair from the computer and the talkback.
        gains(2000, ramp, mains__music=0.5, mains__talk=0.25),
        # 200 samples into that ramp, something else entirely.
        gains(2200, ramp, mains__desk=0.0, mains__music=0.0, mains__talk=0.0, mains__atmos=1.0),
        # The headphones' own cue mix; the nearfields move to the film.
        gains(3200, ramp, phones__usb=0.5, phones__talk=1.0, phones__centre=0.3, near__usb=0.0, near__film=1.0),
        # A fold-down on top of the mix.
        fold(3800, "mains", "stereo"),
        # The computer joins the mains at once, then its side fades in: the
        # mains (computer and atmos) and the headphones (computer, talkback
        # and centre) hear it rise; the atmos and the rest do not move.
        snap(4400, mains__usb=1.0),
        fade(4500, "usb", ramp),
        fade(5000, "net", 97),
        # A prime: everything at once.
        snap(5200, mains__usb=0.0, mains__atmos=0.0, mains__film=1.0, near__film=0.0, phones__usb=0.0,
             phones__talk=0.0, phones__centre=1.0),
        # Home: the default on every set, and the mains back on full.
        gains(6000, ramp, mains__usb=1.0, mains__film=0.0, near__usb=1.0, phones__usb=1.0, phones__centre=0.0),
        fold(6000, "mains", "full"),
    ]


# --------------------------------------------------------------- reference

def reference(rate, usb, net, frames, events, sets, expand, output_gain, folds, sources):
    """The stage as its header documents it; float32 at the boundary."""
    set_ids = [ident for ident, _ in sets]
    source_ids = [entry["id"] for entry in sources]
    domain = [0 if entry["domain"] == "usb" else 1 for entry in sources]
    pairs = [(s, i) for s in range(len(sets)) for i in range(len(sources))]
    gain = {pair: (1.0 if pair[1] == 0 else 0.0) for pair in pairs}
    target = dict(gain)
    wanted = dict(gain)                      # the script's running selection
    step = {pair: 0.0 for pair in pairs}
    remaining = {pair: 0 for pair in pairs}
    f, f_step, f_remaining = [1.0, 1.0], [0.0, 0.0], [0, 0]
    fold_ramp = max(rate // 100, 1)
    fold_step = 1.0 / fold_ramp
    current = [None] * len(sets)             # None is full
    going = [None] * len(sets)
    a = [0.0] * len(sets)
    fold_remaining = [0] * len(sets)
    pending = list(events)
    products = [0.0] * (frames * CHANNELS)

    def apply_fold(set_index, name, programme):
        if name is None:
            return list(programme)
        view = [0.0] * CHANNELS
        for dest, src, g in folds[(set_index, name)]:
            view[dest] = view[dest] + g * programme[src]
        return view

    for n in range(frames):
        while pending and pending[0]["frame"] == n:
            event = pending.pop(0)
            if event["kind"] == "fold":
                s = set_ids.index(event["set"])
                name = None if event["name"] == "full" else event["name"]
                if fold_remaining[s]:
                    raise SystemExit("the script asks for a fold during a crossfade")
                if name != current[s]:
                    going[s], fold_remaining[s], a[s] = name, fold_ramp, 0.0
                continue
            if event["kind"] == "fade":
                d = 0 if event["domain"] == "usb" else 1
                length = max(event["ramp"], 1)
                f[d], f_step[d], f_remaining[d] = 0.0, 1.0 / length, length
                continue
            for key, value in event["pairs"].items():
                set_id, source_id = key.split("__")
                wanted[(set_ids.index(set_id), source_ids.index(source_id))] = float(value)
            if event["kind"] == "snap":
                for pair in pairs:
                    gain[pair] = target[pair] = wanted[pair]
                    remaining[pair] = 0
                continue
            length = max(event["ramp"], 1)
            for pair in pairs:
                t = wanted[pair]
                if t == target[pair]:
                    continue
                target[pair] = t
                if gain[pair] == t:
                    remaining[pair] = 0
                else:
                    step[pair] = (t - gain[pair]) / length
                    remaining[pair] = length
        for d in range(2):
            if f_remaining[d] > 0:
                f[d] = f[d] + f_step[d]
                f_remaining[d] -= 1
                if f_remaining[d] == 0:
                    f[d] = 1.0
        frame_in = usb[n * CHANNELS:(n + 1) * CHANNELS] + net[n * NET:(n + 1) * NET]
        views = []
        for s in range(len(sets)):
            programme = [0.0] * CHANNELS
            for i, entry in enumerate(sources):
                pair = (s, i)
                if remaining[pair] > 0:
                    gain[pair] = gain[pair] + step[pair]
                    remaining[pair] -= 1
                    if remaining[pair] == 0:
                        gain[pair] = target[pair]
                scale = gain[pair] * f[domain[i]]
                for dest, src, row_gain in entry["rows"]:
                    programme[dest] = programme[dest] + (scale * row_gain) * frame_in[src]
            if fold_remaining[s] > 0:
                before = apply_fold(s, current[s], programme)
                after = apply_fold(s, going[s], programme)
                a[s] = a[s] + fold_step
                fold_remaining[s] -= 1
                if fold_remaining[s] == 0:
                    a[s] = 1.0
                    current[s] = going[s]
                views.append([(1.0 - a[s]) * before[c] + a[s] * after[c] for c in range(CHANNELS)])
            else:
                views.append(apply_fold(s, current[s], programme))
        internal = [0.0] * CHANNELS
        for dest, src, g, tag in expand:
            internal[dest] = internal[dest] + g * views[tag][src]
        for k in range(CHANNELS):
            products[n * CHANNELS + k] = (0.0 + 1.0 * internal[k]) * output_gain[k]
    return float32(products)


def same_value(x, y):
    return x == y and math.copysign(1.0, x) == math.copysign(1.0, y)


# ------------------------------------------------------------------ checks

def compile_preset(work, preset_json, stem, rate, sources_flag=False):
    preset = work / f"{stem}.json"
    preset.write_text(json.dumps(preset_json))
    artifact = work / f"{stem}.dsp"
    command = [str(HERE / "usb16x16-dsp-compile"), str(preset), "-o", str(work / f"{stem}.yml"),
               "--bridge", str(artifact), "--rate", str(rate)]
    if sources_flag:
        command.append("--sources")
    subprocess.run(command, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return artifact


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--runner", required=True, help="the usb16x16-dsp-offline binary")
    parser.add_argument("--rate", type=int, default=48000)
    parser.add_argument("--frames", type=int, default=7200)
    parser.add_argument("--no-compile", action="store_true",
                        help="skip the checks that need node (the compiled 7.2.4 preset)")
    parser.add_argument("--work", help="keep the files here (default: a temporary directory)")
    arguments = parser.parse_args()
    with tempfile.TemporaryDirectory() as scratch:
        work = Path(arguments.work) if arguments.work else Path(scratch)
        work.mkdir(parents=True, exist_ok=True)
        return run_checks(arguments.runner, arguments.rate, arguments.frames, work, not arguments.no_compile)


def run_checks(runner, rate, frames, work, compiled):
    failures = 0

    def report(ok, name, detail):
        nonlocal failures
        print(f"{'PASS' if ok else 'FAIL'} {name}: {detail}")
        if not ok:
            failures += 1

    ramp = max(rate // 100, 1)
    if ramp > 480:
        # The script's frame numbers leave 480 samples between events that must not overlap.
        scale = ramp / 480
    else:
        scale = 1
    events = main_script(ramp)
    if scale != 1:
        for event in events:
            event["frame"] = int(event["frame"] * scale)
        frames = int(frames * scale)
    if events[-1]["frame"] + 2 * ramp >= frames:
        raise SystemExit("--frames is shorter than the script")

    # Sines at -8 dBFS: a different frequency and phase on every input.
    usb = [0.4 * math.sin(2 * math.pi * (211.0 + 37.0 * c) * n / rate + c * 0.37)
           for n in range(frames) for c in range(CHANNELS)]
    net = [0.4 * math.sin(2 * math.pi * (173.0 + 29.0 * c) * n / rate + c * 0.61)
           for n in range(frames) for c in range(NET)]
    # The runner carries float32 at its boundary, in as well as out: what the
    # stage is handed is each sample rounded to float32, so the files (and the
    # reference's inputs) are those values.
    usb, net = list(float32(usb)), list(float32(net))
    usb_in, net_in = work / "usb.f64", work / "net.f64"
    write_f64(usb_in, usb)
    write_f64(net_in, net)

    rooms = work / "rooms.dsp"
    rooms.write_text(artifact_text(rate, ROOM_SETS, ROOM_EXPAND, ROOM_OUTPUT_GAIN, ROOM_OUT_SET, ROOM_FOLDS, ROOM_SOURCES))
    twin = work / "rooms-v1.dsp"
    twin.write_text(artifact_text(rate, ROOM_SETS, ROOM_EXPAND, ROOM_OUTPUT_GAIN, ROOM_OUT_SET, ROOM_FOLDS, [], version=1))

    # (a) passthrough, on the artifact written here.
    twin_bytes = run_runner(runner, twin, rate, usb_in, work / "twin.f64", 48)
    base_bytes = run_runner(runner, rooms, rate, usb_in, work / "base.f64", 48, net=net_in)
    default = dict(mains__usb=1.0, near__usb=1.0, phones__usb=1.0, mains__desk=0.0)
    unity_source, _ = write_scripts(work, "unity", [gains(0, ramp, **default), snap(1000, **default),
                                                    gains(1000, 1, **default), gains(3000, 0, **default)])
    unity_bytes = run_runner(runner, rooms, rate, usb_in, work / "unity.f64", 48, net=net_in, source_script=unity_source)
    quiet_bytes = run_runner(runner, rooms, rate, usb_in, work / "quiet.f64", 7)
    same = twin_bytes == base_bytes == unity_bytes == quiet_bytes
    report(same, "passthrough is the monitor 1 twin",
           f"{len(base_bytes)} bytes identical: the twin, monitor 2 with the Dante side playing, with a script "
           f"that only asks for the default, and with no Dante input at --block 7" if same else
           "the default source does not give the monitor 1 twin's bytes")
    base = read_f64(work / "base.f64")

    # (b) the layouts, each alone on a set that plays every programme slot.
    wide_sets = [("room", "speakers")]
    wide_expand = [(k, k, 1.0, 0) for k in range(CHANNELS)]
    layout_frames = 96
    dc_usb = [0.05 + 0.01 * c for n in range(layout_frames) for c in range(CHANNELS)]
    dc_net = [0.9 - 0.02 * c for n in range(layout_frames) for c in range(NET)]
    write_f64(work / "dc-usb.f64", dc_usb)
    write_f64(work / "dc-net.f64", dc_net)
    worst_layout, bad_layouts = 0.0, []
    for name, table in LAYOUTS.items():
        first = 0 if len(table) > 12 else 5
        entry = source("pick", "net", first, name)
        path = work / f"layout-{name}.dsp"
        path.write_text(artifact_text(rate, wide_sets, wide_expand, [1.0] * CHANNELS, [0] * CHANNELS, {}, [USB, entry]))
        script, _ = write_scripts(work, f"layout-{name}", [snap(0, room__usb=0.0, room__pick=1.0)])
        run_runner(runner, path, rate, work / "dc-usb.f64", work / f"layout-{name}.f64", 48,
                   net=work / "dc-net.f64", source_script=script)
        got = read_f64(work / f"layout-{name}.f64")
        want = [0.0] * CHANNELS
        for channel, pairs in enumerate(table):
            for slot, slot_gain in pairs:
                want[slot] += slot_gain * float32([dc_net[first + channel]])[0]
        want = float32(want)
        for n in (0, layout_frames - 1):
            for slot in range(CHANNELS):
                error = abs(got[n * CHANNELS + slot] - want[slot])
                worst_layout = max(worst_layout, error)
                if error > ulp32(want[slot]) and name not in bad_layouts:
                    bad_layouts.append(name)
    report(not bad_layouts, "layouts",
           f"{', '.join(LAYOUTS)}: every source channel on the slots its table names (worst error {worst_layout:.3e})"
           if not bad_layouts else f"wrong slots or gains for {', '.join(bad_layouts)}")

    # (c) the reference, at three block sizes.
    source_script, monitor_script = write_scripts(work, "main", events)
    expected = reference(rate, usb, net, frames, events, ROOM_SETS, ROOM_EXPAND, ROOM_OUTPUT_GAIN, ROOM_FOLDS, ROOM_SOURCES)
    runs = {}
    for block in (48, 7, 64):
        runs[block] = run_runner(runner, rooms, rate, usb_in, work / f"main-{block}.f64", block, net=net_in,
                                 source_script=source_script, monitor_script=monitor_script)
    got = read_f64(work / "main-48.f64")
    identical, worst_share, worst_at = 0, 0.0, (0, 0)
    for i in range(min(len(got), len(expected))):
        if same_value(got[i], expected[i]):
            identical += 1
            continue
        share = abs(got[i] - expected[i]) / (ulp32(expected[i]) + 1e-12)
        if share > worst_share:
            worst_share, worst_at = share, (i // CHANNELS, i % CHANNELS + 1)
    matched = len(got) == len(expected) and worst_share <= 1.0
    report(matched, "reference (sine)",
           f"{identical} of {len(expected)} samples identical to the reference, the rest within one float32 ulp "
           f"(worst {worst_share:.3f} of the bound at frame {worst_at[0]} output {worst_at[1]})" if matched else
           f"frame {worst_at[0]} output {worst_at[1]} is {worst_share:.3f} of the bound from the reference "
           f"({len(got)} samples for {len(expected)})")
    blocks_same = runs[48] == runs[7] == runs[64]
    report(blocks_same, "block size", "--block 48, 7 and 64 give the same bytes" if blocks_same else
           "the output depends on the block size")
    moved = sum(1 for i in range(len(got)) if not same_value(got[i], base[i]))
    report(moved > len(got) // 4, "the script is heard",
           f"{moved} of {len(got)} samples differ from the default's" if moved > len(got) // 4 else
           "the script hardly changes the output: the check proves nothing")

    # (d) the tail: home again, the mix is not there.
    home = events[-1]["frame"] + ramp
    tail_same = all(same_value(got[i], base[i]) for i in range(home * CHANNELS, frames * CHANNELS))
    report(tail_same, "at rest after the return",
           f"frames {home}-{frames - 1} are the no-script output byte for byte" if tail_same else
           f"frames {home}-{frames - 1} differ from the no-script output")

    # (e) no click, on DC.
    click_frames = 2600
    write_f64(work / "click-usb.f64", [0.9 - 0.03 * c for n in range(click_frames) for c in range(CHANNELS)])
    write_f64(work / "click-net.f64", [-0.6 + 0.035 * c for n in range(click_frames) for c in range(NET)])
    switch_at, fade_at = 500, 1500
    click_events = [gains(switch_at, ramp, mains__usb=0.0, mains__desk=1.0, phones__usb=0.0, phones__talk=1.0),
                    fade(fade_at, "usb", ramp)]
    click_source, _ = write_scripts(work, "click", click_events)
    run_runner(runner, rooms, rate, work / "click-usb.f64", work / "click.f64", 48, net=work / "click-net.f64",
               source_script=click_source)
    dc = read_f64(work / "click.f64")
    worst_share, worst_at, largest, still = 0.0, (0, 0), 0.0, True
    for k in range(CHANNELS):
        column = [dc[n * CHANNELS + k] for n in range(click_frames)]
        before, after = column[switch_at - 1], column[switch_at + ramp]
        for n in range(1, click_frames):
            step = abs(column[n] - column[n - 1])
            slack = ulp32(max(abs(column[n]), abs(column[n - 1])))
            if switch_at <= n < switch_at + ramp:
                allowed = abs(after - before) / ramp + slack
            elif fade_at < n < fade_at + ramp:
                # Only the sets on the computer rise; the first sample is the drop to silence, by design.
                allowed = abs(after) / ramp + slack if ROOM_OUT_SET[k] == 1 else 0.0
            elif n == fade_at:
                allowed = abs(after) + slack if ROOM_OUT_SET[k] == 1 else 0.0
            else:
                allowed = 0.0
            if n != fade_at:
                largest = max(largest, step)
            if allowed == 0.0:
                still = still and step == 0.0
            elif step / allowed > worst_share:
                worst_share, worst_at = step / allowed, (n, k + 1)
    clicks_ok = worst_share <= 1.0 and still and worst_share > 0.5
    report(clicks_ok, "no click (DC)",
           f"largest step {largest:.4e}; worst share of its bound {worst_share:.6f} at frame {worst_at[0]} output "
           f"{worst_at[1]}; nothing moves outside the ramps, and the mains and headphones (on Dante) do not move "
           f"during the computer's fade-in" if clicks_ok else
           f"frame {worst_at[0]} output {worst_at[1]} is {worst_share:.6f} of its bound; "
           f"{'still' if still else 'something moved'} outside the ramps")

    # (a) and (f) on the compiled 7.2.4 preset.
    if compiled:
        preset = json.loads(subprocess.run(["node", str(HERE / "verify-presets.mjs"), "fold"],
                                           check=True, capture_output=True, text=True).stdout)
        plain = compile_preset(work, preset, "fold-v1", rate)
        forced = compile_preset(work, preset, "fold-v2", rate, sources_flag=True)
        with_desk = dict(preset)
        with_desk["sources"] = preset["sources"] + [{
            "id": "desk", "label": "Desk", "from": "dante", "first": 0, "width": 16, "layout": "16",
            "map": None, "levelDb": 0, "offered": None, "strip": None}]
        desk = compile_preset(work, with_desk, "fold-desk", rate)
        versions = [next(line for line in path.read_text().splitlines() if line.startswith("monitor "))
                    for path in (plain, forced, desk)]
        folds_script = work / "fold.monitor"
        folds_script.write_text("2000 fold speakers stereo\n4000 fold speakers 5.1\n")
        v1 = run_runner(runner, plain, rate, usb_in, work / "fold-v1.f64", 48, monitor_script=folds_script)
        v2 = run_runner(runner, forced, rate, usb_in, work / "fold-v2.f64", 48, net=net_in, monitor_script=folds_script)
        ok = versions == ["monitor 1", "monitor 2", "monitor 2"] and v1 == v2
        report(ok, "passthrough (compiled 7.2.4)",
               f"{len(v2)} bytes: compiled with --sources it plays what it plays without, fold-downs included"
               if ok else f"sections {versions}; the outputs {'match' if v1 == v2 else 'differ'}")
        # The Dante side is 16 wide in this preset: the computer's signal moved onto it.
        desk_net = work / "desk-net.f64"
        desk_net.write_bytes(usb_in.read_bytes())
        other_usb = work / "desk-usb.f64"
        write_f64(other_usb, net[:frames * NET:2][:frames * CHANNELS])
        on_desk, _ = write_scripts(work, "desk", [snap(0, speakers__usb=0.0, speakers__desk=1.0,
                                                       phones__usb=0.0, phones__desk=1.0)])
        via_usb = run_runner(runner, desk, rate, usb_in, work / "desk-usb-out.f64", 48, monitor_script=folds_script)
        via_net = run_runner(runner, desk, rate, other_usb, work / "desk-net-out.f64", 48, net=desk_net,
                             source_script=on_desk, monitor_script=folds_script)
        report(via_usb == via_net == v1, "a Dante source through the real pipeline",
               f"{len(via_net)} bytes: the signal on Dante with every set on that source is the signal on the "
               f"computer with every set on the default" if via_usb == via_net == v1 else
               "the Dante source does not play what the computer's plays")
    else:
        print("note: --no-compile: the compiled-preset checks were skipped")

    print(f"verify-sources: {'all passed' if failures == 0 else f'{failures} FAILED'} "
          f"({frames} frames at {rate} Hz, ramp {ramp})")
    return 0 if failures == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
