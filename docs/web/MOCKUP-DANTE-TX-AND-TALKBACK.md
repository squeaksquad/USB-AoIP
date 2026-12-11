# Artifact Mockup Handoff: Dante TX Expansion & Control Room Talkback

This document captures the remaining features from the **USB-AoIP page mockup** so a fresh session can design and implement **Dante TX expansion / routing** and **Control Room Talkback** cleanly without re-discovering the mockup or current baseline.

## 1. Mockup Sources

- **Interactive Claude artifact:** <https://claude.ai/artifact/Wt314DaW7oHAaDMyAqmfxY#page-dcb81aee8d83>
- **Checked-in mockup sources in this repo:** `docs/web/mockup/`
  - Logic & state: `docs/web/mockup/Main.dc.html`
  - Control Room layout (incl. Talkback): `docs/web/mockup/ControlRoom.dc.html`
  - Routing layout (incl. Dante outputs & To the computer matrices): `docs/web/mockup/Routing.dc.html`
  - Status layout (wide Dante TX/RX meter banks): `docs/web/mockup/Status.dc.html`
  - Other tabs: `Outputs.dc.html`, `Sources.dc.html`, `Bass.dc.html`, `Buses.dc.html`, `Chooser.dc.html`, `System.dc.html`

## 2. Current Live & Repo Baseline (Already Done)

As of `main` (`ce7a7dcc`, evidence repo `outputs/` `8556166`), the following mockup features and audio milestones are **complete, hardware-verified at 48 kHz and 96 kHz, installed live on `audio-dev`, and promoted to `dante/owner/point-of-record/`**:

- **Unified owner `22f73f2f`** (Phase A multi-width Control Room sources + Mac-independent Dante playback, Phase B linked multi-channel Gate/EQ/Comp input strips on Bank A monitor & Bank B print taps, Milestone D2 32-channel Dante RX `RX_CHANNELS=32` + live 32→16 USB return selector), runner `e3e5900f`, start wrapper `dc0db95a`, HW PTP timestamps + Statime port-state (`a3ed968e`), `usb16x16-web` 1.15.0, `usb16x16-apply` 1.15.0, Web UI bundle `e7466723`.
- **Mockup UI already implemented in `web-ui/`:**
  - **Status:** 32-channel Dante RX meter bank (`bars.wide`), phone horizontal scroll with sticky dB scale.
  - **Control Room:** `#A986E8` Headphones card glow, segmented LED meters, operator-only `Edit sources` button, `Fronts` = L/R, per-bus `Sum`/`Follow` and multi-width source matrix.
  - **Processor → Outputs:** bus-grouped 2-column output cards with segmented LED meters and SVG EQ sparklines (`thumbPath()`).
  - **Processor → Sources:** compact studio console source cards, studio rotary-knob/GR/transfer-curve/EQ-graph input strip editor, compact `Dante receive` 16/32ch selector.
  - **Processor → Routing:** Programme → Outputs matrix + **"To the computer (USB return)"** 16×16 / 16×32 crosspoint matrix (live without restart, sticky row labels, bank split at ch 17, horizontal scroll preservation).

---

## 3. Feature 1: Dante TX Expansion & "Dante outputs" Routing Matrix

### What the mockup specifies
- **Data (`docs/web/mockup/Main.dc.html:268, 720-726, 1580-1597, 1729-1734`):**
  - `io.dout`: 16-entry array mapping each logical device output (`0..15`, labeled `1 L`, `2 R`, …) to a Dante TX channel (`0..danteTx-1`). Default identity `[0..15]`.
  - **Collision rule (swap, not overwrite):** clicking `(output row r, Dante TX col c)` swaps with any other row `o` currently assigned to `col` (`if (o >= 0 && o !== r) d[o] = d[r]; d[r] = col;`), so two outputs never silently collide on the same Dante TX channel. (Decide whether to also support unassigning/muting an output slot or keep strict 1-to-1 permutation as in the mockup.)
- **Routing UI (`docs/web/mockup/Routing.dc.html:63-96`):**
  - Matrix titled **"Dante outputs"** placed in **Processor → Routing** above **"To the computer"** (both collapsible in the mockup, or always visible like the current USB return matrix):
    - Description: *"Which of the N Dante outputs each of the 16 outputs is sent on. Picking one already in use swaps the two."*
    - Accent color: `#7EDAC4` (teal; "To the computer" uses `#8CC4FF` blue or matching `#7EDAC4`).
    - Summary text: `"outputs 1–16 on Dante 1–16"` when identity, `"custom patch"` otherwise.
    - Visual 8-channel bank spacing across columns (`col % 8 === 0` gap/divider) + per-row current assignment tag (`· 1` .. `· N`).
- **Status meters (`docs/web/mockup/Main.dc.html:725`):**
  - **"To the network"** (`dante-playback` tap) expands to match the device's `danteTx` width (`32` or `64`), mirroring how **"From the network"** (`dante-capture`) already expands to `32` today.

### Existing repo hooks & architecture notes
- **Start wrapper already supports `TX_CHANNELS` up to 32:** `dante/service/usb16x16-dante-start-transport` (`dc0db95a`) already parses `TX_CHANNELS` from `/etc/usb16x16/dante/asound-inferno-owner.conf` (1..32) and passes `--dante-tx-channels N` to the owner when `N != 16`.
- **Milestone D1 headroom already measured for 32×32:** `dante/owner` already ran 60 s no-USB probes at `32×32` at both **48 kHz and 96 kHz** with `0` resyncs, `0` lost, `0` net errors, `gap_us_max ≤ 1072 µs`, `23 MiB` RSS.
  - **Decision needed before implementation:** target **32ch Dante TX first** (matches `RX_CHANNELS=32`, already D1-probed at 48/96 kHz, fits cleanly on 1280px desktop without scrolling) or push to **64ch** (requires Inferno flow/CPU/96 kHz probing + raising the 1..32 validation cap in wrapper/owner/UI).
- **Owner & applier pattern (mirror Milestone D2 `usb_return.hpp`):**
  - Option A (**Live file, recommended** — matches `usb_return.hpp`): root-owned `/var/lib/usb16x16-apply/dante-tx`, polled by owner with lock-free two-slot swap, works in **both DSP and Direct modes without audio restart**, status file `/run/usb16x16-dante/dante-tx.status`, capability marker `usb16x16 dante-tx v1`, operator-only `POST /api/apply/dante-tx`, preset field `io.danteOut` (no preset version bump, compiled `.dsp` bytes unchanged), rollback-restored on failed profile apply.
  - Option B (Restart on Apply, as annotated in `Routing.dc.html:72`).
- **Owner audio loop (`dante/owner/main.cpp`):**
  - Fast path when `dante_tx_channels == 16` and map is identity: zero-copy / in-place (preserving exact point-of-record cost).
  - Otherwise: zero `tx_scratch` (`tx_channels` wide) and scatter the 16 processed output channels to their mapped Dante TX slots before writing to Inferno playback and observing `dante-playback` meters (`tx_channels` wide).
- **Inferno saved-subscription carry-over:** check `inferno_aoip` TX channel-list resize behavior on 16 → 32 (and rollback 32 → 16) just like D2 checked `channels_subscriber.rs` / `saved_settings.rs`, and back up `STATE_ID` (`5553423136783136`) in the dev-unit flip installer (`install-dante-tx32.sh`).

---

## 4. Feature 2: Control Room Talkback

### What the mockup specifies
- **Placement & visibility (`docs/web/mockup/ControlRoom.dc.html:193-202`, `Main.dc.html:1710-1712`):**
  - Rendered at the bottom of the Control Room **Sources** panel, separated by a `1px solid #2A373D` divider.
  - Shown only when the preset has at least one Headphones bus (`hpBuses.length > 0`).
  - 2-column grid (`96px minmax(0, 1fr)`):
    1. **Toggle button:** `"Talkback"` (idle: `#223036` bg, `#E6EDEF` text) → `"Talking"` (active: `#F5D547` yellow bg, `#0F1416` dark text, `aria-pressed="true"`).
    2. **Mic channel selector:** `<select aria-label="Talkback microphone">` listing `Dante in 1` .. `Dante in N` (bounded by device `danteRx`, e.g. 1..32; mockup default was last channel `talkCh = danteRx - 1`).
  - Tooltip:
    - Idle: *"Sends the microphone to the headphones and dims the speakers."*
    - Active: *"The microphone is in the headphones and the speakers are dimmed."*
- **Keyboard shortcut (`docs/web/mockup/Main.dc.html:1776`):**
  - `T`: Talkback on or off (shown in the Keyboard shortcuts dialog).
- **Audio & metering behavior (`docs/web/mockup/Main.dc.html:707-708, 1699, 1708`):**
  - **Speaker buses:** automatically dimmed by **−20 dB** while talkback is active (not stacked on top of manual Dim — effective dim is `dim || talk ? -20 : 0`). Speaker card status text reads **`"Dimmed for talkback"`** in `#F2B366` (unless muted or inactive).
  - **Headphones buses:** the selected mono Dante RX channel is summed equally into L and R of every Headphones bus (on top of whatever programme/sources the headphones are hearing, whether following speakers or independent).
  - **Meter tap:** `Pre` stays before level knob, manual Dim, and talkback dimming; `Post` reflects talkback dimming on speakers and talkback injection on headphones.

### Engine, protocol & safety design notes
- **Audio path (`dsp-core/` & `dante/owner/`):**
  - Talkback reads a mono Dante RX channel from the existing `NetSourceRing` (already active in `monitor 2` whenever Dante RX is open — note: verify `stage_net_inputs` in `NETRING` reaches up to `dante_rx_channels` / `32` so a mic on Dante RX 17–32 can be injected without needing to be declared as a programme Source!).
  - Inject into Headphones bus outputs inside `DspStage` / `MonitorCtl` with a **smooth click-free ramp** (e.g., 10–20 ms fade-in/out on engage & disengage, same ramp cadence as `MonitorGains`) and optional talkback level/trim (e.g. configurable dB or fixed unity/trim, plus optional dim depth or momentary hold vs latch — decide in fresh chat).
  - Apply −20 dB dim gain ramp to Speaker buses simultaneously in `monitor_ctl.hpp` (using the same dim math so manual Dim + Talkback never double-dims to −40 dB).
- **`MONITOR-FILES` & persistence (`docs/web/MONITOR-FILES.md`):**
  - Extend monitor state (`MONITOR v=2` or `v=3`) with `talk=0|1` and `talk_ch=<0..N-1>` (and optional `talk_db`).
  - **Safety rule:** `talk` MUST always default to **`0` (off)** on service boot/restart — never persist an active open mic across restarts (`talk_ch` and optional `talk_db` CAN persist in `/var/lib/usb-aoip-monitor/state`, while `talk` is runtime-only in `/run/usb-aoip-monitor/state`!).
  - **Permissions:** decide whether `talk` toggle is allowed for both `monitor` and `operator` roles on `POST /api/monitor` (natural for Control Room use) while `talk_ch` (mic channel assignment) is either operator-only or Control Room editable.

---

## 5. Critical Guardrails for the Next Session

1. **Freeze `stage-owner-strips.sh` BEFORE editing `dante/owner/` or `dsp-core/`:**
   - Currently `install/dev-unit/stage-owner-strips.sh` still reads live `dante/owner/` and `dsp-core/`. Before changing any C++ owner/DSP source, snapshot `22f73f2f`'s sources into `install/dev-unit/owner-strips-src/` (matching `owner-idlephase-src/` and `owner-sources-src/`) so `install/dev-unit/test-owner-strips.sh` stays green.
2. **Protect `dante/owner/point-of-record/`:**
   - Do not modify `dante/owner/point-of-record/` until the new owner passes full 48 kHz and 96 kHz acceptance batteries on `audio-dev`.
3. **Hardware & measurement setup on `audio-dev`:**
   - Pi Wi-Fi: `bdimaio@192.168.1.201` (always use Wi-Fi for `scp`/SSH; never copy bulk files over `eth0` `169.254.92.97`). Web UI: `http://192.168.1.201:8088`.
   - Ferrofish Pulse loopback is **8 channels**: always pass `USB16X16_LOOP_CHANNELS=8` for soaks and `--loop-channels 8` for `bitexact`.
   - Sample-rate switching tool on Mac: `/Users/bryandimaio/Development/Dante Switcher/.build/arm64-apple-macosx/debug/dante-sync` with `--interface en7` (verify active link-local interface via `ifconfig` first; always ask the user before changing sample rate if they are printing mixes).
4. **Web UI invariants:**
   - Keep `web-ui/` flat, zero inline `style=` or `on*=` attributes in `web-ui/view-*.mjs` (enforced by `noInline()` in `views.test.mjs` and `usb-return.test.mjs`), re-pin `install/dev-unit/access.sha256`, and verify `node --test web-ui/*.test.mjs`, `install/test-render.sh`, and `install/dev-unit/test-access.sh`.
5. **Dual git repositories:**
   - Main repo (`/Users/bryandimaio/Development/USB-AoIP`) and nested evidence repo (`outputs/`) have separate git histories — commit and push each separately.
