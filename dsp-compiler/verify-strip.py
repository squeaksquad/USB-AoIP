#!/usr/bin/env python3
"""Independent Python reference verification for StripBank (Phase B, Milestone B1).

Drives `usb16x16-strip-verify` on raw double-precision (`f64le`) multi-channel
audio and compares every sample against an independent Python implementation of
the exact mathematical specification in `dsp-core/include/usb16x16/input_strip.hpp`.

Checks:
  1. Hard bypass (settled bypassed -> exact byte-for-byte `cmp` with input).
  2. Gate (peak detector, hold timer, attack/release smoothing, range floor).
  3. Expander (RMS detector, linked across 6 channels, ratio & range floor).
  4. Hard-knee and soft-knee compressor (peak & RMS, linked across 12/16 ch,
     attack/release, makeup gain).
  5. 4-band Biquad EQ (HPF + bell + lowShelf + highShelf) + live band enable
     history seeding.
  6. Full multi-channel strip chain (Gate -> 4-band EQ -> Comp) on 12ch (7.1.4)
     at 48 kHz (K=8) and 16ch (9.1.6) at 96 kHz (K=16), including live bypass
     toggle out -> settled hard bypass -> re-engage, with GR log verification.
  7. Block-size independence: exact byte-for-byte `cmp` across blocks 1, 7, 48, 96.

Requires max sample error <= 1e-9 (typically ~1e-14). Exit 0 on pass, 1 on fail.
"""

import argparse
import copy
import math
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

DETECT_FLOOR = 1e-12
RMS_TAU = 0.010
DB_TO_LN = math.log(10.0) / 20.0
TOL = 1e-9


def biquad_bell(freq, gain_db, q, rate):
    A = 10.0 ** (gain_db / 40.0)
    w = 2.0 * math.pi * freq / rate
    c = math.cos(w)
    alpha = math.sin(w) / (2.0 * q)
    a0 = 1.0 + alpha / A
    return ((1.0 + alpha * A) / a0, (-2.0 * c) / a0, (1.0 - alpha * A) / a0,
            (-2.0 * c) / a0, (1.0 - alpha / A) / a0)


def biquad_lowshelf(freq, gain_db, q, rate):
    A = 10.0 ** (gain_db / 40.0)
    w = 2.0 * math.pi * freq / rate
    c = math.cos(w)
    alpha = math.sin(w) / (2.0 * q)
    t = 2.0 * math.sqrt(A) * alpha
    a0 = (A + 1.0) + (A - 1.0) * c + t
    return (A * ((A + 1.0) - (A - 1.0) * c + t) / a0,
            2.0 * A * ((A - 1.0) - (A + 1.0) * c) / a0,
            A * ((A + 1.0) - (A - 1.0) * c - t) / a0,
            -2.0 * ((A - 1.0) + (A + 1.0) * c) / a0,
            ((A + 1.0) + (A - 1.0) * c - t) / a0)


def biquad_highshelf(freq, gain_db, q, rate):
    A = 10.0 ** (gain_db / 40.0)
    w = 2.0 * math.pi * freq / rate
    c = math.cos(w)
    alpha = math.sin(w) / (2.0 * q)
    t = 2.0 * math.sqrt(A) * alpha
    a0 = (A + 1.0) - (A - 1.0) * c + t
    return (A * ((A + 1.0) + (A - 1.0) * c + t) / a0,
            -2.0 * A * ((A - 1.0) + (A + 1.0) * c) / a0,
            A * ((A + 1.0) + (A - 1.0) * c - t) / a0,
            2.0 * ((A - 1.0) - (A + 1.0) * c) / a0,
            ((A + 1.0) - (A - 1.0) * c - t) / a0)


def biquad_hpf(freq, q, rate):
    w = 2.0 * math.pi * freq / rate
    c = math.cos(w)
    alpha = math.sin(w) / (2.0 * q)
    a0 = 1.0 + alpha
    return (((1.0 + c) * 0.5) / a0, (-(1.0 + c)) / a0, ((1.0 + c) * 0.5) / a0,
            (-2.0 * c) / a0, (1.0 - alpha) / a0)


UNITY = (1.0, 0.0, 0.0, 0.0, 0.0)


def default_params():
    return {
        "bypass": False,
        "gate": {
            "enabled": False, "mode": "expander", "detector": "peak",
            "threshold_db": -40.0, "ratio": 4.0, "range_db": 40.0,
            "attack_ms": 1.0, "hold_ms": 50.0, "release_ms": 150.0,
        },
        "eq": {
            "enabled": False,
            "bands": [UNITY, UNITY, UNITY, UNITY],
        },
        "comp": {
            "enabled": False, "detector": "peak",
            "threshold_db": -18.0, "ratio": 4.0, "knee_db": 6.0,
            "attack_ms": 10.0, "release_ms": 100.0, "makeup_db": 0.0,
        },
    }


def is_unity(s):
    return s == UNITY


def ref_strip_process(samples, width, rate, initial, events, block_size):
    """Independent Python implementation of the input_strip.hpp specification."""
    K = 8 if rate <= 48000 else 16
    N_bypass = max(1, rate // 100)
    dt = K / float(rate)
    rms_alpha = 1.0 - math.exp(-1.0 / (RMS_TAU * rate))

    def compile_p(p):
        g = p["gate"]
        c = p["comp"]
        return {
            "raw": p,
            "gate_alpha_atk": 1.0 - math.exp(-dt / max(g["attack_ms"] * 1e-3, 1e-6)),
            "gate_alpha_rel": 1.0 - math.exp(-dt / max(g["release_ms"] * 1e-3, 1e-6)),
            "gate_hold_samples": int(round(g["hold_ms"] * rate / 1000.0)),
            "eq_unity": [not p["eq"]["enabled"] or is_unity(b) for b in p["eq"]["bands"]],
            "comp_alpha_atk": 1.0 - math.exp(-dt / max(c["attack_ms"] * 1e-3, 1e-6)),
            "comp_alpha_rel": 1.0 - math.exp(-dt / max(c["release_ms"] * 1e-3, 1e-6)),
            "comp_slope": 1.0 - 1.0 / c["ratio"],
            "comp_makeup_lin": 1.0 if c["makeup_db"] == 0.0 else math.exp(c["makeup_db"] * DB_TO_LN),
        }

    cp = compile_p(initial)
    st = {}

    def reset_dsp():
        st["ctrl_pos"] = 0
        st["gate_sub_peak"] = 0.0
        st["gate_ms"] = [0.0] * width
        st["gate_env_db"] = 0.0
        st["gate_hold_rem"] = 0
        st["gate_g_cur"] = 1.0
        st["gate_g_target"] = 1.0
        st["gate_g_step"] = 0.0
        st["prev_unity"] = list(cp["eq_unity"])
        st["eq_in"] = [[0.0, 0.0] for _ in range(width)]
        st["eq_st"] = [[[0.0, 0.0, 0.0, 0.0] for _ in range(width)] for _ in range(4)]
        st["comp_sub_peak"] = 0.0
        st["comp_ms"] = [0.0] * width
        st["comp_env_db"] = 0.0
        rest = cp["comp_makeup_lin"] if cp["raw"]["comp"]["enabled"] else 1.0
        st["comp_g_cur"] = rest
        st["comp_g_target"] = rest
        st["comp_g_step"] = 0.0

    st["last_bypass"] = cp["raw"]["bypass"]
    st["wet"] = 0.0 if cp["raw"]["bypass"] else 1.0
    st["wet_target"] = st["wet"]
    st["wet_step"] = 0.0
    st["wet_rem"] = 0
    reset_dsp()

    def apply_event(new_p):
        nonlocal cp
        cp = compile_p(new_p)
        if cp["raw"]["bypass"] != st["last_bypass"]:
            was_settled = (st["wet"] == 0.0 and st["wet_rem"] == 0)
            st["last_bypass"] = cp["raw"]["bypass"]
            if (not cp["raw"]["bypass"]) and was_settled:
                reset_dsp()
            st["wet_target"] = 0.0 if cp["raw"]["bypass"] else 1.0
            if st["wet"] == st["wet_target"]:
                st["wet_rem"] = 0
                st["wet_step"] = 0.0
            else:
                st["wet_rem"] = N_bypass
                st["wet_step"] = (st["wet_target"] - st["wet"]) / float(N_bypass)
        if (not cp["raw"]["gate"]["enabled"]) or cp["raw"]["gate"]["detector"] != "rms":
            st["gate_ms"] = [0.0] * width
        if (not cp["raw"]["comp"]["enabled"]) or cp["raw"]["comp"]["detector"] != "rms":
            st["comp_ms"] = [0.0] * width
        if not (st["wet"] == 0.0 and st["wet_rem"] == 0):
            for b in range(4):
                if st["prev_unity"][b] and (not cp["eq_unity"][b]):
                    pred = None
                    for p_idx in range(b - 1, -1, -1):
                        if not st["prev_unity"][p_idx]:
                            pred = p_idx
                            break
                    for c in range(width):
                        if pred is not None:
                            h1, h2 = st["eq_st"][pred][c][2], st["eq_st"][pred][c][3]
                        else:
                            h1, h2 = st["eq_in"][c][0], st["eq_in"][c][1]
                        st["eq_st"][b][c] = [h1, h2, h1, h2]
            st["prev_unity"] = list(cp["eq_unity"])

    total = len(samples) // width
    out = [0.0] * len(samples)
    gr_log = []
    ev_i = 0
    pos = 0

    while pos < total:
        while ev_i < len(events) and events[ev_i][0] == pos:
            apply_event(events[ev_i][1])
            ev_i += 1
        n_blk = min(block_size, total - pos)
        if ev_i < len(events) and events[ev_i][0] > pos:
            n_blk = min(n_blk, events[ev_i][0] - pos)

        if st["wet"] == 0.0 and st["wet_rem"] == 0:
            for f in range(n_blk):
                base = (pos + f) * width
                out[base:base + width] = samples[base:base + width]
            gr_log.append((pos, n_blk, 0.0, 0.0))
            pos += n_blk
            continue

        min_g = st["gate_env_db"] if cp["raw"]["gate"]["enabled"] else 0.0
        min_c = st["comp_env_db"] if cp["raw"]["comp"]["enabled"] else 0.0

        for f in range(n_blk):
            if st["wet_rem"] > 0:
                st["wet"] += st["wet_step"]
                st["wet_rem"] -= 1
                if st["wet_rem"] == 0:
                    st["wet"] = st["wet_target"]
            if st["wet"] == 0.0 and st["wet_rem"] == 0:
                for rem_f in range(f, n_blk):
                    base = (pos + rem_f) * width
                    out[base:base + width] = samples[base:base + width]
                break

            base = (pos + f) * width
            dry = samples[base:base + width]
            x = list(dry)
            blending = (st["wet"] != 1.0 or st["wet_rem"] != 0)
            last_sub = (st["ctrl_pos"] + 1 == K)

            # Gate
            g_raw = cp["raw"]["gate"]
            if g_raw["enabled"] or st["gate_g_cur"] != 1.0 or st["gate_g_target"] != 1.0:
                if g_raw["enabled"]:
                    if g_raw["detector"] == "peak":
                        d = max(abs(v) for v in x)
                        if d > st["gate_sub_peak"]:
                            st["gate_sub_peak"] = d
                    else:
                        d2 = 0.0
                        for c in range(width):
                            st["gate_ms"][c] += rms_alpha * (x[c] * x[c] - st["gate_ms"][c])
                            if st["gate_ms"][c] > d2:
                                d2 = st["gate_ms"][c]
                        if d2 > st["gate_sub_peak"]:
                            st["gate_sub_peak"] = d2
                st["gate_g_cur"] = st["gate_g_target"] if last_sub else (st["gate_g_cur"] + st["gate_g_step"])
                gg = st["gate_g_cur"]
                for c in range(width):
                    x[c] *= gg

            # EQ
            bands = cp["raw"]["eq"]["bands"]
            for c in range(width):
                pre = x[c]
                s = pre
                for b in range(4):
                    if not cp["eq_unity"][b]:
                        b0, b1, b2, a1, a2 = bands[b]
                        bs = st["eq_st"][b][c]
                        y = b0 * s + b1 * bs[0] + b2 * bs[1] - a1 * bs[2] - a2 * bs[3]
                        bs[1] = bs[0]
                        bs[0] = s
                        bs[3] = bs[2]
                        bs[2] = y
                        s = y
                st["eq_in"][c][1] = st["eq_in"][c][0]
                st["eq_in"][c][0] = pre
                x[c] = s

            # Comp
            c_raw = cp["raw"]["comp"]
            if c_raw["enabled"] or st["comp_g_cur"] != 1.0 or st["comp_g_target"] != 1.0:
                if c_raw["enabled"]:
                    if c_raw["detector"] == "peak":
                        d = max(abs(v) for v in x)
                        if d > st["comp_sub_peak"]:
                            st["comp_sub_peak"] = d
                    else:
                        d2 = 0.0
                        for c in range(width):
                            st["comp_ms"][c] += rms_alpha * (x[c] * x[c] - st["comp_ms"][c])
                            if st["comp_ms"][c] > d2:
                                d2 = st["comp_ms"][c]
                        if d2 > st["comp_sub_peak"]:
                            st["comp_sub_peak"] = d2
                st["comp_g_cur"] = st["comp_g_target"] if last_sub else (st["comp_g_cur"] + st["comp_g_step"])
                cg = st["comp_g_cur"]
                for c in range(width):
                    x[c] *= cg

            # Control tick
            st["ctrl_pos"] += 1
            if st["ctrl_pos"] == K:
                st["ctrl_pos"] = 0
                if g_raw["enabled"]:
                    D = math.sqrt(max(st["gate_sub_peak"], 0.0)) if g_raw["detector"] == "rms" else st["gate_sub_peak"]
                    st["gate_sub_peak"] = 0.0
                    L = 20.0 * math.log10(max(D, DETECT_FLOOR))
                    if L >= g_raw["threshold_db"]:
                        st["gate_hold_rem"] = cp["gate_hold_samples"]
                        t_gr = 0.0
                    elif st["gate_hold_rem"] > 0:
                        st["gate_hold_rem"] = max(0, st["gate_hold_rem"] - K)
                        t_gr = 0.0
                    elif g_raw["mode"] == "gate":
                        t_gr = -g_raw["range_db"]
                    else:
                        t_gr = max(-g_raw["range_db"], (L - g_raw["threshold_db"]) * (g_raw["ratio"] - 1.0))
                    a = cp["gate_alpha_atk"] if t_gr > st["gate_env_db"] else cp["gate_alpha_rel"]
                    st["gate_env_db"] += a * (t_gr - st["gate_env_db"])
                    st["gate_g_target"] = 1.0 if st["gate_env_db"] == 0.0 else math.exp(st["gate_env_db"] * DB_TO_LN)
                    st["gate_g_step"] = (st["gate_g_target"] - st["gate_g_cur"]) / float(K)
                    if st["gate_env_db"] < min_g:
                        min_g = st["gate_env_db"]
                elif st["gate_g_cur"] != 1.0 or st["gate_g_target"] != 1.0:
                    st["gate_sub_peak"] = 0.0
                    st["gate_env_db"] = 0.0
                    st["gate_hold_rem"] = 0
                    st["gate_g_target"] = 1.0
                    st["gate_g_step"] = (1.0 - st["gate_g_cur"]) / float(K)

                if c_raw["enabled"]:
                    D = math.sqrt(max(st["comp_sub_peak"], 0.0)) if c_raw["detector"] == "rms" else st["comp_sub_peak"]
                    st["comp_sub_peak"] = 0.0
                    L = 20.0 * math.log10(max(D, DETECT_FLOOR))
                    over = L - c_raw["threshold_db"]
                    knee = c_raw["knee_db"]
                    if knee <= 0.0:
                        t_gr = -cp["comp_slope"] * over if over > 0.0 else 0.0
                    elif 2.0 * over <= -knee:
                        t_gr = 0.0
                    elif 2.0 * over >= knee:
                        t_gr = -cp["comp_slope"] * over
                    else:
                        u = over + 0.5 * knee
                        t_gr = -cp["comp_slope"] * (u * u) / (2.0 * knee)
                    a = cp["comp_alpha_atk"] if t_gr < st["comp_env_db"] else cp["comp_alpha_rel"]
                    st["comp_env_db"] += a * (t_gr - st["comp_env_db"])
                    tot = st["comp_env_db"] + c_raw["makeup_db"]
                    st["comp_g_target"] = 1.0 if tot == 0.0 else math.exp(tot * DB_TO_LN)
                    st["comp_g_step"] = (st["comp_g_target"] - st["comp_g_cur"]) / float(K)
                    if st["comp_env_db"] < min_c:
                        min_c = st["comp_env_db"]
                elif st["comp_g_cur"] != 1.0 or st["comp_g_target"] != 1.0:
                    st["comp_sub_peak"] = 0.0
                    st["comp_env_db"] = 0.0
                    st["comp_g_target"] = 1.0
                    st["comp_g_step"] = (1.0 - st["comp_g_cur"]) / float(K)

            if not blending:
                out[base:base + width] = x
            else:
                dw = 1.0 - st["wet"]
                ww = st["wet"]
                for c in range(width):
                    out[base + c] = dw * dry[c] + ww * x[c]

        gr_log.append((pos, n_blk, min_g, min_c))
        pos += n_blk

    return out, gr_log


def write_spec(path, width, rate, initial, events):
    def fmt(p):
        g, e, c = p["gate"], p["eq"], p["comp"]
        lines = [
            f"bypass {1 if p['bypass'] else 0}",
            (f"gate {1 if g['enabled'] else 0} {g['mode']} {g['detector']} "
             f"{g['threshold_db']!r} {g['ratio']!r} {g['range_db']!r} "
             f"{g['attack_ms']!r} {g['hold_ms']!r} {g['release_ms']!r}"),
            f"eq {1 if e['enabled'] else 0}",
        ]
        for b, sec in enumerate(e["bands"]):
            lines.append(f"band {b} " + " ".join(repr(v) for v in sec))
        lines.append(
            f"comp {1 if c['enabled'] else 0} {c['detector']} "
            f"{c['threshold_db']!r} {c['ratio']!r} {c['knee_db']!r} "
            f"{c['attack_ms']!r} {c['release_ms']!r} {c['makeup_db']!r}"
        )
        return lines

    out = [f"width {width}", f"rate {rate}"] + fmt(initial)
    for frame, p in events:
        out.append(f"at {frame}")
        out.extend(fmt(p))
    Path(path).write_text("\n".join(out) + "\n")


def gen_signal(width, frames, rate):
    """Multi-channel bursty signal exercising gate open/hold/close, EQ, and comp."""
    data = [0.0] * (width * frames)
    for n in range(frames):
        t = n / float(rate)
        if n < frames // 6:
            env = 0.003          # quiet (-50 dB)
        elif n < (frames * 3) // 6:
            env = 0.75           # hot (-2.5 dB, triggers comp + opens gate)
        elif n < (frames * 4) // 6:
            env = 0.005          # quiet again (tests hold + release)
        else:
            env = 0.35           # moderate (-9 dB)
        for c in range(width):
            freq = 110.0 + 73.0 * c
            # Emphasize channel (width - 1) on hot burst to prove cross-channel linking!
            ch_scale = 1.0 if c == width - 1 else (0.25 + 0.04 * (c % 5))
            data[n * width + c] = env * ch_scale * math.sin(2.0 * math.pi * freq * t + 0.3 * c)
    return data


def run_case(runner, work, name, width, rate, frames, initial, events, block, check_cmp_in=False):
    sig = gen_signal(width, frames, rate)
    in_path = work / f"{name}.in.f64"
    out_path = work / f"{name}.out.f64"
    spec_path = work / f"{name}.spec"
    gr_path = work / f"{name}.gr"

    in_bytes = struct.pack(f"<{len(sig)}d", *sig)
    in_path.write_bytes(in_bytes)
    write_spec(spec_path, width, rate, initial, events)

    subprocess.run(
        [str(runner), "--spec", str(spec_path), "--in", str(in_path),
         "--out", str(out_path), "--gr", str(gr_path), "--block", str(block)],
        check=True,
    )

    out_bytes = out_path.read_bytes()
    if check_cmp_in:
        if out_bytes != in_bytes:
            raise AssertionError(f"{name}: hard bypass output differs from input bytes!")
        print(f"PASS {name}: hard bypass byte-identical ({len(out_bytes)} B)")
        return out_bytes

    got = struct.unpack(f"<{len(sig)}d", out_bytes)
    ref, ref_gr = ref_strip_process(sig, width, rate, initial, events, block)
    max_err = max(abs(a - b) for a, b in zip(got, ref))

    got_gr_lines = [line.split() for line in gr_path.read_text().splitlines() if line.strip()]
    if len(got_gr_lines) != len(ref_gr):
        raise AssertionError(f"{name}: GR row count {len(got_gr_lines)} != {len(ref_gr)}")
    max_gr_err = 0.0
    for parts, (pos, n_blk, rg, rc) in zip(got_gr_lines, ref_gr):
        if int(parts[0]) != pos or int(parts[1]) != n_blk:
            raise AssertionError(f"{name}: GR block mismatch {parts[:2]} vs {(pos, n_blk)}")
        max_gr_err = max(max_gr_err, abs(float(parts[2]) - rg), abs(float(parts[3]) - rc))

    if max_err > TOL or max_gr_err > 1e-6:
        raise AssertionError(f"{name}: max_err={max_err:.3e} (tol {TOL}) max_gr_err={max_gr_err:.3e}")
    print(f"PASS {name}: rate={rate} w={width} blk={block} max_err={max_err:.3e} max_gr_err={max_gr_err:.3e}")
    return out_bytes


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--runner", default="build/dsp-core/usb16x16-strip-verify",
                    help="Path to usb16x16-strip-verify binary")
    args = ap.parse_args()
    runner = Path(args.runner)
    if not runner.exists():
        print(f"Runner not found: {runner}", file=sys.stderr)
        return 1

    with tempfile.TemporaryDirectory(prefix="verify-strip-") as tmp:
        work = Path(tmp)

        # 1. Hard bypass (byte-exact cmp)
        p_byp = default_params()
        p_byp["bypass"] = True
        p_byp["comp"]["enabled"] = True
        p_byp["comp"]["makeup_db"] = 12.0
        run_case(runner, work, "hard_bypass", 8, 48000, 1920, p_byp, [], 48, check_cmp_in=True)

        # 2. Gate (peak + hold + attack/release)
        p_gate = default_params()
        p_gate["gate"].update(enabled=True, mode="gate", detector="peak",
                              threshold_db=-24.0, range_db=36.0,
                              attack_ms=1.5, hold_ms=15.0, release_ms=40.0)
        run_case(runner, work, "gate_peak_48k", 4, 48000, 4800, p_gate, [], 48)

        # 3. Expander (RMS + 6ch linked)
        p_exp = default_params()
        p_exp["gate"].update(enabled=True, mode="expander", detector="rms",
                             threshold_db=-20.0, ratio=3.5, range_db=30.0,
                             attack_ms=2.0, hold_ms=5.0, release_ms=60.0)
        run_case(runner, work, "expander_rms_6ch", 6, 48000, 4800, p_exp, [], 48)

        # 4. Hard-knee & soft-knee Compressor (peak & RMS)
        p_hk = default_params()
        p_hk["comp"].update(enabled=True, detector="peak", threshold_db=-18.0,
                            ratio=6.0, knee_db=0.0, attack_ms=3.0, release_ms=50.0, makeup_db=4.0)
        run_case(runner, work, "comp_hard_peak", 6, 48000, 4800, p_hk, [], 48)

        p_sk = default_params()
        p_sk["comp"].update(enabled=True, detector="rms", threshold_db=-16.0,
                            ratio=4.0, knee_db=10.0, attack_ms=8.0, release_ms=80.0, makeup_db=2.0)
        run_case(runner, work, "comp_soft_rms", 8, 48000, 4800, p_sk, [], 48)

        # 5. 4-band EQ + live band enable
        p_eq0 = default_params()
        p_eq0["eq"]["enabled"] = True
        p_eq0["eq"]["bands"] = [
            biquad_hpf(80.0, 0.7071067811865475, 48000),
            UNITY,
            biquad_highshelf(6000.0, 3.0, 0.707, 48000),
            UNITY,
        ]
        p_eq1 = copy.deepcopy(p_eq0)
        p_eq1["eq"]["bands"][1] = biquad_bell(1200.0, -4.5, 1.5, 48000)
        p_eq1["eq"]["bands"][3] = biquad_lowshelf(150.0, 2.5, 0.707, 48000)
        run_case(runner, work, "eq_live_bands", 4, 48000, 3840, p_eq0, [(1440, p_eq1)], 48)

        # 6. Full 12ch (7.1.4) chain at 48 kHz + live bypass toggle & re-engage
        p_full = default_params()
        p_full["gate"].update(enabled=True, mode="expander", detector="peak",
                              threshold_db=-30.0, ratio=4.0, range_db=40.0,
                              attack_ms=1.0, hold_ms=10.0, release_ms=45.0)
        p_full["eq"]["enabled"] = True
        p_full["eq"]["bands"] = [
            biquad_hpf(60.0, 0.7071067811865475, 48000),
            biquad_bell(500.0, -3.0, 1.2, 48000),
            biquad_bell(2500.0, 2.5, 1.8, 48000),
            biquad_highshelf(8000.0, 1.5, 0.707, 48000),
        ]
        p_full["comp"].update(enabled=True, detector="rms", threshold_db=-16.0,
                              ratio=4.0, knee_db=6.0, attack_ms=5.0, release_ms=60.0, makeup_db=3.0)
        p_full_byp = copy.deepcopy(p_full)
        p_full_byp["bypass"] = True
        p_full_on = copy.deepcopy(p_full)
        p_full_on["bypass"] = False
        events_48 = [(1440, p_full_byp), (2640, p_full_on)]
        out_blk48 = run_case(runner, work, "full_12ch_48k_blk48", 12, 48000, 4800, p_full, events_48, 48)

        # 7. Exact block-size independence (cmp against blk48)
        for blk in (1, 7, 96):
            out_b = run_case(runner, work, f"full_12ch_48k_blk{blk}", 12, 48000, 4800, p_full, events_48, blk)
            if out_b != out_blk48:
                raise AssertionError(f"block {blk} output not byte-identical to block 48!")
        print("PASS block_size_independence: blocks 1, 7, 48, 96 byte-identical")

        # 8. Full 16ch (9.1.6) chain at 96 kHz (K=16) + live bypass cycle
        p_96 = copy.deepcopy(p_full)
        p_96["eq"]["bands"] = [
            biquad_hpf(60.0, 0.7071067811865475, 96000),
            biquad_bell(500.0, -3.0, 1.2, 96000),
            biquad_bell(2500.0, 2.5, 1.8, 96000),
            biquad_highshelf(8000.0, 1.5, 0.707, 96000),
        ]
        p_96_byp = copy.deepcopy(p_96)
        p_96_byp["bypass"] = True
        run_case(runner, work, "full_16ch_96k", 16, 96000, 6400, p_96,
                 [(1600, p_96_byp), (3200, p_96)], 96)

    print("verify-strip.py: ALL CHECKS PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
