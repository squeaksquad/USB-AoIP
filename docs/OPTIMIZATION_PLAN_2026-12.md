# Optimization & Performance Plan (2026-12)

Status: **PHASES 1–4 IMPLEMENTED & OFF-PI VERIFIED** (2026-12-10 against `main` `902c0ba`; Pi 5 hardware staging/soak and Phase 5 hardware experiments pending).

| Phase | Scope | Status | Off-Pi Verification | Pi Hardware Gate |
|---|---|---|---|---|
| **Phase 1** | `web-control` 1.12.0, `usb16x16-apply` 1.13.0, `PathExistsGlob`, systemd CPU/resource caps | **Installed on `audio-dev`** | 372 Python tests, `test-render.sh`, `test-access.sh` (bundle `fe9198da`) | Installed 2026-12-10; HTTP/gzip/ETag/quiet-journal + 32 f noise + 120 s soak PASS (awaiting operator browser acceptance) |
| **Phase 2** | `web-ui` phone Control Room UX, iOS dB entry, EQ drag/compile fast path, meter/DOM perf, A11Y | **Installed on `audio-dev`** | 229 UI + 84 compiler Node tests, `test-access.sh` | Same access bundle (`fe9198da`); awaiting operator browser/phone check |
| **Phase 3** | `usb16x16-wlan-guard` 5→2.4→5 GHz band-toggle recovery, `CPUAffinity=0`, governor `Before=` | **Installed on `audio-dev`** | 21 checks in `test-wlan-guard.sh`, `test-render.sh` | Installed 2026-12-10 (`1234093c` / `999ec249`, `CPUAffinity=0`, active) |
| **Phase 4** | `dsp-core` tiled `DspStage`, steady-state `MonitorGains`, inline converters, `dante/owner` RT & idle fixes | **Implemented** | `ctest`, 8 owner tests, `test_soak_reference.py`, GCC 14 aarch64, 1,760 bit-exact cases (0 diffs), $2^{32}$ converter checks, 1.5–1.8× clang / 1.17–1.24× GCC speedup (`2.3–2.5×` monitor vector) | Build candidate on Pi 5 with `-O3 -mcpu=cortex-a76 -flto -fno-math-errno -DNDEBUG` + full audio-path battery (4×800 impulses + 600 s soak) |
| **Phase 5** | Pi 5 DSCP QoS, EEE/coalescing, CPU/IRQ partitioning, `req_number=6..8`, 0.5 ms `USB_PERIOD`, Inferno TX stagger | **Pending** | — | Gated on live `audio-dev` experiments, one variable at a time |

This plan consolidates the code-backed findings across all four layers of USB-AoIP—Web Control backend, Web UI / phone ergonomics / browser DSP compiler, Pi 5 OS / Wi-Fi / networking / kernel, and C++ DSP core / Dante owner—ordered so zero-audio-risk improvements land first under the 2026-10-29 lightweight acceptance rule, followed by bit-identical C++ DSP/owner optimizations and gated hardware latency/isolation experiments under the full audio-path battery.

---

## Guiding Invariants

1. **Protect the verified USB & Dante baseline:** Do not edit `work/protected-baseline-2026-08-31/` or mutate `dante/owner/point-of-record/` until a new owner binary is built, measured, and ACCEPTED on hardware.
2. **Respect acceptance tiers (`CLAUDE.md`):**
   - *Outside the audio path* (Phases 1–3: web backend, applier, UI/UX, Wi-Fi guard, non-audio systemd resource caps): off-Pi CI + targeted behavioral checks + 32-frame noise probe + 120 s 16-ch/8-ch loop soak.
   - *Audio path* (Phases 4–5: `dsp-core`, `dante/owner` binary/build flags, CPU/IRQ pinning, `req_number`, `USB_PERIOD`, Inferno/Statime patches, DSCP/NIC tuning): one variable/stage at a time + 4 × loaded 800-impulse runs + 600 s soak, with reversible rollback scripts and pinned hashes.
3. **Preserve bit-exactness and IEEE-754 safety:** Keep DF-I `double` biquads in `DspStage`, never enable `-ffast-math` or `-ffinite-math-only`, and prove bit-for-bit parity against `dsp-compiler/verify-*.py` and `dsp-core` unit tests.
4. **Keep `install/test-render.sh` and `install/dev-unit/test-*.sh` green at every commit.**

---

## Phase 1: Web Control Backend, Applier & Systemd Isolation (Zero Audio-Path Risk)

**Goal:** Eliminate `journald` SD-card spam, cut collector `fork()`/`exec()` churn by ~80%, eliminate reload transfer overhead, fix `PathChanged=` trigger races, reduce live-EQ apply latency/wear, and confine web/apply CPU usage to CPU 0 away from RT audio cores.

### 1.1 `web-control/usb16x16-web` (`1.11.0` → `1.12.0`)
- **Silence routine poll logs (`Handler.log_message`):** Suppress `200`/`304` access logs for `GET /api/meters`, `GET /api/monitor`, `POST /api/monitor`, and `GET /api/apply/status` (keep `4xx`/`5xx`, auth failures, and all `/api/apply/*` state mutations). Stops >43,200 journal lines/hr per idle tab.
- **Cut collector `fork()`/`exec()` spawns (~79/min → ~14/min):**
  - Merge `APPLY_UNIT` into the single `systemctl is-active` batch call in `collect_slow()`.
  - Read `/sys/class/thermal/thermal_zone0/temp` directly (fallback `vcgencmd measure_temp`), and throttle `vcgencmd get_throttled` to every 30 s.
  - Check sysfs `/sys/class/net/<iface>/ptp` & `device/ptp` *before* `ethtool -T` in `interface_has_phc()`, and cache PHC availability per `(iface, ifindex)` (60–300 s TTL).
  - Read `eth0` IPv4 address via `fcntl.ioctl(SIOCGIFADDR)` with fallback to `ip -o -4 addr`.
  - Throttle `collect_owner()` (`journalctl -u usb16x16-dante.service`) to 30 s when fresh (10 s only while waiting for the first `OWNER` line after startup).
- **Eliminate uncached collector/monitor disk reads:**
  - Cache `apply_state()`, `read_live_status()`, `read_port_state()`, `read_monitor_limits()`, and `dante_profiles()` by `(st_mtime_ns, st_size, st_ino)` / directory mtime.
  - Cache `socket.gethostname()` once and avoid double `read_monitor_status()` inside `monitor_control()`.
- **HTTP server & static asset delivery:**
  - Add in-memory static cache keyed by `(path, mtime_ns, size)` storing `(raw, gzip, etag)`; send `ETag` + `Vary: Accept-Encoding` + `Cache-Control: no-cache`, handle `If-None-Match` → `304 Not Modified`, and serve gzip when accepted (~431 KiB → ~138 KiB first load, 0 B body on reload).
  - Set `TCP_NODELAY` on accepted sockets (eliminates Nagle + delayed-ACK latency on knob `POST`s), raise `request_queue_size = 32`, and bound concurrent connections (e.g., semaphore cap `24` + 15 s idle timeout) so multiple clients cannot exhaust `TasksMax=64`.
  - Use compact JSON `separators=(",", ":")` and cache serialized `/api/health` and `/api/meters` bytes (keyed by snapshot ref/role and `(st_mtime_ns, idle_stages)`).
- **`MonitorStore` efficiency:**
  - Replace `json.loads(json.dumps())` deep copies with a lightweight `_copy_monitor_state()` helper.
  - Skip tmpfs/SD writes and `seq` bumps on no-op `POST /api/monitor` (e.g. dragging against `max_db` / `-60.0` stop when already adopted).
  - Replace the 2 Hz idle polling loop in `MonitorStore.run()` with an event-driven `threading.Event` once `run_written` is `True`.
  - Pre-compile module-level regexes for monitor state/limits/status parsing.

### 1.2 `web-control/usb16x16-apply` (`1.12.0` → `1.13.0`) & Path/Service Units
- **`usb16x16-apply.path`:** Change `PathChanged=/var/spool/usb-aoip/inbox` → `PathExistsGlob=/var/spool/usb-aoip/inbox/*.request` to eliminate premature triggers on multi-rate `.dsp` uploads and prevent missed backlogs after `drain()` exits a restart request.
- **`usb16x16-apply` live-EQ & settle efficiency:**
  - Add direct `preset_row(name)` lookup in `live_target()` instead of hashing all installed `.dsp` files via `self.table()`.
  - Memoize `binary_knows_monitor(path)` per process (avoids 6–7 multi-MB reads during 6-rate preset install).
  - Cache `DanteApplier.identity()` binary SHA-256 by `(path, mtime_ns, size, ino)` in `STATE_DIR/identity-cache.json`.
  - Skip `fsync` on non-terminal `step()` progress writes to `current.json` (keep `os.replace` atomicity; keep `fsync` on `finish()` and all config/artifact writes).
  - Reduce `LIVE_POLL_S` from `0.1` to `0.05` s.
  - Batch `ActiveState,InvocationID` into one `systemctl show` call in `check_owner()`, reuse the final `log` list in `verify()`, batch `systemctl is-active` calls in `collect_bundle()`, and honor `USB16X16_STACK` before calling `systemctl is-enabled`.
  - Prune old `receipts/` files (>24 h while retaining at least the newest 100) to prevent unbounded `scandir` growth.
- **Systemd RT isolation:**
  - `web-control/usb16x16-web.service`: add `AllowedCPUs=0`, `CPUQuota=50%`, `LogRateLimitIntervalSec=30s`, `LogRateLimitBurst=100`.
  - `web-control/usb16x16-apply.service`: add `AllowedCPUs=0`, `CPUSchedulingPolicy=batch`, `CPUWeight=10`, `CPUQuota=50%`, `MemoryMax=256M`, `TasksMax=32`.
  - Update `install/install.sh` (`render`), `install/test-render.sh`, and `install/dev-unit/{access.sha256,install-access.sh,test-access.sh}`.

**Verification:** `python3 -m unittest discover -v -s web-control -p 'test_*.py'`, `bash install/test-render.sh`, `bash install/dev-unit/test-access.sh`.

---

## Phase 2: Web UI, Phone Control Room UX, EQ/Compiler Perf & Accessibility (Zero Audio-Path Risk)

**Goal:** Make Control Room rock-solid on phones (including `--open-monitor`), eliminate EQ drag main-thread stalls, cut DOM thrashing on knob/meter/filter updates, and close open accessibility & audit items.

### 2.1 Phone Control Room Ergonomics & Safety (`web-ui/style.css`, `view-control.mjs`, `ui.mjs`, `app.mjs`)
- **Responsive room overview (`<640px`):** Replace the `cqw`-shrunk room map (~10×11 px `S`/`M` buttons on a 375 px phone) with a clean 2-column touch-friendly speaker grid (≥40–44 px `S`/`M` targets) on narrow screens.
- **iOS negative dB entry:** Replace `inputmode="decimal"` on signed dB inputs with text/sign-capable entry (`inputmode="text"` with numeric validation, and optional negative auto-interpretation on strictly ≤ 0 dB monitor level/limit fields if typed unsigned).
- **Touch targets & safety:**
  - Apply touch-friendly 44 px targets automatically under `@media (pointer: coarse)` (solving `Larger controls` being unreachable in `--open-monitor` mode).
  - Remove `.cr-controls` `max-width: 132px` on narrow viewports; separate `Ref`/`Set` visually from `Mute` so a mis-tap cannot jump volume unexpectedly.
  - Add a 5 px drag dead-zone on the rotary knob (preventing tap-to-focus jitter) and press-and-hold auto-repeat on `−`/`+` step buttons.
  - Keep `.cr-trim-name .muted` (`"plays at …"`) visible on mobile; un-sticky `.topbar` on narrow viewports; hide `"Keyboard shortcuts"` button on touch-only (`@media (hover: none) and (pointer: coarse)`) devices.
  - Fix EQ mobile layout: don't shrink `.eq-node` below 22 px on narrow screens; wrap `.eq-chips` to `repeat(8, minmax(0, 1fr))` below 600 px.
- **Instant Control Room startup & wake:** Trigger `refreshMonitor()` immediately in `pollHealth()` when `tab === 'control' && monitorOffered(next) && !monitor` (eliminating the 500 ms loading flash) and on `visibilitychange` alongside `pollMeters()`. Add an in-flight guard on `pollHealth()`.

### 2.2 EQ & Live-Compile Fast Path (`web-ui/app.mjs`, `model.mjs`, `backend.mjs`, `view-outputs.mjs`)
- **Debounce compilation before `compileDraft()`:** Move the 150 ms debounce ahead of `compileDraft()` in `scheduleLive()` with a monotonic revision guard (drops out-of-order async compiles; eliminates synchronous full compile + 3× pure-JS SHA-256 + ~550 `JSON.stringify` calls per `pointermove` pixel).
- **Skip redundant hashes in `compileOtherRates()`:** Only compute `.artifact` for alternate rates rather than running 15 unused SHA-256 hashes.
- **100× faster `drawEq()` and thumbnails:**
  - Precompute `{f, cos1, cos2, sin1, sin2}` once per sample rate for the 201 EQ chart points and 29 thumbnail points.
  - Compute per-band biquad `{B, D}` once per non-flat enabled band (`gainDb !== 0`), sum per-band arrays for the total curve, and reuse the path string for fill + stroke.
  - Keep the static EQ grid in its own `<g>` (only rebuilt on `ResizeObserver`) and throttle `drawEq()` drag updates via `requestAnimationFrame` (removing duplicate `getBoundingClientRect()` reads).
  - Pass `runningRate(health)` into `bandResponse()` / `eqResponse()` instead of hardcoded `48000` Hz.

### 2.3 Targeted Rendering, Meters & Accessibility (`web-ui/`)
- **Control Room knob & poll fast path:** Skip `renderControl()` in `refreshMonitor()` when `effective.seq`, `limits`, `topology`, and `overlay` are unchanged; fast-path patch the dragged card (`--rot`, `.cr-level`, `.cr-state`, `aria-value*`, 31 LED classes) inside `rAF` during drag and morph on release.
- **Meter pipeline:** Trigger `requestAnimationFrame(() => drawMeters())` immediately when `pollMeters()` resolves (removes 100 ms lag), cache meter DOM refs per render, dirty-check silent channels, and animate bars/holds with GPU `transform` instead of `clip-path`/`bottom`/`left`.
- **In-place updates instead of full `innerHTML` rebuilds:** Patch `#log-filter`, `#export-name`, and EQ arrow-key nudges in place.
- **Accessibility & open audit fixes:**
  - Remove `role="status"` from `.cr-peak` (`view-control.mjs:64`) so 10 Hz peak updates stop flooding screen readers.
  - Fix `focusKey()` (`app.mjs:746`) to preserve focus across `<select data-f>`, `<input data-m>`, and `[data-ptab]`; restore focus when closing `#eq-dialog`; default focus in `danger: true` confirm dialogs to `Cancel`.
  - Add `PageUp`/`PageDown` (±3 dB) and `Home` (min) keyboard support on the Control Room knob; add `role="cell"` to bass matrix data cells (`view-bass.mjs:58`).
  - Add missing `current.kind === 'rate'` branch in `applyLine()` (`backend.mjs:679`) and replace Mac-specific `'host-follow'` wording (`backend.mjs:671`).
  - Update `piStore.save()` / `remove()` to update local cache instead of N+1 re-fetching every preset.

**Verification:** `node --test web-ui/*.test.mjs`, `node --test dsp-compiler/*.test.mjs`, `bash install/test-render.sh`, `bash install/dev-unit/test-access.sh`.

---

## Phase 3: Wi-Fi Guard Band-Toggle Recovery & Service Hygiene (Zero Audio-Path Risk)

**Goal:** Automatically recover from the 2026-12-10 5 GHz `ASSOC-REJECT status_code=16` failure mode, keep management services on CPU 0, and fix stale governor service ordering.

- **`gadget/usb16x16-wlan-guard`:** Add a rate-limited band-toggle escalation (`band=a` → `band=bg` → connect to clear AP steering/station state → `band=a`, e.g. at most once per 30 min) after driver reload fails on a `band=a` profile, with unit tests in `gadget/test-wlan-guard.sh`.
- **Unit hygiene:**
  - Add `CPUAffinity=0` to `gadget/usb16x16-wlan-guard.service` and `gadget/usb16x16-wlan-keepalive.service`.
  - Fix `gadget/usb16x16-governor.service` `Before=` to `usb16x16-dante.service usb16x16-statime.service usb16x16-aes67.service`.
- **Installer integration (`install/install.sh`):** Optionally install persistent `wifi.powersave = 2` NM drop-in and opt-in `WLAN_GUARD=1` (keeping `development-unit.conf` byte-for-byte compatible with `install/test-render.sh`).

**Verification:** `bash gadget/test-wlan-guard.sh`, `bash install/test-render.sh`.

---

## Phase 4: DSP Core & Dante Owner C++ Optimizations (Audio-Path Candidate — Bit-Identical + Benchmarked)

**Goal:** Substantially lower DSP/bridge CPU time and tail `gap_us_max` jitter (creating huge headroom for 96 kHz and future 0.5 ms `USB_PERIOD`), while remaining 100% bit-identical to the point of record.

> **Important repo invariant:** `dante/owner/point-of-record/` holds the pinned accepted `bb3cd6ca` sources; CI also checks `idle-phase.patch` against `dante/owner/main.cpp` and `stage-owner-{monitor,idlephase}.sh` against `owner-*.sha256`. Before modifying `dante/owner/` or `dsp-core/src/bridge_core.cpp`, decouple the historical `stage-owner-monitor.sh` / `stage-owner-idlephase.sh` scripts to read their historical baseline from `dante/owner/point-of-record/` (or keep them verifying the pinned point-of-record) while `dsp-core/` and `dante/owner/` advance cleanly as the next candidate.

### 4.1 `dsp-core/` (`include/usb16x16/bridge_core.hpp`, `src/bridge_core.cpp`, `CMakeLists.txt`)
- **Block-major `DspStage::process()`:** Process in fixed L1d-friendly planar tiles (64 frames), keeping DF-I `double` biquad coefficients/states in registers across the tile, saving `inputs_[chain]` once per tile, hoisting `if (folding)` out of the frame loop, replacing `(write + 1) % delay` with branchless wrap / contiguous block copies, and skipping `run_chain` on empty chains.
- **Steady-state `MonitorGains::process()`:** Track `ramping_`; when steady-state, process frame-outer / channel-inner for contiguous NEON vectorization and skip `update_rest()`.
- **Cache-line isolation & conditional `seen_` stores:** Add `alignas(64)` between control-written and audio-written atomics in `DspStage` and `MonitorGains`; only store `seen_` when `published != last_seen_`.
- **Inline sample converters:** Inline `s32_to_float`, `float_to_s24`, `pack_s24le`, `unpack_s24le`, and add direct `float_to_s32_top24` (eliminating cross-TU per-sample calls and double-clamping).
- **`AudioRing` & `FarrowResampler`:** Replace per-frame `memcpy` + `% capacity` with 1–2 contiguous wrap-split `memcpy` calls; hoist the 4 source row pointers outside the 16-channel inner loop.
- **Compiler flags (`CMakeLists.txt` + candidate build script):** Add `-O3 -fno-math-errno` (and `-mcpu=cortex-a76 -flto -DNDEBUG` on Pi 5 aarch64 builds; never `-ffast-math`).

### 4.2 `dante/owner/` (`dsp_path.hpp`, `servo.hpp`, `monitor_ctl.hpp`, `meter_tap.hpp`, `main.cpp`)
- **`dsp_path.hpp`:** Use inline `s32_to_float` (`static_cast<float>(x) * 0x1p-31f`) and direct `float_to_s32_top24` (no 3-byte pack/unpack round-trip).
- **`servo.hpp`:** Replace `std::sort` in `DepthFilter::finish()` with two `std::nth_element` calls ($O(N)$ interquartile mean, exact same result).
- **`monitor_ctl.hpp`:** Add `status_dirty_` gate in `MonitorControl::poll()` so idle 10 ms polls perform zero heap allocations and zero status string rebuilds.
- **`meter_tap.hpp`:** Check `sequence()` before seqlock `read()`, compute `10.0 * std::log10(mean_square)` without `std::sqrt`, and format into a reusable buffer instead of allocating a fresh `std::ostringstream` at 20 Hz.
- **`main.cpp`:** Frame-outer `read_gadget()` / `write_gadget()` (+ `memset` for silent primes); reuse `returned` as `now` across lines 2560/2570; skip meter timing `now_ns()` calls when `usb.meters == nullptr`; guard `observe_peaks`/`observe_holes` with `if (received > 0)`; reuse `PitchControl`'s open `snd_ctl_t*` for 100 ms rate checks instead of `snd_ctl_open`/`close` 10×/s; pad `Telemetry` cache lines and default `--stack-prefault 64`.

**Verification (off-Pi):** Full C++ unit tests (`ctest`, all `dante/owner/*_test.cpp`), all `dsp-compiler/verify-*.py` bit-exact harnesses (`verify-run`, `verify-tone`, `verify-response`, `verify-crossover`, `verify-clip`, `verify-monitor`, `verify-fold`, `verify-sets`), `test_soak_reference.py`, and before/after `usb16x16-dsp-offline --bench` benchmarks. **Pi acceptance:** Stage candidate binary, run 4 × loaded 800-impulse runs + 600 s soak before replacing `bb3cd6ca`.

---

## Phase 5: Hardware, Network & Latency Experiments on Pi 5 (Gated, One Variable at a Time)

Each item below touches the live audio/network/USB path on `audio-dev` and requires hardware measurement + rollback plan before acceptance:

1. **DSCP QoS & Ethernet NIC hygiene (zero binary changes):**
   - `nftables` postrouting DSCP rules on `eth0` (PTPv1 → DSCP 56/CS7, Dante media → DSCP 46/EF) so the Netgear GS305EP's `802.1p/DSCP` mode protects audio & clock over SSH/Controller traffic.
   - Persistent `ethtool --set-eee eth0 eee off`, `net.core.rmem_default=1048576` / `rmem_max=4194304`, and `ethtool -C eth0` coalescing audit.
   - Verify HW PTP timestamps at 44.1 / 88.2 / 96 kHz + `PTP_SANDBOX=1`, then consider defaulting `PTP_TIMESTAMPS=auto` in `install.sh`.
2. **4-core CPU partitioning & persistent IRQ pinning:**
   - Persistent IRQ pinning service (CPU 0: OS/web/Wi-Fi/apply/`tcpdump`; CPU 1: `eth0` + `1000480000.usb` IRQs + `usb16x16-statime` at `SCHED_FIFO 50`; CPUs 2–3: `usb16x16-dante.service`).
3. **USB gadget `req_number` sweep (`6` and `8` on `bInterval=1`):**
   - Test against repeated-open fault test (`opens.sh`) to eliminate residual open-time `playback_faults` (`-EPIPE`).
4. **0.5 ms `USB_PERIOD` latency experiment (`24` @ 48 kHz / `48` @ 96 kHz):**
   - Target **~1.0–1.5 ms lower RTL** (~9.3–9.8 ms at 48 kHz) leveraging the already-active `bInterval=1` gadget + Phase 4's faster DSP.
5. **Inferno & `startcheck` improvements:**
   - Tune `startcheck.conf` (`SETTLE=30`, `WINDOW=5`) to cut bad-start recovery from 65 s to ~40 s.
   - Experiment: stagger Inferno's 4 TX flows in `flows_tx.rs` (`bootstrap_next_ts`) to target the ~1-in-3 bad-start root cause, and evaluate tightening `CLOCK_OFFSET_NS` (`-500_000` ns) under HW PTP if pursuing sub-1 ms Dante latency.
6. **Kernel patch forward-port:** Port `uac2-rate-request` past `6.18.49` to unblock newer RP1 `macb` and `brcmfmac` fixes.
