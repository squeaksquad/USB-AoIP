# Architecture & Implementation Plan: Control Room Multi-Width Sources, 32ch Dante RX, and Fixed-Strip Linked Input DSP

This document captures the unified design across three phases:
- **Phase A — Control Room Multi-Width Sources** *(shipped & installed on `audio-dev` 2026-12-10; 48 kHz battery + `monitor 2` standalone Dante + D1 32ch probe PASS)*
- **Phase A+ (Milestone D2) — 32-Channel Dante RX Expansion** *(D1 probe PASS at 48 & 96 kHz, 32×16 & 32×32)*
- **Phase B — Fixed-Strip Multi-Channel Input DSP** *(next)*

---

## Core Architectural Principle

Physical inputs are decoupled from the existing 16-wide surround programme bus:

```
Physical Inputs (USB 16 + Dante RX R [+ Phase B ext strips])
   │
   ▼
[Phase B: Bank A — monitor-tap Input Strips]
   │
   ▼
SourceMix (per speaker/headphone set, ramped scalar gain per source)
   │
   ▼
16-wide Programme Bus per set (canonical PROGRAMME order)
   │
   ▼
Existing Fold-Down → Expand → Branch Crossovers → Assign → Output EQ/Delay/Gain → MonitorGains
```

Everything in preset v3/v4 (`inputs[]`, `outputs[].source`, `sends`, `lfe.input`, headphone matrices, `PROGRAMME` fold tables) stays in programme space. Widening Dante RX from 16 → 32 never expands internal crossover branches.

---

## 1. Implemented Contracts (Phase A)

- **Preset v4** (`web-ui/model.mjs`, `web-ui/sources.mjs`):
  - `io: { usb: 16, danteRx: 16 | 32, danteTx: 16 | 32 }`
  - `sources[]` (`1..12` entries): `{ id, label, from: 'usb'|'dante', first, width, layout, map, levelDb, offered, strip }`
  - Standard layouts in `web-ui/sources.mjs`: `1.0` (`L+R` at `-3.01 dB`), `1.0-c` (`C` at `0 dB`), `2.0`, `5.1`, `7.1`, `5.1.4`, `7.1.4`, `9.1.4` (`0..13` identity: `L R C LFE Lss Rss Lrs Rrs Ltf Rtf Ltr Rtr Lw Rw`), `9.1.6` (Pro Tools Dolby order: `0..7` → `0..7`, `Lw/Rw (8..9)` → `12..13`, `Ltf/Rtf (10..11)` → `8..9`, `Ltm/Rtm (12..13)` → `14..15`, `Ltr/Rtr (14..15)` → `10..11`), `16`.
  - Reserved Phase B `strip` schema:
    ```js
    strip: {
      tap: 'monitor' | 'print',   // USB sources: 'monitor' only; Dante 'print' processes both USB return & monitor ring
      bypass: false,
      link: 'all',
      gate: { enabled, mode: 'gate' | 'expander', thresholdDb, ratio, rangeDb, attackMs, holdMs, releaseMs, detector: 'peak' | 'rms' },
      eq:   { enabled, bands: [/* 4x { enabled, type, frequency, gainDb, q } */] },
      comp: { enabled, thresholdDb, ratio, kneeDb, attackMs, releaseMs, makeupDb, detector: 'peak' | 'rms' }
    }
    ```
- **Artifact `monitor 2`**: `inputs usb <U> net <R> ext <E>`, `sources`, `srclabel`, `offers`, `expandsets` (headphone sets tagged), `folds`. Pinned shared shape key (`dsp-compiler/fixtures/pinned-sources-vector.dsp`) verified across JS, C++, Python applier, and web service.
- **Monitor Files v2** (`docs/web/MONITOR-FILES.md`): `MONITOR-STATE v=2`, `MONITOR-LIMITS v=2` (`src_max_db`), `MONITOR v=2` status (`sum`, `follow`, `sum_db`, `src`, `sel`, `net=active|idle`).
- **Owner RT Loop** (`dante/owner/net_mix.hpp`, `dante/owner/main.cpp`): position-indexed Dante source ring (`capture_pos + D`), unconditional Dante capture, net-timed idle rendering when USB is silent/detached, `fade_in_domain` on USB prime, dynamic 1–32ch meter taps.

---

## 2. Phase A+ (Milestone D2): 32-Channel Dante RX Expansion

D1 no-USB probes on Pi 5 (`audio-dev`) passed cleanly across all 4 modes (48/96 kHz, 32×16 & 32×32): **0 resyncs / 0 lost / 0 net errors**, `gap_us_max ≤ 1072 µs`, **0.4% proc CPU (2.0% RT thread)** at 96 kHz 32×32.

Remaining work for **D2**:
1. Add a 32→16 "To the computer" USB return channel patch selector (identity channels 1–16 by default, configurable in Preset v4 `io` or return patch) in `dante/owner/main.cpp` (`service_rx`), compiler/applier/web UI.
2. Verify `STATE_ID` saved subscription preservation when growing `RX_CHANNELS` from 16 to 32 on the Pi 5.
3. Add installer/config support to flip `RX_CHANNELS=32` (keeping `TX_CHANNELS=16` unless >16 physical monitor outputs are needed) and run the full Pi 5 audio-path battery (including 96 kHz & 88.2 kHz if accepting broadly).

---

## 3. Phase B: Fixed-Strip Multi-Channel Input DSP

### Placement (`StripBank` in `dsp-core/include/usb16x16/input_strip.hpp`)
- **`monitor` tap (USB or Dante):** Bank A inside `DspStage::process()` before `SourceMix` → writes into `ext` input slots referenced by that source's mix rows. Overlapping sources stay dry; Dante→USB return remains untouched S32.
- **`print` tap (Dante only):** Bank B in owner between `service_tx` and `service_rx` → only striped channels convert S32 → double → strip → `float_to_s32_top24` write-back into `rx_scratch`, and the same processed samples populate `NetSourceRing` so Control Room monitoring hears what is printed.
- **True hard bypass:** when a strip is absent or its 10 ms linear dry/wet bypass crossfade has settled, skip float conversion completely so Dante→USB stays bit-exact (`bitexact` proves it). Compiler rejects overlapping `print` strips on the same Dante channel.

### DSP Chain & Linked Multi-Channel Dynamics (Zero Look-Ahead)
- **Fixed bypassable strip:** Gate/Expander → 4-band Biquad EQ (reusing `Section` DF-I double) → Compressor. Zero look-ahead (deterministic round-trip latency preserved).
- **Channel & detector linking:** Per sample per channel compute `|x|` (peak) or one-pole mean square (RMS); link across all channels of the source via `d = max_c(det[c])`. Single shared gain curve applied to every channel in the source.
- **Control-rate gain computer:** Every `K` samples (`K = 8` at ≤48 kHz, `16` at 88.2/96 kHz, counted independently of block boundaries): sub-block peak `D`, `L = 20·log10(D)`, static curves (expander/gate with hold + soft-knee compressor), decoupled attack/release one-pole smoothing in dB, `g = exp(G·ln10/20)` linearly interpolated across the `K` samples (~8× cheaper than per-sample `log`/`exp`, ≤0.17 ms detector granularity).
- **Artifact section `strips 1`** (between output rows and `monitor`):
  - `strip SOURCE TAP WIDTH` + `ch IN...` are **shape**; all gate/EQ/comp parameters are **live-editable numbers** (toggling bypass or adjusting params never restarts the owner).
  - Engine detection marker: `dsp artifact: strips: ` → exposes `control.strips` in `/api/health`.
- **Gain-reduction metering:** Per-window min gate & comp gain appended to meter file as `GR source=<id> seq=<n> gate_db=<x.x> comp_db=<x.x>` and exposed via `/api/meters`.
- **Compiler CPU budget guard (`dsp-compiler/budget.mjs`):** Calibrated from Pi 5 `--bench` numbers; enforces 150 µs mean ceiling (~450 µs max at 96 kHz) in both compiler and `usb16x16-apply`.

### Phase B Milestones
| # | Scope | Key Verification |
|---|---|---|
| **B1** | `StripBank` (`input_strip.hpp/.cpp`) + `tests/strip_tests.cpp` + `dsp-compiler/verify-strip.py` (independent Python reference) | ≤1e-9 match, static curve/attack/release/link/bypass `cmp` tests |
| **B2** | Compiler `strips 1` + `budget.mjs` CPU guard in compiler & `usb16x16-apply` + shape parity (`pinned-strips-vector.dsp`) | JS/C++/Py shape pins; over-budget refused both sides |
| **B3** | Bank A (`monitor` tap) in `DspStage` + `dsp_live.hpp` + `reference_export.cpp` + `soak_reference.py` | Offline & soak reference pass |
| **B4** | Bank B (`print` tap) in `main.cpp`/`dsp_path.hpp` + GR meter tap in `meter_tap.hpp` + `/api/meters` | `bitexact` pass with strips off & bypass settled |
| **B5** | Web UI: `web-ui/strip.mjs`, Gate/EQ/Comp editors + GR bars + budget bar in `view-sources.mjs`, `changes.mjs`, `access.sha256` | Unit/render tests; live edits keep shape; mobile-clean |
| **B6** | Pi 5 bench calibration into `budget.mjs`, dev-unit bundle (`*-owner-strips.sh`), full hardware battery + non-loop print-strip check | Hardware PASS |
