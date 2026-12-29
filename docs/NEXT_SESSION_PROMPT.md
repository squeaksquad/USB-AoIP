# Next-session pickup prompt

## Start here — 2026-12-29

Web is **1.24.0** (System has a "Dante devices follow" switch). The Pi's following is
**off** and `DanteSwitcher.app` on the Mac controls the rate, with MHLink as the main
device: the handoff's 2026-12-29 entry. This replaces what the 2026-12-20 section
below says about `USB_AOIP_DANTE_FOLLOW_USB=1` and keeping the app quit.

## Earlier — 2026-12-20

Read the 2026-12-19 / 2026-12-20 entry at the end of [the handoff](../PROJECT_HANDOFF.md).
The installed stack on `aoip` (`audio-dev`) is owner `3fc13d28` (−96 dB floor,
VSN1R live-verified), web **1.23.0** (SSE `/api/monitor/events`, 20 Hz meters,
System sample-rate switcher via `POST /api/apply/rate`, hardened
`rate_control.py`, Control Room stays on screen during rate restarts), and
applier **1.19.0**. `Dante Stereo` is now on unused Pi RX 17–18 ← `D2USB-6152f1`
CH1–2 (buzz resolved; RX 1–16 loopback intact). `USB_AOIP_DANTE_CLOCK=dante`,
`USB_AOIP_DANTE_MANAGED="001dc11d27dc0000 001dc1fffe6152f1"`, and
`USB_AOIP_DANTE_FOLLOW_USB=1` are enabled in `/etc/usb-aoip/web.env` (keep
macOS `DanteSwitcher.app` quit so two controllers never fight). Automatic USB
rate following is verified across **all four rates (44.1, 48, 88.2, 96 kHz)**
with `FF-PULSE-16-DX` (`MADI 96k Frame` enabled) and ULN-2 (`Edge MADI 2`,
`Native | Long`) tracking 1× ↔ 2× automatically with zero hum.

1. **Overhead ADAT at 2× (if needed):** The RME Fireface UC (feeding overhead
   channels via Ferrofish ADAT) uses ADAT S/MUX; verify overhead monitoring at
   88.2 / 96 kHz if mixing in immersive at 2×.
2. **Optional polish / packaging:** Re-pin `install/dev-unit/access.sha256` if
   updating the dev-unit bundle, and complete the clean from-scratch installer
   validation below (`docs/install/TO-VERIFY.md` 24–30).

## Earlier — 2026-12-19

Read the 2026-12-19 entry at the end of [the handoff](../PROJECT_HANDOFF.md).
The installed owner is now 3fc13d28 with the −96 dB floor, web 1.21.0
and applier 1.18.0. Remote rate writes and USB following remain disabled.
The recent playback check was at 48 kHz only.

1. Trace the suspected Dante Stereo return loop first. Keep Computer selected
   until the far-end routing is understood. Confirm an independent source and
   unused receive pair with the operator before changing subscriptions.
2. Before any live rate test, confirm the clock chain, managed IDs, supported
   rates, routing and a single rate controller. Get explicit authorization
   for disruption. No live sync test has been run.
3. Clean installer validation below is still outstanding.

## Earlier baseline — USB 32 x 32 accepted (2026-12-14)

The development unit `audio-dev` runs 32 x 32 on the dwc2 frame-wrap kernel
(1d30ad4a) with the 20 ms IN close guard, owner e30b5639, applier 1.17.0 and web
1.17.1 (the page says 32 x 32). Every rate's battery passed and the operator
accepted it (handoff's ACCEPTED entry of 2026-12-14; rollback order in the
INSTALLED entry). The page's checks on 1.17.1 are complete: Apply, a live edit,
32-entry maps, and all five System actions including a reboot (handoff, the two
CHECKED entries at the tail). Left at 48 kHz on the preset "Immersive with UDH".

The from-scratch installer carries 32 x 32 (default 32, 16 the stock-kernel
option; Mac-tested only, `docs/install/TO-VERIFY.md` 24-30 owed on a Pi): that is
the next piece of work, below.

The dwc2 fix was sent upstream on 2026-12-14 18:51 UTC (Message-ID
`<20261214185119.58929-1-bryan.dimaio@gmail.com>`; handoff DONE entry). If a
maintainer replies, `docs/upstream/dwc2/REPLY-PROMPT.local.md` (gitignored, on
the Mac only) is the prompt for handling it. The sections below are history.

## Next — the from-scratch installer on a second SD card in the same Pi

There is no second Pi. The test is: power `audio-dev` off, take its card out
and keep it untouched (it is the whole rollback: put it back and power on),
and run `docs/INSTALL.md` from a blank card in the same Pi. Goal: TO-VERIFY
items 8-10 and 24-29 (the whole install, at the default `USB_CHANNELS=32`, then
the switch to 16 and back), and the battery at the end if it gets that far.
Nothing about this is measured yet; the installer has never run on a Pi.

What differs from every earlier session, and must be handled:

- **Not `audio-dev`.** Give the card its own hostname in Raspberry Pi Imager
  (e.g. `aoip-fresh`) and use its own SSH alias: a new card has a new host key,
  so `-o HostKeyAlias=audio-dev.local` fails by design. Its address on Wi-Fi
  comes from DHCP (`aoip-fresh.local`); eth0 gets whatever `AUDIO_IF_SETUP`
  says. The sudo password is the one set in Imager, not the 1Password item for
  `audio-dev`: the operator makes a new item (e.g. "USB-AoIP fresh card
  sudo") and the session reads it with `op` the same way.
- **Same hardware, same identity.** `USB_SERIAL` and `DANTE_DEVICE_ID` derive
  from this Pi's serial and MAC, so the fresh card presents as the same device
  to the Mac and to Dante Controller as `audio-dev` did (only one card runs at
  a time, so no collision). The Pulse's subscriptions may or may not follow:
  check Dante Controller, and redo them if not (`history/installers/dante/service/install-dante-name.sh`
  header has the command); note which.
- **Kernel.** Imager's Raspberry Pi OS Lite (trixie) ships a newer kernel; the
  installer installs `6.18.34+rpt-rpi-2712` beside it and stops (INSTALL.md
  section 4, step 1; how the Pi chooses among kernels is unverified, TO-VERIFY).
  Both the source package and `linux-image-6.18.34+rpt-rpi-2712` were still on
  archive.raspberrypi.com on 2026-12-14. At 32, `install` then runs
  `build-kernel` (1-2 h on the Pi 5, a control build that must give ccc574ea,
  then the patched one 1d30ad4a): run it inside `tmux` or `nohup`, so an SSH
  drop does not kill it. Expect the Pi to be busy and hot; it is not on duty.
- **No root shortcuts.** None of `audio-dev`'s NOPASSWD helpers
  (`usb-aoip-close-trace`, `usb-aoip-tryboot`, `setup-usb-aoip-32`) exist on
  the new card; `install.sh` itself asks for sudo. Use `request_secret` or `op`
  per the operator's rules.
- **Measuring.** The Mac harness finds the device by name (`USB-AoIP`), and
  `dante/measure-candidate.sh` reaches the Pi as `bdimaio@169.254.92.97`:
  set `USB16X16_PI=user@aoip-fresh.local` and `USB16X16_PI_KEYALIAS=` the
  alias the new card's key is recorded under (default `audio-dev.local`). Evidence goes in
  `outputs/latency/fresh-install-<UTC>/`. The battery figures to compare with
  are `audio-dev`'s ACCEPTED entry (48 kHz 506, 96 kHz 916, 44.1 492, 88.2 888).
  The far loop is 8 channels wide: every soak needs `USB16X16_LOOP_CHANNELS=8`,
  or it judges unlooped channels and fails. The script's "xrun lines" count
  includes NETRING `underruns=0` lines; read the lines before calling it a fault.
- **Record everything as found**, against TO-VERIFY's item numbers, and fix the
  installer on the Mac (tests: `install/test-render.sh`, `install/test-kernel.sh`)
  rather than by hand on the card, so the next run is clean.

When done: power off, put `audio-dev`'s card back, power on, and confirm it is
as before (start check ok, kernel #2 the dwc2wrap image, the Mac sees 32 x 32).

## Earlier — USB 32 x 32: two causes found, both fixes waiting on the operator

**Update 2026-12-14 13:45 UTC.** Both fixes PASSED on hardware (handoff's last three
entries). Fix (2) ran by tryboot (`/usr/local/sbin/usb-aoip-tryboot dwc2wrap reboot`,
passwordless; any reboot returns to the stock kernel): 96 kHz reads 680 at 32 channels,
88.2 reads 663, one level per open. Next: how to carry the kernel fix; the owner /
wrapper installer half; the battery on the fixed kernel.

**Update 2026-12-14 12:15 UTC.** Fix (1) PASSED on hardware: 160 opens on close20,
no fault (handoff's last entry); the installer now pins it. Fix (2): the kernel and
`tryboot-dwc2wrap.sh` are staged in `~/usb-16x16-work/dwc2wrap/`; run it as root
with `reboot`, confirm, then `run2.py OUTDIR 88200|96000 40 hb624 close20`.

**Update 2026-12-14 06:10 UTC.** Read the handoff's last four entries and
`outputs/latency/usb32-closes-20261213/README.md`. 261 opens overnight, nothing
installed, studio restored at 48 kHz. (1) The playback -32 after a close is the
delayed IN expiry burst, confirmed on a trace: 7 slow Mac closes (252–263 ms),
7 faults, none elsewhere. Fix: the IN close guard at 20 ms
(`uac2-in-close20-6.18.34.patch`, u_audio 562792bd, built in
`~/usb-16x16-work/in-close20-v7YI6m`), not yet on hardware: install the
close-trace table first (evidence `usb-aoip-close-trace` 2e521a20 with
`install-close-trace.sh`, one sudo), then `run2.py OUTDIR RATE OPENS` with the
module choice added. (2) The 8-sample step at 88.2 / 96 kHz is dwc2 dropping two
microframes each way at the first 2.048 s frame-number wrap of a high-bandwidth
stream; fix `dwc2-isoc-frame-wrap-6.18.34.patch`, kernel built and staged in the
evidence's `kernel-dwc2wrap/` (control byte-identical to the running image), tryboot
plan there. Operator decides. Then the owner / wrapper half of the installer
(`install/dev-unit/USB32.md`) and the battery.

## Earlier pickup — playback underrun during delayed Mac close

**Update 2026-12-13 02:32 UTC.** Read the last two handoff entries and
`outputs/latency/usb32-cancel-only-20261213/README.md`. Cancellation-only
`uac2-in-cancel-6.18.34.patch` on plain hb624 (0e914bed) passed 20 closes
at 48 kHz, 353–354 samples, 80 IN cancellations and no extra return flow.
Prefer this candidate for further testing. No 251 ms input teardown this
time. The 77 ms stop on open 7 had its long wait before IN abort and
the big expiry burst was on OUT. The original -32 remains unproven.
A discriminating run would catch a delayed IN close and the next start
on cancellation only. Coordinate downtime first. Restored at 48 kHz,
check ok. Nothing installed.

**Update 2026-12-13 02:05 UTC.** Read the last two handoff entries and
`outputs/latency/usb32-in-close-live-20261213/README.md`. Guard d762b10b
at 48 kHz passed 20 closes including one 255 ms Mac stop. All 80 IN
cancellations present, zero extra return flows, zero playback faults.
353–355 samples, no block-late start. No expired-request burst on that
slow close. It was the last open. Historical cause still unconfirmed.
The evidence supports skipping cancellations. Consider isolating that
change before retaining the 2 ms silence heuristic. No promotion.
Studio restored at 48 kHz, check ok. Coordinate any further downtime.

**Update 2026-12-13 01:50 UTC.** Read the last handoff entry and
`outputs/latency/usb32-in-close-20261213/README.md`. Experimental
`history/experiments/usb32/uac2-in-close-6.18.34.patch` on plain hb624
built in `~/usb-16x16-work/in-close-Hmv9y0` (u_audio d762b10b, original
usb_f_uac2 9e62451d). No owner change. Skips canceled IN requests and
protects running playback against stale expiries after 2 ms without
success. Synthetic delayed bursts passed. No hardware proof, no install.
Coordinate downtime before any trial. Use temporary staging, leave loader
pins alone, capture a slow Mac close with IN statuses and check the next
anchored start. A real midstream gap may also trigger silence.

**Update 2026-12-13 01:32 UTC.** Read the last two handoff entries and
`outputs/latency/usb32-anchor-close-20261213/README.md`. Both idle -32s
coincide with 251 ms from Mac IN abort to input manager deinit. The
owner had already re-primed to 96 in both cases. No first-pull decision
or long wake gap explains the loss. A bounded 20-close run at 48 with
unchanged e30b5639 had no fault. Four canceled IN requests explain the
ordinary 24-frame flow. A burst of expired IN callbacks during delayed
teardown could drain 96, still unconfirmed. Keep the anchor. Next useful
evidence is a frozen gadget trace on an actual slow close, with operator
coordination for downtime. No fix built. Studio restored at 48 kHz,
check ok. Prior latency work below.

## Earlier pickup — Mac first impulse callback at 88.2 kHz

**Update 2026-12-13 01:20 UTC.** Read the last two handoff entries and
`outputs/latency/usb32-anchor3-20261213T003854Z/README.md`. `--prime-anchor` now corrects the outgoing landing for
the return anchor's remainder (candidate e30b5639, development line, not
installed): 48 kHz 353–354, 44.1 kHz 347–348, 96 kHz 642–644, no late
open in 33. Not exact as 368 was; the last sample is the correction's
rounding. Open: a gadget playback underrun just after a close, twice in
five owner starts with the anchored return and never with the constant
drop; one 44.1 open at 330 with the first form, not located; the 96 kHz
late phase still not met; 88.2 and 16 channels not run; no battery.
`/dev/shm` on the Pi is at 73% with root-owned owner logs (copies on
disk); a flow trace at 44.1 is about 150 MB, at 48 and 96 under 1 MB.

**Update 2026-12-12 23:50 UTC.** Read the last two handoff entries and
`outputs/latency/usb32-anchor-20261212T230759Z/README.md`. `--prime-anchor` is built (candidate 01ee5956, development
line, not installed) and measured at 32 channels: no late open in 33
(48 kHz 351–354, 44.1 kHz 346–347, 96 kHz 643–644); at 44.1 ten starts on
the phase that used to read 395–396 read 346–347. Open on it: the 1–3
sample spread per rate (48 was exact at 368), one gadget playback underrun
between opens at 44.1, the 96 kHz late phase not yet met, 88.2 and 16
channels not run, and no battery. Nine root-owned owner logs sit in
`/dev/shm` (73%, copies on disk); clear them before more flow-trace runs.

**Update 2026-12-12 22:16 UTC.** Read the last handoff entry (FOUND
22:16). The late open at 44.1 and 96 kHz is located from the existing flow
traces: the return's start and the outgoing prime are both taken on the
idle grid and normally cancel; when they land on different ticks the
return queue starts a block deep and tied pitch keeps it. The sum of
frames pulled at the return's start and the first-pair interval in frames
is one period short on every late open (15–16 against 60 at 44.1, 15
against 99–110 at 96) and constant on every good one. Proposed, waiting
for the operator: one option, off by default, that anchors each direction
on its own (return start writes only what the host pulled; outgoing prime
lands at the lead). Not built. It moves the level at every rate, so it is
a new operating point.

**Update 2026-12-12 20:50 UTC.** Read the last handoff entry and
`outputs/latency/usb32-fblow-20261212T202636Z/README.md`. Feedback pair
at 32 channels: 48 kHz 368 on ten opens and 800 loaded, unchanged;
44.1 kHz 352 or 395–396, decided at the prime (first two blocks under
250 µs apart at depth 117–118 read one block late), six opens of ten.
That is the late prime of item 1 below at another rate: `--prime-pair`
is 96 kHz only and `--prime-return` 88.2 only, so a rate-general cure
for the close first pair is the next design question; show it before
building. Still not run: the pair's 16-channel control (needs a 16-channel
mode in `setup-usb-aoip-32-fb`, the operator's password once). Six owner
logs are root-owned in `/dev/shm` (44%).

**Update 2026-12-12 20:24 UTC.** Read the last handoff entry and
`outputs/latency/usb32-startio-20261212T195900Z/README.md`. The start-of-IO
event did not recur: 0 in 24 opens over four fresh 88.2 kHz sessions, 0 in
30 opens on the installed device at 48 kHz. With the reserving harness the
first-impulse event is 0 in 25. The start event stands at 1 in 5 first
opens, unexplained and rare; do not spend audio cuts hunting it unless it
shows again. Back to the open list: the one-flow packet reversal, and the
16-channel control and feedback-pair checks at 44.1 / 48.

**Update 2026-12-12 19:30 UTC.** Read the last handoff entry and
`outputs/latency/usb32-default882-20261212T192258Z/README.md`. With the
reserving build (e14741c9) one 88.2 kHz USB32 first open had a clean
first impulse (append 209 ns) and a different event: +40 samples between
callbacks 0 and 1, HAL overload 54 ms after IOWorkLoopInit, a matched
40-frame zero run on ch2–8. It is at the start of IO, not in the harness
callback. Next: how often it happens (first opens after a rate change
against later opens) before anything is changed. `/dev/shm` is clear
(7%); older owner logs are in `~/usb-16x16-work/owner-shm-archive/`.
The "six root-owned logs" note below no longer applies.

**Update 2026-12-12 18:31 UTC.** Read the last handoff entry and
`outputs/latency/usb32-span882-20261212T175847Z/README.md`. Six first
opens at 750 ms: the unreserved first timestamp append takes 224–250 µs
on the audio thread (period 362.8 µs), the reserved one under 1 µs. The
+80 event did not recur, so the link to it is consistent and not shown.
Since 18:50 UTC `measure` reserves by default (app e14741c9, opt-out
`--no-reserve-impulse-times`), checked on the installed device at 48 kHz.
The feedback-pair gadget now starts without a password:
`sudo -n /usr/local/sbin/setup-usb-aoip-32-fb start hb624 4`. Six
root-owned owner logs are left in `/dev/shm` (76%); remove them first.
Still open: the one-flow packet reversal
below, and the 16-channel control and feedback-pair checks at 44.1 / 48.

**Update 2026-12-12 17:20 UTC onward.** Read the latest handoff and
`outputs/latency/usb32-mark882-20261212T172101Z/README.md`. With the
lead-in moved to 750 ms, the first impulse callback lasted 827.792 µs.
The next callback reported +80 samples both ways. The gadget and
return traces matched. Both 500 ms opens (control and preallocated)
were clean. Allocation remains unproven. The next proposed comparison
is 750 ms fixed with --trace-impulse-timing throughout, alternating
--reserve-impulse-times off and on across fresh rate transitions.
Keep it bounded. Show proposed fixes before building and coordinate
audio interruption. Use Opus 5.5 Medium for implementation.

**Update 2026-12-12 17:02 UTC onward.** Read the final handoff entry
and `outputs/latency/usb32-txholes882-20261212T170221Z/README.md`.
The early 80-frame ch2–8 gap was already present in the USB gadget
read before Inferno. Owner d898b2d7, --chan-holes-out 8 --chan-holes 8
--wait-tx-summary, ordered plugin 15df5101. No catch-up in this open.
Pulse confirmed 1 ms at 88.2 kHz. Three early-gap opens had Mac
CoreAudio overloads 561–565 ms after I/O loop startup. Only the last
has individual outgoing events. Keep the earlier one-flow packet
reversal below separate.

### Original packet investigation

Investigate the intermittent 88.2 kHz return gaps. Start offline with the
saved packets and the exact Inferno build. Keep usage low. Read the final
16:04 UTC entry in `PROJECT_HANDOFF.md` and the evidence summary below
before consulting older notes. The older gadget tasks are background.

- **Evidence** — `outputs/latency/usb32-wire882-20261212T161221Z/README.md`
  and its `timing.txt`, `offsets.txt` and owner log in evidence commit
  `ff495b1b`. Run `python3 outputs/latency/usb32-wire882-20261212T161221Z/timing.py`
  from the main checkout. The two combined.pcap files are local and
  gitignored. The clean comparison is `usb32-wire882-20261212T160437Z`.
- **Observed** — On open 5, channels 2–4 were valid at Pi TX and zero for
  32 frames in the Ferrofish return 128 frames later. Channels 5–8
  returned intact. All four TX flows hit their latest relative send time
  at the same Dante stamp. The affected packet was 556 µs behind its
  median and 190 µs behind the intact packet. Those are Pi capture times.
  The receiver deadline and physical arrival times remain unknown.
- **Next investigation** — Check `dante/SOURCES.lock`, the applied
  `dante/patches/` and the active plugin build. Trace how `flows_tx.rs`
  schedules and sends each flow. Verify the actual Pulse receiver latency
  and distinguish it from the Pi receive queue. Compare the event with
  the clean capture. Explain the proposed fix and a reversible test
  before building. Avoid attributing the earlier uncaptured channels 2–8
  gaps to this cause without evidence.
- **Starting state** — Studio restored at 16:19 UTC to USB 16 × 16,
  Dante 32 × 32, 48 kHz, check ok with zero restarts. Recheck before
  live work. Owner dd87533a with `--prime-return` and feedback pair
  a1fcd6ab on hb624 are experimental only. Keep the installed baseline
  intact. On-Pi capture can disturb playback. Keep transfers on Wi-Fi,
  limit diagnostics and restore 48 kHz after any test.

## Historical notes


> **Layout note, 2026-11-10.** The repository was laid out for packaging
> (handoff entry of that date; `work/MOVED.md`, `EVIDENCE.md`). Paths in the
> current section below are the new ones; the Pi's staging directory
> `~/usb-16x16-work` still mirrors the old layout. The work in hand is the
> packaging: workstream 1 (layout) done, 2 (a from-scratch installer) and
> 3 (web UI and access) to come. The audio-path state below is unchanged.
>
> **2026-11-13.** All three workstreams are merged. The Pi runs web 1.7.0 and
> applier 1.9.0 (ACCEPTED that day, `install/dev-unit/`); the installer for a
> fresh unit has still not run on hardware (`docs/install/TO-VERIFY.md`).
> `outputs/` is a nested clone of the evidence repository: never check out a
> commit that tracks `outputs/` in place (CLAUDE.md, working rules).
>
> **2026-12-05.** Open monitor access is ACCEPTED and merged to `main`
> (squeaksquad/USB-AoIP#16, 4b3c03b): the Pi runs web 1.10.0 (63b8a922)
> with `--open-monitor` in `/etc/usb-aoip/web.env`, so anyone on the network
> gets the Control Room without a login and nothing else; operators use the
> page's Sign in link. Applier 1.11.0 and the units are unchanged, the audio
> path was not touched. `docs/web/ACCESS.md`, "Open monitor access"; the
> handoff's three entries of that date. The operator loaded a preset with a
> monitor controller that day, so the Pi is no longer running direct: read
> it back. Left as they are, cosmetic: the unsigned page shows every tab for
> a moment before the device answers, and some of its service-down notices
> point to "System". The evidence repository is pushed to f95faa9. The loop
> still carries channels 1 to 8 only: soaks need `USB16X16_LOOP_CHANNELS=8`.
>
> **2026-12-08.** Read back: the Pi is as left on 2026-12-05 (owner
> bb3cd6ca, 48 kHz, preset `dante-immersive-one-sub.dsp` 6a2c8012 with the
> monitor applied, start check `ok`, `NRestarts=0`). The wireless guard and
> the 5 GHz pin are ACCEPTED: seven cuts in 12.5 days, each repaired in one
> to three minutes, the driver reload run once and working. The wlan0 item
> in the open lists below is closed except the access point's own cure.
> Next: `docs/install/TO-VERIFY.md` items 1-7 and 23 on the development unit.

## Earlier USB 32 × 32 experiments — 2026-12-12

This section is the prompt for the next session, as the operator asked for it. What is
installed has not changed since the 2026-12-11 section below, which still describes it.

Use Opus 5.5 Medium subagents, or Sonnet 5.5 High, or even Sol 6.2 Medium as needed.

Read `CLAUDE.md`, then item 6 of the 2026-12-11 section below, then the handoff's entries
from 2026-12-11 21:00 UTC on:

    grep -n '^\*\*\(FOUND\|DECIDED\|MEASURED\|IMPLEMENTED\|CORRECTION\).*2026-12-1[12]' PROJECT_HANDOFF.md

Read in full the FOUND of 22:05-22:20 UTC (the stall and the `starved` rule), the MEASURED
of 23:26-23:40 UTC (`--starve-floor`), and the two MEASURED entries of 2026-12-12
(03:05-03:48 and 03:59-04:21 UTC). They are the starting point.
`docs/design/dante/TIED_PITCH_DESIGN.md` is the tied-pitch design.

**2026-12-12 15:16 UTC.** Read the latest MEASURED in the handoff.
The off-by-default --prime-return owner dd87533a with the hb624 feedback
pair a1fcd6ab reduced 88.2 kHz short-open spread to 658–659. Loaded
800 held 658. Compare the prior 657–749 set. Keep this experimental.
It assumes this Mac's return prefill and start timing. At 96 kHz the
feedback pair alone held 668 for 1800 impulses, with a playback -32
between opens 3 and 4.

**2026-12-12 16:18 UTC.** Read the latest MEASURED and
`outputs/latency/usb32-wire882-20261212T161221Z/README.md`. A new
32-frame gap on channels 2–4 was already zeros in the Pulse return.
The Pi captured valid outgoing samples. All TX flows were unusually
late at that packet. The original ch2–8 events have no capture. Next
check the Inferno TX scheduling and send timing against the receiver
latency before changing USB startup again. A mirrored switch port
would separate Pi egress from arrival without loading the Pi. Capture
runs are diagnostic only. Keep bulk transfers off eth0. The 16-channel
control and feedback-pair checks at 44.1 and 48 kHz remain open.

**Stopped 2026-12-12 05:30 UTC.** Read the last MEASURED first.
Candidate 9ba04b21 adds `--starve-wait38` to the 04:50 options. Fifteen
complete opens on hb624 at 32 / 96, fourteen at 631–632. Open 12 read
665 after a full block at depth 30 triggered `reprime_low`. No empty
wake there. Neither the close-pair rule nor the early stall wait was
exercised. See the trace before changing the floor. The 16-channel
control remains outstanding. Later trace and fractional runs follow.

**OUT trace 2026-12-12 06:02 UTC.** The first 16377 / 16378 pair
expired in all three 96 kHz snapshots. At 48 on 2 x 672 the successful
requests were all 576 bytes. See the handoff and `history/experiments/usb32/OUT-TRACE.md`.
The controller zeroes the failed requests' byte counts.
At 06:13 the span instrument showed 1152 then 0 bytes in each expired
pair at 96 and 672 then 0 at 48. The gadget discarded a payload in both.
At 06:26 the active-rate OUT patch after trace v1 passed all six 672-byte
packets at 48 on 2 x 672. Second open had one discontinuity each way.
Both splits showed the first 16377 delay at 48 without expiry. At 96
the request length stays full and the cause of the expiry is still open.

**Fractional rates, original hb624, eba27765 with both options.**
44.1 kHz at 06:43 UTC gave 351–352 on nine opens, 395 on open 5.
All 800 loaded impulses at 352. No re-prime or return hole.
88.2 kHz at 06:58 UTC gave 627–628 on six opens, 715–718 on four.
Loaded 608 x63 then 616 x737, discontinuities 1 / 1 and 17- and 18-frame
holes on the Inferno return channels 2–8. No 40-frame event. See the
last two MEASURED entries. Installed 16 x 16 back at 48, check ok.

### Where it stands

USB 32 x 32 on the high-bandwidth gadget, candidate owner `eba27765`
(`~/usb-16x16-work/dante-mode/owner/usb16x16-dante-owner-starve`, sources in
`~/usb-16x16-work/owner-tie-src/`), with `--tie-pitch --starve-floor 41`, on the 2 x 624
module (`setup-usb-aoip-32 start hb624`):

- 48 kHz: 368 x100 on ten opens, `daw_timeline` 520.
- 96 kHz: 630 on eight opens of ten, 726 on two; 800 loaded impulses 630 x799; no second
  prime, no storm.

Both options are needed at 96: the floor anchors the level, the tied pitch removes the
zero-run storm. `hb` and `hb16` are the 2 x 672 build, which breaks 32 channels at 48 kHz:
do not measure on them except to study that fault.

### What the operator wants, in this order

1. The late prime. One or two opens in ten at 96 kHz read one gadget period late (726 / 728
   at 32 channels, 762 at 16). All five seen found the lead at 251-254 with the first two
   blocks under 50 us apart; no prime found at 244 or under was late. Read the prime in
   `service_tx` (`dante/owner/main.cpp`: the armed state, `wait_from`, the "ordinary block"
   test, `--prime-drop`) and the handoff's history of it (grep `prime-drop`,
   `anchored a block later`, `idle-phase`). Say what happens in those opens, show the
   operator the fix before building it, then build it behind an option that is off by
   default and test it: 32 / 96 on `hb624`, twenty opens, then 16 channels at 96.
2. The host's stall. Once per open at 96 kHz, 0.7-1.8 s after the prime, the outgoing
   stream stops for two microframes: 24 frames of lead lost, the first impulses 8 low. It is
   there on 2 x 624 and 2 x 672, at any pitch, and is absent at 16 channels. Build an
   instrumented module that logs the OUT endpoint's request lengths and status across that
   second (the start-offset instrument in `history/experiments/kernel/` is the model) and
   say whether the Mac or the gadget does it. Use the same instrument on 2 x 672 at 48 kHz
   to test the guess that a packet of exactly one full transaction (7 frames, 672 bytes) is
   what loses two microframes there. If it is, fix the patch properly so the packet split
   no longer matters.
3. 44.1 and 88.2 kHz on `hb624` with both options: ten opens each, then one 800-impulse
   loaded run each. 88.2 needs the 10 s wait after the switch.

Also locate, if it shows again: one 40-frame zero run in the return (`back_holes=1/40`)
during the 96 kHz session of 04:08 UTC.

Not in scope until the operator says: the service installer, a preset, the full battery,
installing anything on the Pi.

### How to run things

- Helpers from the last session are in `history/experiments/usb32/run/` (`README.md`
  there): `rate32.sh up RATE` / `down`, `holes-opens.sh N IMPULSES`, `setrate.swift`. Copy
  them to the scratchpad and build `setrate`.
- Gadget: `sudo -n /usr/local/sbin/setup-usb-aoip-32 start [1x|hb|hb624|hb16] [REQ]`,
  `rollback`, `status`. It pins module hashes, so a new or rebuilt module needs the
  operator's password once: ask with the secret prompt.
- Candidate owner: build unprivileged on the Pi at `nice 19` with CI's flags, run with
  `sudo -n /usr/local/sbin/usb16x16-dante-candidate start|stop`.
- Owner diagnostics: `--flow-trace` (state changes, irregular blocks and pulls,
  `wait_short` ride-throughs) and `--event-trace` (SERVO lines each second). `--flow-trace`
  does not print a block under 1.5 periods late: the stall shows as the empty wake and the
  `pull_early` about 233 us after it.
- Rates: `dante-sync sync --rate N --interface en7` (`--allow-band-up` going to 2x). Always
  return to 48000 at the end.
- Every run stops `usb16x16-dante` (the studio's audio). Roll back, start the service and
  wait for the start check `ok` before reporting, and say how long it was down.
- The far loop is eight channels wide: judge soaks with `USB16X16_LOOP_CHANNELS=8`.

### Things that will bite

- zsh: `$P:usb-...` upper-cases the variable. Write `"${P}:path"`.
- `rsync` on this Mac has no `--mkpath`; make the directory over ssh first.
- `u_audio` sets a stream's pitch to nominal when the host starts it; `amixer` needs
  `iface=PCM,name='Capture Pitch 1000000'`, set mid-stream.
- At 96 kHz floor 41 is the lowest `--starve-floor` that keeps the 32-frame read-ahead; 48
  does not ride out the stall from a lead of 62.
- The lead after the stall is thin (about 46 before a commit against the re-prime limit of
  32).
- Never play `bitexact` without asking the operator to mute first.

### Rules

- Fable orchestrates and reviews; Opus 5.5 at medium effort implements, by
  `delegate_task`. Check `ai-usage` before delegating. Read the diff and rerun the tests
  yourself.
- Handoff entries for every measurement and decision, in the file's style; update this
  file and the `CLAUDE.md` map when the layout changes. Commit and push both repositories
  (`outputs/` is the evidence repository) when a step is done.
- `dante/owner/point-of-record/`, `install/dev-unit/*-src/` and anything pinned are
  frozen: do not edit or re-pin them for this work.
- If a result contradicts what the handoff says, stop and tell the operator before
  building on it.

## Pickup — 2026-12-11: Dante TX 32 with the outputs matrix and Control Room Talkback are ACCEPTED at 48 and 96 kHz and promoted (the installed state, still current; the USB 32 x 32 work in its item 6 continues in the 2026-12-12 section above).

You are picking up the USB-AoIP project on `main`. Read `CLAUDE.md`, then this section, then
the handoff's entries of 2026-12-11:

    grep -n '^\*\*\(FOUND\|DECIDED\|MEASURED\|ACCEPTED\|DONE\|IMPLEMENTED\|INSTALLED\|PROMOTED\).*2026-12-11' PROJECT_HANDOFF.md

Read by entry, never the whole file. The handoff wins where anything disagrees. The binding
rules, how to measure and the test list are in the 2026-11-21 section below; the 2026-11-22
section's "learned today" rules also hold.

**Pushed.** Everything is on `main` and pushed, CI green on f2035349 (all 7 jobs). The evidence
repository is pushed to 57f036a. The work of this day went straight to `main` on the
operator's word; do not push or merge anything new without it.

**What is on the Pi (read it back before relying on it).**
- The accepted set (ACCEPTED 2026-12-11, 48 and 96 kHz): owner 201667ed (Control Room sources,
  input strips, USB return selector, `usb16x16 dante-tx v1`, `usb16x16 talkback v1`, monitor
  v3), runner e7e9fcb6, start wrapper dc0db95a, web 1.16.0 (7b0e548d) and applier 1.16.0
  (1c7f2017), Inferno config d0412fb9 with `RX_CHANNELS "32"` and `TX_CHANNELS "32"`.
  Kept copies: `*.pre-tx-talkback` (owner 22f73f2f, runner e3e5900f), `*.pre-tx32`.
- Left at 48 kHz on the preset "Immersive with UDH" (`dante-immersive-with-udh.dsp`), start
  check `ok`, the Dante outputs map at its default 1-16, talkback off. The Pulse's
  subscriptions to TX 1-16 survived the flip to 32; TX 17-32 are listed and unsubscribed.
- Figures: 48 kHz 368 / `daw_timeline` 520; 96 kHz 667 / `daw_timeline` 903; the same as
  22f73f2f, direct and on the preset.
- The owner went on by a one-off script (`~/build-dante-tx-talkback/deploy-root.sh`). Its
  hash-pinned set was written afterwards (`install/dev-unit/install-owner-txtalk.sh`, staged
  unbuilt at `~/usb-aoip-owner-txtalk`); only its `status` has run on the Pi.
- Rollback order from this state: `install-dante-tx32.sh rollback`, `install-access.sh
  rollback`, `install-owner-txtalk.sh rollback`. Not exercised.

**The repository.** `dante/owner/point-of-record/` is 201667ed's sources (PROMOTED
2026-12-11; rebuilt byte for byte on the Pi from those files alone). `install.conf` has
`DANTE_TX_CHANNELS` beside `DANTE_RX_CHANNELS` (16 or 32, each guarded on its mark in the
point of record). `docs/web/MOCKUP-DANTE-TX-AND-TALKBACK.md`'s two features are built; the
mockup has nothing left unbuilt that this section knows of.

**How the batteries were run this day (worked; reuse).**
- Direct runs need owner.conf without the preset: with sudo, keep it as
  `owner.conf.battery-keep`, write `METERS=1` (and `RATE=96000` at 96), restart
  `usb16x16-dante`, wait for the start check to read `ok` (about a minute), measure, put the
  file back, restart. The applier is not involved, so the page still names the preset.
- Rate moves: `~/Development/Dante Switcher/.build/arm64-apple-macosx/debug/dante-sync sync
  --rate 96000 --interface en7 --allow-band-up` (the Dante network is on `en7`; going up a
  band is refused without the flag), and `--rate 48000` back. It needs to run outside the
  sandbox.
- The loop is still eight wide: `USB16X16_LOOP_CHANNELS=8` on soaks, `--loop-channels 8` on
  `bitexact`.
- Ask before any test signal: the operator works in Pro Tools on this device between runs.

**Open, in the order it is likely to matter.**
1. `dante/measure-candidate.sh` counts lines matching `xrun|underrun`; with a Dante source in
   the preset the owner prints `NETRING ... net_ring_underruns=0 ...` once a minute, so every
   preset run reports `xrun lines +N` where N is the minutes. Narrow the grep.
2. One unexplained reading: the first preset impulse run at 96 kHz counted 2 / 2 CoreAudio
   discontinuities with all 800 impulses at 667 (handoff, MEASURED 16:29-17:07 UTC). Accepted
   by the operator; watch for it on the next 96 kHz preset runs.
3. `install-owner-txtalk.sh install` and `rollback` have never run on the Pi. When a later
   owner is promoted, freeze 201667ed's sources into `install/dev-unit/owner-txtalk-src/`
   first: `stage-owner-txtalk.sh` reads the point of record.
4. 44.1 and 88.2 kHz are not measured with this owner.
5. The from-scratch installer has still not run on hardware: `docs/install/TO-VERIFY.md`.
6. USB 32 x 32, asked on 2026-12-11: the arithmetic is checked against the 6.18.34 source
   (handoff, FOUND 2026-12-11, "USB 32 x 32"). At 44.1 / 48 kHz 32 channels
   of 24-bit fit the high-speed packet at 125 us (7 x 96 = 672 bytes), but the installed
   `f_uac2` refuses a mask over 27 channels and names only 16, so it needs a module patch
   first (mask `0xFFFFFFFF`, 32 name strings). At 88.2 / 96 they do not fit (1152 / 1248
   against 1024; 28 / 26 channels at most) and `f_uac2` / `u_audio` have no high-bandwidth
   isochronous; `dwc2` has it in code, unproven here, and whether the core runs descriptor
   DMA (which refuses it on OUT) is not checked: `hw_params` in debugfs, as root. Never list
   a 2x rate on a wide gadget with the automatic interval: the kernel writes `bInterval = 0`.
   Built and run the same day (handoff, IMPLEMENTED and MEASURED 2026-12-11;
   `history/experiments/usb32/`): candidate usb_f_uac2 26735a99 and
   `setup-usb-aoip-32 start|rollback|status` (on the Pi also root-owned in
   `/usr/local/sbin` with a NOPASSWD rule, so a session runs it). At 48 kHz the Mac
   sees `USB-AoIP 32` 32 x 32 with names 1-32; through a 32-channel `alsaloop` channels
   1 and 32 read 978 x100 at 32 frames and the noise probe has no zeros. Rolled back.
   DECIDED 2026-12-11 (operator): USB 17-32 are pass-through (playback 17-32 skip the
   processor and are extra Dante TX sources; the return selector grows to 32), and
   high-bandwidth comes before a service form. High-bandwidth MEASURED the same day
   (`uac2-high-bandwidth-6.18.34.patch`, `setup-usb-aoip-32 start hb`): one 32 x 32
   device with all four rates enumerates on `dwc2`; noise probe clean at 48 and at 96
   through `alsaloop`; 88.2 half read (the loop process ended between runs). The owner
   has `--usb-channels 16|32` (IMPLEMENTED and MEASURED 2026-12-11, development line,
   candidate 01d7e4ad on the Pi): on that gadget at 48 kHz, direct, 368 / `daw_timeline`
   520 x100, noise probe clean, a pass-through channel routed through the loop the same.
   Same figure as the installed 16-channel set. Also IMPLEMENTED that day, Mac only: the
   start wrapper key `USB_CHANNELS`, applier and web 1.17.0 and the page for the 32-entry
   maps (access bundle re-pinned, not installed), and the harness's `continuous` /
   `bitexact` / `hostgain` at 16 or 32 channels. DECIDED: 32 x 32 replaces the 16-channel
   device under the same name. FOUND 2026-12-11 19:31 UTC: at 96 kHz the 32-channel
   high-bandwidth gadget is NOT sound with the owner (an 8-frame gap early in every host
   open, the level 622-653 from open to open against the installed 667, one open in ten
   with about 1,600 zero runs a second). The three controls (MEASURED 20:10 UTC) put it on
   32 channels at 96: 32 at 48 is anchored (368 on ten opens), 16 channels on the
   high-bandwidth modules at 96 read the installed 668, and `req_number` 8 anchors the
   level at 680 but leaves impulses 8 frames early at the start and end of runs. FOUND
   20:46 UTC: the owner moves every frame by one constant amount (impulse trace), the
   host-to-device stream alone is whole, and macOS underruns its own output whenever the
   gadget's feedback pitch sits above the return stream's pitch (shown with no owner, at
   32 and at 16 channels: about 3 s at +80 ppm). The owner's two servos differ by 7-23
   ppm at 32 channels / 96 kHz against 3-7 at 16. IMPLEMENTED and MEASURED 21:23 UTC:
   `--tie-pitch` (one servo on both controls, off by default, candidate 3ca3aa4a on the
   Pi; `docs/design/dante/TIED_PITCH_DESIGN.md`) and with it 32 / 96 is STILL wrong (ten
   opens 612-728, the 8-frame step in each): the inference was wrong. Tied, the level is
   the depths' sum plus 220.4 on every open, the first prime is anchored (sum 436), and
   1 to 3 s into each open the host's outgoing stream is interrupted: the lead loses 24
   frames and the level steps 8, or the direction starves and primes a second time at
   an unchosen depth (5 opens of 11). FOUND 22:05 UTC with `--flow-trace` (owner
   diagnostic, candidate f1cc589d): the fault is two things. The host's outgoing stream
   stalls two microframes once, 0.7-1.7 s into each open, with the pitches at nominal
   too (not located: the Mac or the gadget). And the owner's `starved` rule
   (`depth < capture.period + kResyncMargin` on one empty wake, `service_tx`) takes that
   wake for a stopped host whenever the lead before the commit is under 112 at 96 kHz,
   which it is after an ordinary prime: idle, capture restart, a second prime, and the
   level off 630. The installed 16-channel set has that geometry at 96 too. IMPLEMENTED
   and MEASURED 23:26 UTC: `--starve-floor N` (`starve.hpp`; stopped only under N frames
   of lead, else the next wait ends when the lead reaches N; candidate eba27765). With
   `--tie-pitch --starve-floor 41` at 32 / 96: ten opens, ten primes, 632 on nine and 728
   on one, 800 loaded impulses 632 x798. Still open: (a) the stall itself (first impulses
   8 low in seven opens of ten; locate it with the OUT request lengths as root, or a
   Linux host); (b) one open in ten a gadget period late (728), the prime's; (c) `hb16`
   at 96 and 32 / 48 with these options, not run, so 48 kHz is still not re-measured on
   2 x 672; (d) the option without `--tie-pitch`, to say which of the two is needed.
   MEASURED 2026-12-12 03:05 UTC: (d) both are needed (the floor alone anchors the level
   at 630 but the zero-run storm returns and grows; tied, no storm). `hb16` at 96 with
   both: 666 on eight opens, 762 on two. And FOUND: the 2 x 672 module (9044acd0) breaks
   32 channels at 48 kHz with any owner options (two microframes lost about every 0.7 s);
   the same owner reads 368 x100 on the `1x` module, plain and with both options. Every
   96 kHz figure since 20:50 UTC on 2026-12-11 was on 2 x 672. Next: put 2 x 624
   (9e62451d) back (the operator's password once) and repeat 32 / 96 and 32 / 48 with
   both options there; then the late prime (728 / 762) and the stall. DONE 04:00 UTC:
   `setup-usb-aoip-32 start hb624` (2 x 624, 9e62451d; `hb` and `hb16` stay 2 x 672).
   On it with `--tie-pitch --starve-floor 41`: 48 kHz 368 x100 on ten opens; 96 kHz 630
   on eight opens and 726 on two, 800 loaded impulses 630 x799, no storm. Use `hb624`
   from here on. Open, in order: (1) the late prime (five seen, each with the lead found
   at 251-254 and the first two blocks under 50 us apart); (2) the host's stall early in
   each 96 kHz open, with an instrumented module logging OUT request lengths (it also
   tests the full-transaction guess about 2 x 672); (3) 44.1 and 88.2. After it: 44.1 and 88.2, a preset, the service gadget and
   module installer with rollback, the full battery. The far loop is eight wide: a
   32-channel soak through Dante judges eight channels.
   2026-12-12 04:57 UTC: paused in (1). Candidate b7508461 adds opt-in
   `--prime-pair`. No eligible pair yet. Floor 41 failed to ride through
   the stall on open 11, a second prime and 734 x100. See handoff.
   05:30 UTC: 9ba04b21 adds opt-in `--starve-wait38` at 96 with floor 41.
   Stopped again, open 12 of 15 complete at 665 after `reprime_low` at
   30 with a full block. No early empty wake, no close pair. See above.
   06:02 UTC: OUT trace bd7537f8, first 16377 / 16378 expire at 96.
   At 48 on 2 x 672 only 576-byte successes. The span run at 06:13
   found 672 bytes in each first expired request at 48 and 1152 at 96.
   06:26 UTC: uac2-out-rate after trace fixed the seven-frame loss at 48.
   One discontinuity each way on the second 672 open. Keep hb624.
   06:43 UTC: 44.1 on hb624, nine at 351–352, one 395, loaded 352 x800.
   06:58 UTC: 88.2 on hb624, six at 627–628, four at 715–718, loaded
   608 x63 then 616 x737, discontinuities both ways, back_holes=2/18.

## Pickup — 2026-11-24: phase 3 and the idle-phase owner are ACCEPTED, folded into the tree and merged to `main` (history; the Pi's state in it is superseded by the 2026-12-11 section, its rules still hold).

You are picking up the USB-AoIP project on `main`. Read `CLAUDE.md`,
then this section, then the handoff's entries of 2026-11-24:

    grep -n '^\*\*\(FOUND\|DECIDED\|MEASURED\|ACCEPTED\|DONE\|IMPLEMENTED\|INSTALLED\|Operator\).*2026-11-24' PROJECT_HANDOFF.md

Read by entry, never the whole file. The handoff wins where anything disagrees. The binding
rules, how to measure and the test list are in the 2026-11-21 section below. The 2026-11-22
section's "learned today" rules also hold.

**Pushed or not.** squeaksquad/USB-AoIP#15 (`web/redesign-phase3`) was merged into `main` as
cf2fac5 on 2026-11-24, on the operator's word, with CI green on its head 9c48f06: the owner built from the
folded source and `dante/owner/idle-phase.patch` reversing under GNU patch both passed there.
The branch `web/redesign-phase3` was deleted after the merge (its tip was 9c48f06). The commit that updates this section
is not pushed unless the log says so. The evidence repository is pushed to ca89fde. New work
goes on a branch from `main`; do not push or merge without the operator's word.

**What is on the Pi (read it back; the audio path was not changed on 2026-11-23/24).**
- The accepted set (ACCEPTED 2026-11-24): owner bb3cd6ca (`--idle-phase 60`), start wrapper
  203c6fa5, `transport.conf` 6818176f, DSP runner 46f36659, web 1.9.0 (1.10.0 since 2026-12-05, note at the top), applier 1.11.0 with
  the Control Room page, Inferno config 85a5256f. The replaced files are kept as
  `*.idlephase-previous`.
- At **48 kHz, direct**: the arbiter moved it at 13:42:47 UTC on 2026-11-22, after the last
  measurement. The 2026-11-22 section's "left at 96" is wrong. Start check `ok` (rate=6017),
  `NRestarts=0`. Whether the monitors are still muted is not known: ask before anything loud.
- The wireless guard (INSTALLED 2026-11-24 14:20 UTC, not ACCEPTED): `usb16x16-wlan-guard`
  89ec5484 with its unit d1cd33d6, from `gadget/` by `install-wlan-guard.sh` (its `rollback`
  removes it). It keeps wpa_supplicant's `disable_btm` at 1 on wlan0 and reconnects a link
  that dropped or passes no traffic. wlan0 had been down from 2026-11-22 21:20 UTC until that
  day; the page binds wlan0 only (`http://192.168.1.201:8088`). To take wlan0 down on purpose,
  stop the guard first.
- wlan0 is pinned to the access point's 5 GHz radio since 2026-11-24 14:46 UTC, as an
  experiment: `802-11-wireless.band a` on the NetworkManager profile
  `netplan-wlan0-The Snack Goblins` (it was `bg`). On 2.4 GHz the guard had to act 14 and 6
  minutes after associating, so `disable_btm` alone does not stop the cuts. On 5 GHz, 22 h to
  2026-11-25 12:59 UTC: one outage of about a minute when the access point changed channel
  (157 to 100), no silent traffic loss. To go back (operator's sudo; wlan0 re-associates):
  `sudo nmcli connection modify "netplan-wlan0-The Snack Goblins" 802-11-wireless.band bg && sudo nmcli connection up "netplan-wlan0-The Snack Goblins"`.
- Read it back with the command in the 2026-11-21 section.

**What 2026-11-24 settled.**
- The tests and pass criteria do not explain the 96 kHz slips (FOUND). The harness has
  passed at 96 before. Three instruments agree, and the shift is in what the far loop returns.
  88.2 slipped the same way once on 2026-11-01. The slips are per channel, on an 8-sample grid.
  So this is a far-loop fault at 2x, not "96 only".
- Impulse runs and zero-run soaks cannot see a slip. Only `bitexact` counts as clean at 2x.
- The operator: nothing in the far loop's routing or settings has changed since 2026-11-01.
  Devices are confirmed at rate and locked before any 2x measurement. The Metric Halo strips
  t1-t8 are unprocessed pass-through (MA25-32 -> Direct Out MADIO), and MIOConsole has no route
  around the mixer. MHLink is Metric Halo's own network, not Dante. So the Pulse and the
  Metric Halo cannot be split without the MADI cable loop, which he declined (2026-11-22).
- Item 4 (DECIDED): the host gain at 96 comes from a failing 96 bitexact report (unity both
  ways). The -12 dB soak at 96 of 2026-11-20, judged again with it, is `matched-events`.
  Every owed check had a result, and he accepted.
- DONE: the idle-phase patch is applied in `dante/owner/main.cpp` (4d885b76), and
  `dante/owner/point-of-record/` holds bb3cd6ca's sources. The installer renders
  `transport-idlephase.conf`. The dev-unit stagers take the patch back out (`patch -s -f -R`)
  to rebuild the earlier owners.

**Open (do not start unasked; say they exist).**
- The far loop's 2x slips. The only test left that splits it is the MADI cable loop (declined).
  The clock question not yet answered: whether the Metric Halo's word clock out is 1x or 2x at 96.
- `docs/install/TO-VERIFY.md` item 23: whether the installer's one-`-I` build of the point of
  record hashes to bb3cd6ca on the development unit.
- From before, unchanged:
  - the playback faults at some host opens;
  - the open after a long idle;
  - the 44.1 opens one sample under the record;
  - the 12-frame return hole in the 48 kHz bitexact of 2026-11-22;
  - wlan0 and band steering: the guard and the 5 GHz pin are both in place, neither
    ACCEPTED; only more time shows whether 5 GHz holds. Read
    `journalctl -u usb16x16-wlan-guard` and the supplicant's `CTRL-EVENT-DISCONNECTED`
    lines since 2026-11-25 12:59 UTC; a "no working link" line means the guard had to act.
    `disable_btm=1` also hides the supplicant's WNM lines, so their absence proves nothing.
    The guard's driver-reload path has run only in the test. The cure at the source is the
    access point's (steering off for the Pi, or separate names for the two bands);
  - the phase-3 items listed in the 2026-11-21 section.

## Pickup — 2026-11-22: the owed checks are done but one, which is blocked by the far loop at 96 kHz (history; its rules still hold).

You are picking up the USB-AoIP project on the branch `web/redesign-phase3`. Read `CLAUDE.md`,
then the section below this one (2026-11-21). Its binding rules, how to measure, the "after
ACCEPTED" steps and the tests all still hold. Then read the handoff's entries of 2026-11-21 20:31
UTC onward:

    grep -n '^\*\*\(MEASURED\|FOUND\|CORRECTION\|DECIDED\) .*2026-11-2[12]' PROJECT_HANDOFF.md

Read them by entry, never the whole file. The handoff wins where anything disagrees.

**Pushed or not.** Nothing from 2026-11-22 is pushed. The branch is 14 commits ahead of
`origin/web/redesign-phase3` and 59 ahead of `origin/main`. The evidence repository is 10 ahead
of its `origin/main`. No pull request. Do not push or open it until he says. (The 2026-11-21
section below says nothing was ever pushed. That is wrong: the branch and the evidence were
pushed on 2026-11-21, see the handoff's CORRECTION of that day.)

**What is on the Pi at the close (read it back).**
- The same install as the 2026-11-21 section: owner bb3cd6ca with `IDLE_PHASE=60`, wrapper
  203c6fa5, web 1.9.0, applier 1.11.0.
- Left at **96 kHz, direct** (`owner.conf`: `METERS=1`, `RATE=96000`). Endpoint start
  13:35:08 UTC, start check `ok`, `NRestarts=0`. The monitors were muted by the operator for the
  bit-exact runs. Ask whether they still are before anything loud.
- The domain is at 96, as `dante-sync status` shows (`~/Development/Dante Switcher/.build/debug/dante-sync status`,
  read-only, a few seconds). Every device reads 96k, and the leader FF-PULSE-16-DX is locked to
  the Metric Halo's word clock.
- The Pi's far end on eth0 (169.254.248.189) is the FF-PULSE-16-DX (the "Pulse", a Ferrofish).

**The owed list of 2026-11-21, where it stands.**
1. Direct at 48: done (2026-11-21 20:31). Noise clean from 528; 376 x800, 528.
2. The fold-down probe (Stereo): done (2026-11-22 03:42), clean from 528.
3. 44.1 and 88.2: done (04:31, 04:37).
   - 44.1: noise clean from 505; opens 504, 504, 505. Two of the three are one sample under
     the record; that is unexplained.
   - 88.2: noise clean from 888; 888 x3, with two impulses 8 early.
4. **Host-gain report at 96: BLOCKED.**
   - `bitexact --loop-channels 8` at 96 direct fails on 8-frame slips. The slips come in pairs:
     a drop of 8 frames and its repeat a few tens of frames later.
   - It failed four times today: two 360 s runs and two 30 s runs.
   - FOUND 12:16 (an eth0 capture): the slips are on the wire, in what the Pulse returns. The
     Pi's outgoing stream is continuous, so the owner, Inferno and the gadget are not the cause.
   - At 48 the same loop passes bitexact (12:29).
   - These did not clear it: the Pulse's power cycle (05:07), and a move to 96 followed by a
     Metric Halo reboot (13:35).
   - DECIDED: the operator will not cable the Pulse's MADI out to its own MADI in, which was
     the test that would split the Pulse from the Metric Halo.
   - Left, if he wants it: compare the Pulse's and the Metric Halo's settings at 96 with
     2026-10-31, when bitexact passed at 96, especially which unit clocks MADI. Then a 30 s
     bitexact (command in the handoff, 12:28 entry), and if it passes, the 360 s report and the
     -12 dB soak of 2026-11-20 judged again with it.
5. The 48 kHz control: done (12:32). It gave one playback fault in 60 opens without
   `--idle-phase`, so the faults are not shown to be the option's. The service was restored,
   and 528.

So the battery and every check are done, except the host-gain report at 96, which waits on the
far loop. Whether that blocks ACCEPTED is his call.

**Learned today (rules for the next session).**
- In zsh, `P="ssh ..."; $P cmd` does not split words. Use a function:
  `P() { ssh -o HostKeyAlias=audio-dev.local -o BatchMode=yes bdimaio@169.254.92.97 "$@"; }`.
- The capture rule ("no packet capture during a measurement", in the 2026-11-01 section's rules)
  was broken once today. The operator approved the capture but was not told the rule first;
  tell him. That capture caused no fault and no level step.
- To read a capture, copy the ring to the Mac over wlan0 after the run (`scp` from
  `192.168.1.201`), not over eth0, then `usb16x16-dante-catch clear` on the Pi.
  `outputs/latency/ip96-catch-pcap_offsets.py` matches each return channel to the outgoing
  channel it carries and follows the stamp offset sample by sample.
- `outputs/latency/idlephase-20261120/cand48.sh` is the 48 kHz candidate run. It stops the
  service and does not restart it. Restore with the candidate launcher's `stop`, then
  `sudo -n systemctl start usb16x16-dante`, then wait for a new start-check invocation to read
  `ok`.
- wlan0 dropped its association at about 03:30 UTC. The fix was the operator's: reload the
  driver (`sudo modprobe -r brcmfmac_cyw brcmfmac && sudo modprobe brcmfmac`), then
  `sudo nmcli connection up "netplan-wlan0-The Snack Goblins"`. When the page goes silent after
  a rate move, use the eth0 forward from the 2026-11-21 section.

**Open (do not start unasked).** The 2026-11-21 list, plus:
- the 96 kHz slips in the far loop (above);
- the 44.1 opens one sample under the record;
- the 12-frame all-channel return hole during the 48 kHz bitexact (12:29), probably the
  harness's start or end, not located.

## Pickup — 2026-11-21: page redesign phase 3 and the idle-phase owner are installed and measured, not accepted (history; the rules, how to measure and the tests in it still hold).

You are picking up the USB-AoIP project (Raspberry Pi 5 UAC2 gadget, 16x16, bridged to Dante
through Inferno) on the branch `web/redesign-phase3`. Read `CLAUDE.md` (the repo map and the
working rules), then `PROJECT_HANDOFF.md` from the entry "IMPLEMENTED 2026-11-18" (phase 3) to
the end: find the entries with

    grep -n '^\*\*\(MEASURED\|INSTALLED\|FOUND\|IMPLEMENTED\|DONE\) 2026-11-\(1[89]\|2[01]\)' PROJECT_HANDOFF.md

and read by entry, never the whole file. The handoff is authoritative where anything disagrees.
The last entry (MEASURED 2026-11-21 04:28-04:58 UTC) has the battery's summary table and the
owed and open lists; this section restates them and adds how to work.

**How this operator works. These are binding.**
- Start by reading, then say in a few lines what you understand the state to be and what you
  propose to do first. Wait for his word before anything that changes the Pi.
- Do not push, and do not open the pull request, until he says. The branch is 44 commits ahead
  of `origin/main`; the evidence repository (`outputs/`, a nested clone) is 23 ahead. Neither
  is pushed.
- Do not touch the Pi beyond reading unless he asks. Reading over SSH is fine. The Pi's sudo
  asks for a password, so he runs installs himself: give him one command in a `bash` block.
  What a session may run without a password is listed by `sudo -n -l` on the Pi (start, stop
  and restart of `usb16x16-dante`, the candidate launcher, `usb16x16-dante-catch`, `reboot`).
  Each of those still needs his word first.
- You cannot sign in to the web page (never enter credentials). He moves the Control Room
  level, selects folds, applies presets and changes the sample rate (from the Mac or Dante
  Controller, never the page). Ask him, then read the result back from the Pi before measuring.
- The handoff is append-only: add an entry at the tail for every measurement, install or
  finding, in the style of the entries there (what was asked, what was read back, the numbers,
  what was not measured, what is owed). A correction is a later entry. Commit each entry.
  Evidence goes in `outputs/latency/` and is committed there (`git -C outputs ...`).
- Never write ACCEPTED yourself. That is the operator's word.
- Change one variable at a time. The protected USB baseline is never edited.
- Report plainly: lead with what was found, say what was not measured, and when a result does
  not match the record say so before explaining it. If the same approach fails twice, stop and
  say so.

**What is on the Pi (read it back before trusting this).**
- Owner bb3cd6ca (`--idle-phase 60`), start wrapper 203c6fa5, `transport.conf` 6818176f
  (`IDLE_PHASE=60`), installed 2026-11-20 by `install/dev-unit/install-owner-idlephase.sh`; what
  they replaced (owner bc486911, wrapper df6a1b0b, transport add1bc21) is kept as
  `*.idlephase-previous`. DSP runner 46f36659. Web 1.9.0, applier 1.11.0, the Control Room page.
- Left at: 48 kHz, preset `Immersive - one sub` (`dante-immersive-one-sub.dsp` 6a2c8012, one
  speaker set, folds 5.1 / stereo / mono), monitor 0.0 dB, fold Full, no limits file.
- Read it back with:

      ssh -o HostKeyAlias=audio-dev.local -o BatchMode=yes bdimaio@169.254.92.97 'cd ~/usb-16x16-work/usb-aoip-owner-idlephase && ./install-owner-idlephase.sh status; grep -v "^#" /etc/usb16x16/dante/owner.conf; cat /run/usb16x16-dante-startcheck/status; grep -E "^(MONITOR|set id)" /run/usb16x16-dante/monitor.status; systemctl show usb16x16-dante -p NRestarts -p ActiveEnterTimestamp'

- Rollback order if it is ever needed: `install-owner-idlephase.sh rollback` first, then the
  access bundle's, then `install-owner-monitor.sh rollback`. Each is his sudo.
- wlan0 (192.168.1.201) dies some time after every association: the access point's band
  steering asks the Pi to move, the Pi's driver cannot answer, and the access point stops
  passing its traffic (handoff, FOUND 2026-11-20 13:13 UTC). Use eth0 for everything; the
  measurement wrapper already does. The page binds wlan0: when it does not answer, forward it
  from the Mac with `ssh -o HostKeyAlias=audio-dev.local -N -L 127.0.0.1:8088:192.168.1.201:8088 bdimaio@169.254.92.97`
  and he opens `http://localhost:8088`; close the forward before a measurement.

**What is measured (owner bb3cd6ca, `IDLE_PHASE=60`, the monitor preset, eight looped channels).**

| Rate, level | Four loaded 800-impulse runs (`daw_timeline`) | Ten-minute soak |
|---|---|---|
| 96, 0 dB | 912, 912, 913, 912 | PASS |
| 96, -12 dB | 912, 912, 913, 912 | matched-events by the reference check |
| 48, -12 dB | 528 x4, spread 0 | PASS |
| 48, 0 dB | 528 x4, spread 0 | PASS |

Before the fix the same preset at 96 read 912 on some opens and 1007 / 1008 on others (one
block of 96 frames late). The cause and the fix are the handoff's FOUND and MEASURED entries of
2026-11-20. Channels 9 to 16 are loaded and never judged: the far loop is eight channels wide,
so every soak is run with `USB16X16_LOOP_CHANNELS=8` and the entry says so.

**How to measure (from the Mac; nothing else may hold the device: no Reaper, RX, Pro Tools or
RTL Utility, and the rate must not change during a run).**
- Noise probe: `dante/measure-candidate.sh noise 32 LABEL`
- One loaded run: `USB16X16_OTHER_LOAD=0.1 dante/measure-candidate.sh 32 800 LABEL`
- Soak: `USB16X16_LOOP_CHANNELS=8 USB16X16_HOST_GAIN=<a bitexact or hostgain report at this rate> dante/measure-candidate.sh soak 600 32 LABEL-loop8`
  (latest reports: `outputs/latency/rate7-48-bitexact-360s-32f-20261028T040758Z.json` at 48,
  `svc96-bitexact-360s-32f-20261031T224125Z.json` at 96).
- A battery arm is four loaded runs and the soak, about 26 minutes: launch it in the
  background and wait for it; do not poll. After any endpoint start wait for
  `/run/usb16x16-dante-startcheck/status` to read `state=ok` first.
- Repeated opens (the test that finds a late open): the scripts are in
  `outputs/latency/idlephase-20261120/` (`opens.sh LABEL COUNT`, with
  `OPENS_EXTRA="--other-channel-load-amplitude 0.1"`). Pair each open with the owner's
  `tx_prime_found` from `journalctl -u usb16x16-dante`.
- Expected: 528 at 48 (376 + 152), 911 to 913 at 96 (675 to 677 + 236), 505 at 44.1, 889 at
  88.2. After a run read the owner's last `USB t=` and `OWNER t=` lines and the `DSP t=` lines
  (`dsp_us_max`, `dsp_us_mean`) and put them in the entry.
- A soak or probe that fails is located before it is blamed: the owner's counters, then the
  kept windows in the soak's report, then an eth0 capture. The far loop fails by itself: on
  2026-11-19 the Ferrofish put an impulse 8 samples early every 25.75 s at 96 until its power
  was cycled (a few in 3200 remain). An odd impulse exactly 8 early with the owner clean is
  the Ferrofish's until shown otherwise.
- `usb16x16-dante-catch` (the eth0 capture ring) disturbs the endpoint while it runs: after
  using it, restart the endpoint (on his word) and measure again before trusting a level.

**Owed before the operator can accept (in this order, each on his word).**
1. One direct run at 48 on this owner (he applies `direct` on the page): noise probe and one
   loaded 800-impulse run, 528 expected.
2. The fold-down probe again on this owner (he selects Stereo; a noise probe; then back to Full).
3. The 44.1 and 88.2 checks an owner change asks for (he moves the rate; at 88.2 wait 10 s
   after the switch before any audio): a noise probe and three opens of 100 impulses at each.
4. A host-gain report at 96 from a direct run (`bitexact --loop-channels 8`: full-scale noise
   on every output, so he mutes the monitors first and says so), then the -12 dB soak of
   2026-11-20 14:34 UTC judged again with it (the report keeps its windows; command in the
   handoff's IMPLEMENTED entry on the reference check).
5. The 48 kHz control for the playback faults: the same 60 opens on this binary without
   `--idle-phase`, through the candidate launcher with the service stopped (the procedure and
   the arguments are in `outputs/latency/idlephase-20261120/cand.sh`; at 48 use the 48 kHz
   arguments from the running owner's command line). Restore the service after and check it.

**Open, found during this work and not fixed. Do not start on any of these unasked; say they
exist.**
- An open after a long idle: the idle grid drifts against the host's frames and can reach the
  edge again. The handoff's "proposal 2" needs a better sign than `tx_prime_found` (MEASURED
  2026-11-20 12:26 UTC, "The correction").
- Playback faults (`last_fault=-32`) at some host opens; one gave an unanchored prime and a
  level 6 samples off.
- A mid-session pause and re-prime: three in about 250 one-second opens, none in a run or soak.
- One first open at 640 on a candidate start, once.
- The Ferrofish's residual 8-sample-early impulses at 96.
- wlan0 and the access point's band steering (his router, or `disable_btm=1` in a supplicant
  config with his sudo).
- From phase 3 itself (handoff, IMPLEMENTED 2026-11-18): `DspStage::publish`'s count/index
  race, the applier's `ARTIFACT_MAX_INTERNAL` 64 against the engine's 48, the shared sub's
  worst-case warning, `restart-audio` without the engine guard, `off` using a fold slot. Not
  measured on the Pi: a ramp in progress, dim, mute and solo under load, a second speaker set,
  the 5.1 and Mono folds, Level safety.

**After his ACCEPTED (not before).** Fold the patch into the tree: apply
`dante/owner/idle-phase.patch` to `dante/owner/main.cpp`, re-pin what pins it
(`install/dev-unit/owner-monitor.sha256` and its test), replace `dante/owner/point-of-record/`
with the accepted owner's sources and update `install/pins.sha256`, the installer's build line,
`docs/install/author-pi-mapping.md` and `TO-VERIFY.md`, and make `transport-idlephase.conf`
what `install.sh` renders. Then the pull request, when he says.

**Tests that must pass before any commit that changes code** (all pass at 31ad32d):
`node --test web-ui/*.test.mjs` (221), `node --test dsp-compiler/*.test.mjs` (84),
`python3 -m unittest discover -s web-control -p 'test_*.py'` (335),
`python3 -m unittest discover -s dante -t dante -p 'test_soak_reference.py'` (22),
`bash dante/service/test-dante-start.sh` and `... transport`, `bash dante/service/test-dante-startcheck.sh`,
`bash install/test-render.sh`, and in `install/dev-unit/`: `test-access.sh`,
`test-owner-monitor.sh`, `test-owner-idlephase.sh`. The owner needs ALSA and does not compile
on the Mac; CI compiles it. A change to the page, the web service, the applier, their units,
the start wrapper or anything in a bundle list fails its test until re-pinned on purpose.

## Pickup — 2026-11-01: 44.1, 48, 88.2 and 96 kHz on the point of record (history; the point of record's detail is still here).

You are picking up the USB-AoIP project (Raspberry Pi 5 UAC2 gadget, 16x16, bridged to Dante
through Inferno). Read `CLAUDE.md` (repo map), then `PROJECT_HANDOFF.md`'s tail from "INSTALLED
2026-10-31 21:52 UTC" to the end, and `docs/design/dante/RATE96_PLAN.md`'s last two sections. The
handoff is authoritative where anything disagrees; the sections below this one are history.

**Where it stands (ACCEPTED 2026-11-01).** The Dante point of record:
- Gadget `setup-usb-aoip` 65d26567 (the Mac shows `USB-AoIP`), rates `48000,44100,88200,96000`,
  with the rate-report and rate-request modules (`u_audio.ko` ed539ca8, `usb_f_uac2.ko` 505c6ad0):
  the Mac follows a Dante-side rate set, and a Mac-side change reaches the arbiter.
- Owner `ratepoll` c84e6a36 (the host's rate checked every 100 ms while open); plugin c6b012ae.
- Inferno config 85a5256f: Dante name `USB-AoIP`, offering `44100,48000,88200,96000`
  (`install-dante-rate882.sh`, 2026-11-01; was 8549af7e by `install-dante-rate96.sh`); the applier rewrites its `SAMPLE_RATE` at each move, so the hash holds
  only at 48.
- Start wrapper df6a1b0b (was 93d1b082): transport keys per rate (`KEY_<rate>` wins at that rate). `transport.conf`
  5887284a (was 6498b9f4): at 48 and 44.1 `RX_QUEUE=96 PRIME_DROP=28 CAPTURE_DRAIN=1 RATE_REQUESTS=1`; at 96 every
  depth doubled (arm A: buffer 2048, tx_lead 256, guard 512, usb 96/960, rx_queue/slack 192) with
  `PRIME_DROP_96000=96 CAPTURE_DRAIN_96000=1` (transport.conf 5887284a and start wrapper df6a1b0b by
  `install-dante-rate96-drop96.sh`, 2026-11-01; was 48 by `install-dante-rate96-drop.sh`). transport.conf add1bc21
  (`install-dante-rate882.sh`) adds the `_88200` keys: 96's depths, `PRIME_DROP_88200=72 CAPTURE_DRAIN_88200=1`.
- Start check fccfdd62 (judges at owner.conf's `RATE=`), applier 1.8.0 347a7062, web 6b98e7cf,
  profile `direct` with meters; `usb16x16-dante-catch` installed (sessions arm it; it causes faults
  while it runs, see the rules).
- The round trip is the same at every Mac open: `daw_timeline` 528 (11.00 ms) at 48, 505 at 44.1,
  911 (9.49 ms) at 96 (958 before 2026-11-01), 889 (10.08 ms) at 88.2. A DSP preset adds about nothing (transparent `Rate check`: 959-960 at 96).
- Left at the close: everything at 48, Mac included; `direct`; service active, start check ok; no
  preset files besides the shipped ones; DVS running on the Mac. Every commit pushed.

**How the rate changes.** From the Mac (Pro Tools opening a session, Audio MIDI Setup) or from Dante
Controller / Dante Switcher; never from the page (operator, 2026-10-31: no page rate control). The
owner sees a Mac-side change and writes a request; Inferno hands a Dante-side set to the same arbiter
(`usb16x16-apply --rate-request`), which rewrites owner.conf's `RATE=` (and the preset's `@<rate>`
file) and Inferno's `SAMPLE_RATE` together and restarts the endpoint, then asks the Mac to follow.
The rest of the domain is Dante Switcher's job: from the Mac side `dante-sync sync --source usb-aoip`
(since Dante Switcher 14f48a5 a follow crosses rate bands, 48 <-> 96, with a channel-count note instead
of an abort); from the Dante side `dante-sync sync --rate R --allow-band-up` (an explicit `--rate`
still needs the flag; the Pi included) and then `dante-sync sync --source usb-aoip` for the Metric
Halo, which the first does not set. `dante-sync` is `~/Development/Dante Switcher/.build/debug/dante-sync`
(14f48a5, built; defaults to `en7`, runs beside DVS; that repo is private and 14f48a5 not pushed yet).

**Rules that bite now.**
- SSH over Ethernet: `ssh -o HostKeyAlias=audio-dev.local bdimaio@169.254.92.97`; Wi-Fi backup and
  the web UI (login required) at `192.168.1.201`.
- The far loop is 8 channels at every rate (Pi 1-8 on MADI 25-32): judge every soak with
  `USB16X16_LOOP_CHANNELS=8` and `bitexact` / `hostgain` with `--loop-channels 8`; 9-16 are silent.
- A first open within a few minutes of a rate move can read high (1039 at 96, 538 at 44.1) while the
  network settles; wait or restart the endpoint, then measure.
- After moving the loop to 96, reboot the Metric Halo before a bit-exact measurement (2026-10-29
  operating note; `bitexact` passed without it on 2026-10-31, once).
- No packet capture during a measurement: the tcpdump ring caused USB playback faults at 96
  (2026-10-31); a capture needs pinning away from the owner and a short snap length first.
- No rate move under an open Pro Tools session.
- Root test steps run from a session (`sudo -n -l` on the Pi: candidate launcher, catch, unit
  controls); installs are the operator's, by hash-pinned installers with a `rollback`.
- The Mac's AoIP adapter is `en7` (169.254.97.136, DHCP self-assigned); never change Mac network
  settings, ask the operator.

**Open, recommended order (2026-11-01).**
1. 88.2 kHz (operator wants it, 2026-11-01): measured the same afternoon (`docs/design/dante/RATE882_PLAN.md`,
   "Results"; handoff MEASURED 2026-11-01 13:57). The macOS silent state now lasts one IO session (audio
   started about 0.3 s after the switch), not until the next change; 3.5 s after was clean 6 of 6. The domain
   runs at 88.2. Candidate at 96's arm A with `--prime-drop 72`: 888-889 (10.07 ms) at every open, battery
   passed but for one all-channel 8-frame swap in `bitexact` that two repeats did not show (owner clean, not
   located). INSTALLED by the operator 2026-11-01 (`service/install-dante-rate882.sh` 03e2d2c0); phase 5
   under the service passed (handoff MEASURED 2026-11-01 17:30): 889 at every open after a Dante-side or a
   Mac-side move, a page preset follows to its `@88200` file, soaks PASS, 528 at 48. ACCEPTED 2026-11-01.
   Pro Tools at 88.2 works (operator, 2026-11-01). Still open: the one unlocated swap.
2. The Mac driver question (`history/experiments/mac-driver-spike/SPIKE_PLAN.md`): DriverKit / ASIO named USB-AoIP.
   The owner now gives the same round trip at every open with Apple's driver at 48 and 96, the main
   reason for a driver; a go/no-go for the operator.
3. Lower latency at 96: DONE 2026-11-01, drop 96 INSTALLED and ACCEPTED (911 at every open; handoff
   tail). Before stopping the service for a candidate after a rate move, wait for the arbiter and the
   start check to settle (handoff, 2026-11-01). The DriverKit/ASIO driver (item 2) is closed: the
   operator judged it not worth pursuing (2026-11-01; at most part of the 88 safety-offset samples to gain).
4. Watch items, no work unless they recur: the 2026-10-29 32/64-frame holes on a channel subset at 96
   (unreproduced in about five hours of 96 kHz audio since, 2026-10-31), the 2026-10-28 single 8-sample run on ch5-12.

## Pickup — 2026-10-30: a deterministic round trip, everything named USB-AoIP (history).

You are picking up the USB-AoIP project (Raspberry Pi 5 UAC2 gadget, 16x16,
bridged to Dante through Inferno; called USB 16x16 until 2026-10-30). Read
`CLAUDE.md` (repo map), then `PROJECT_HANDOFF.md`'s tail from "ACCEPTED
2026-10-30 06:45 UTC" to the end, and `history/experiments/mac-driver-spike/SPIKE_PLAN.md`'s
"Phase C results" for how the per-open draw was found and removed. The handoff is
authoritative where anything disagrees; the sections below this one are history.

**Where it stands (ACCEPTED 2026-10-30).** The Dante point of record:
- Gadget `setup-usb-aoip` 65d26567 (configfs `usb-aoip`, the Mac shows `USB-AoIP`),
  rates `48000,44100,88200,96000`; the rate-report and rate-request modules
  (`u_audio.ko` ed539ca8, `usb_f_uac2.ko` 505c6ad0), so the Mac follows a
  Dante-side rate set and a Mac-side change reaches the arbiter.
- Owner abee374a (`install-owner-anchor.sh`; `rollback` returns to rate8 a15a9d84),
  start wrapper f4afa51d, `transport.conf` 31a2a257 (`RX_QUEUE=96`
  `RATE_REQUESTS=1` `PRIME_DROP=24` `CAPTURE_DRAIN=1`).
- Inferno config 54f3f0ba: Dante name `USB-AoIP` (was `USB-16x16-Inferno`),
  offering `44100,48000`; the four Dante units describe themselves as USB-AoIP
  (`install-dante-name.sh`). Applier 1.8.0 347a7062. Profile `direct` with meters.
- The round trip is the same at every open: `daw_timeline` 532 (11.08 ms) at 48 and
  508 +-1 (11.52 ms) at 44.1, with or without a DSP preset. The per-open draw that
  every earlier pickup calls unremovable is gone (owner prime drops a constant 24;
  the gadget capture PCM is restarted when the host goes idle).
- Left at the close: everything at 48, Mac included; service active, start check
  ok; nothing running. Every commit pushed.

**Rules that bite now.**
- SSH to the Pi over Ethernet: `ssh -o HostKeyAlias=audio-dev.local bdimaio@169.254.92.97`
  (the Mac is on the audio switch). Backup over Wi-Fi when eth0 is down or being
  changed: the same command with `192.168.1.201`, which is also the web UI's address. Older sections and scripts still say `192.168.1.201`.
- The far loop carries Pi channels 1-8 only (the 2026-10-29 96 kHz routing on MADI
  25-32): judge every soak with `USB16X16_LOOP_CHANNELS=8`, or it fails on 9-16.
- The Dante device is `USB-AoIP` now. Older commands say `USB-16x16-Inferno`
  (`dante-sync ... --exclude USB-16x16-Inferno`, `netaudio ... --tx
  USB-16x16-Inferno`); use the new name. The Pulse's `Input 17-32` <- `TX 1-16`
  is the only subscription to the Pi.
- netaudio is `~/.venvs/netaudio/bin/netaudio` on the Mac; the Pi has none.
- A first open within a few minutes of a rate move can read high while the network
  settles (538 at 44.1 on 2026-10-30); restart the endpoint or wait, then measure.
- Root test steps run from a session: `sudo -n -l` on the Pi lists what is allowed
  (`usb16x16-dante-candidate`, `test-start-offset.sh`, the unit controls). New
  installs are still the operator's.

**Open, in the order recommended on 2026-10-30.**
1. DONE as a candidate 2026-10-30 16:51 UTC (handoff, MEASURED 15:04-16:51): owner `ratepoll`
   c84e6a36 with `PRIME_DROP=28` passed the battery at 528; 100 ms rate check works. STAGED 23:20
   (handoff): `service/install-owner-ratepoll.sh` (owner c84e6a36 + `transport-ratepoll.conf`,
   `PRIME_DROP=28`; `rollback` to abee374a / 31a2a257), hash-checked on the Pi; owner logs saved in
   `outputs/latency/ratepoll-20261030/`. INSTALLED 2026-10-31 03:33 UTC by the operator; one
   `measure-candidate.sh 32 400` read 528 on the installed service (handoff tail).
   Drop 32 sits on the prime floor (see the entry). Original item:
   One owner build with two changes and one full battery:
   - `PRIME_DROP` toward 32 (24 now): up to 8 samples off the round trip;
     untested, the risk is a prime too thin. It is a `transport.conf` key, so the
     sweep needs no build; the build is for the second change.
   - Faster detection of a Mac-side rate change (item 2 of the 2026-10-28 list
     below): check every 100 ms in the steward, off the loop thread, instead of
     once a second (about 57 wrong-rate re-primes per change today).
2. DONE 2026-10-31 04:25 UTC (handoff, MEASURED 04:10-04:25), no code change: the page
   and the arbiter already handled 44.1 (per-rate preset files since 2026-10-17). A preset
   installed the page's way followed the Mac 48 -> 44.1 -> 48 on its `@44100` file: 505 at
   44.1, noise probe and two-minute soak clean; restored to `direct`, 528. Original item:
   DSP at 44.1 from the page and the arbiter. The owner runs presets at 44.1
   (508 +-1 by hand through the candidate launcher), but the page and the arbiter
   offer DSP at 48 only. A control-side change: behavioural checks, a noise probe
   at 32 and a two-minute soak.
3. RUN 2026-10-31 04:28-06:02 UTC (handoff, MEASURED; RATE96_PLAN.md, last section): the catch
   armed through a loaded hour at 96. The 2026-10-29 subset holes did not recur; six USB playback
   faults (~51 ms holes at the Mac) came, all while the capture ran, and on the wire the zeros left
   the Pi first. Next: a capture that does not cause faults (or proof that it does), then the hour
   again. `usb16x16-dante-catch` is installed, so sessions arm catches themselves. RUN AGAIN
   2026-10-31 14:42-15:42 UTC with no capture and the Mac on its new AoIP adapter `en7` (handoff, MEASURED
   14:37-15:45): 0 faults, 0 CHANHOLE events, no subset hole; the capture, not the adapter, is the
   likely cause of the morning's faults. The 10-29 subset holes are still unreproduced. Two more clean
   hours the same evening with DVS up (preset; direct, soak PASS): 0 faults in about 205 min at 96
   without capture. INSTALLED 2026-10-31 21:52 UTC (`install-dante-rate96.sh`, handoff): 96 offered beside
   44.1 and 48, the arbiter moves the stack there itself, and the battery under the service passed
   noise, soak and `bitexact`; the loaded runs spread 919-1004 because 96 runs without a prime drop.
   The prime drop at 96 was sized the same night (D=48 with capture drain: 958 on every open, battery
   passed) and INSTALLED 2026-11-01 00:34 UTC (`install-dante-rate96-drop.sh`). ACCEPTED 2026-11-01
   (operator): 96 is on the point of record (D=96, 910, stays a 0.5 ms option needing the wrapper's cap raised). The rate
   is changed from the Mac and Dante Controller only, never the page (operator). `dante-sync` (Dante
   Switcher 98c3a2b) defaults to `en7` and runs beside DVS. Original item:
   96 kHz on the real loop (8 channels): DEFERRED 2026-10-29 with the loaded-hour
   holes on ch3, 5, 6, 8 unlocated; the catch plan is the last section of
   `docs/design/dante/RATE96_PLAN.md` (owner per-channel `back` zero-run line as the
   trigger, a Pulse -> Pi tcpdump ring, `diag/dante-pcap-zeros.py`). Run it on the
   deterministic owner. The 96 kHz DSP budget is 45 % of a 1 ms wake.
4. Watch item: the single 8-sample zero run of 2026-10-28 (ch5-12) has not
   recurred.
5. Untracked evidence never committed and cited nowhere (2026-10-29 `loop8-96*`
   `.err` files, two `-api/` folders, `channel-zeros.txt`, two `step5-wait127`
   JSONs of 2026-10-30 05:0x): commit or delete, the operator's call.

## Pickup — 2026-10-28: rates 44.1 and 48 on the Dante point of record (history).

You are picking up the USB 16x16 project (Raspberry Pi 5 UAC2 gadget, 16x16,
bridged to Dante through Inferno). Read `CLAUDE.md` (repo map), then
`PROJECT_HANDOFF.md`'s tail from "INSTALLED 2026-10-28 03:13 UTC" (the 44.1 offer)
to the end. The handoff is authoritative where anything disagrees; the sections
below this one are history.

**Where it stands (ACCEPTED 2026-10-28).** The Dante point of record on the
multi-rate gadget (`setup-usb-16x16-rates` d4f0ee7b, `48000,44100,88200,96000`):
owner `rate8` a15a9d84 (`/usr/local/libexec/usb16x16-dante/usb16x16-dante-owner`;
`install-owner-rate8.sh rollback` returns to rate7 0facc5ad), plugin c6b012ae,
Inferno config 19da7c70 offering `44100,48000`, start check fccfdd62 (takes the
rate from owner.conf's `RATE=`), applier 4a4aef82, `transport.conf`
`RX_QUEUE=96` `RATE_REQUESTS=1`, the rate path unit, profile `direct` with
meters. Level about 330-365 / `daw_timeline` 480-515 at 48, drawn per USB open
(settled: not removable from the Pi without a client app, which the operator
rules out). Left at the close: everything at 48, Mac included; service active,
start check ok; nothing running.

**How a rate change works now.** The Mac decides. A change made on the Mac alone
(Audio MIDI Setup, or any app) is caught by the owner within a second while the
USB half is open (rate7), which hands the half back, refuses the reopen and
writes `rate=N source=usb` to `/run/usb16x16-dante/rate-request`; the arbiter
(`usb16x16-apply --rate-request`) checks it, rewrites owner.conf's `RATE=` and
Inferno's `SAMPLE_RATE` together and restarts the endpoint (about 20 s to
`done`). A request it refuses, notably a reversal within 30 s of its last move,
is asked again at 10 s, doubling to 5 minutes (rate8). A Dante-side set (Dante
Switcher, Controller) reaches the same arbiter through patch 0005. Only 44.1 and
48 are offered; the page stores every Dante preset at all six Dante rates, so a
rate added to Inferno's list needs no resave (`OFFERED_RATES` in
`dsp-compiler/compile.mjs` is `[44100, 48000]`, a label kept in step).

**Open, by the operator's call on 2026-10-28.**
1. DONE, ACCEPTED 2026-10-29 02:16 UTC (handoff tail; `docs/design/kernel/RATE_REPORT_PLAN.md`):
   the rate-report modules and applier 1.6.0 are installed. Below is the item as it was opened.
   The gadget reports the Mac's last rate (operator: "can the gadget just report
   the last set sample rate?"). The rate controls read 0 whenever the Mac is not
   streaming, so with nothing open a Dante-side set is accepted against the Mac's
   choice, and a Mac-side change reaches the Pi only when an app next opens. The
   kernel already has the rate: every CoreAudio rate set sends SET_CUR, which
   calls `u_audio_set_{capture,playback}_srate` (2026-10-18 kprobe trace,
   `outputs/latency/rate882-dirtest-20261018/trace.sh`, handoff FOUND 03:03); the
   stock 6.18 `u_audio` rate getter returns it only while the stream is active.
   A patched `u_audio.ko` that returns the last set rate while the gadget is
   connected (0 again after a disconnect or bus reset, so a stale Mac never
   blocks the Dante side) would close both gaps. It is a kernel module beside the
   protected baseline: own name, hash-pinned installer, rollback to the stock
   module, the full battery. First, read-only: confirm with the trace (operator
   runs it with sudo) that a rate change with the Mac idle still sends SET_CUR,
   and read the Pi's 6.18 `u_audio.c` getter. Plan before building.
2. Faster detection of a Mac-side change (operator: worth doing, not urgent).
   The owner reads the rate controls once a second while open, and in that
   second the USB half re-primes about 57 times at the wrong rate. Checking every
   100 ms in the steward (off the loop thread) would cut it tenfold; fold it into
   the next owner build rather than spend a battery on it alone.
3. 96 kHz (and 88.2) on the real loop. Blocked on routing, not software: the
   loop is Pi `TX 1-16` -> Pulse (FF-PULSE-16-DX) `Input 49-64` -> MADI -> Metric
   Halo -> MADI -> Pulse `Output 49-64` -> Pi `RX 1-16`, and above 48 the Pulse's
   Dante card has 32 channels each way and MADI half its channels, so channels
   49-64 do not exist (handoff FOUND 2026-10-27 16:54). Dante subscriptions can be
   moved from a session (`netaudio subscription add/remove`, in Dante Switcher's
   tooling), but the Pulse's Dante-to-MADI routing and the Metric Halo's MADI
   loop cannot be reached through Dante. Ways forward: the operator routes one
   loop on channels that exist at every rate (Pulse Dante 17-32 or below, and the
   MADI and Metric Halo legs to match), left in place permanently so nothing is
   re-mapped on the fly; or a far end that is Dante only (DVS was tried
   2026-10-27: clean from the Pi, holes and about 19.8 ms from DVS itself), or a
   second Inferno instance as a reflector (the self-loop is impossible: Inferno
   ignores its own mDNS). `docs/design/dante/RATE96_PLAN.md` has the phases and the
   operator's answers; the 96 kHz candidate files exist
   (`config/asound-inferno-owner-rate96-candidate.conf`, `dsp-*@96000.dsp`).
4. Watch item: the first rate8 loaded hour (2026-10-28 15:48) had one 8-sample
   zero run on ch5-12 together, unexplained, no owner counter moved. If another
   one-flow hole appears on any owner, capture eth0's Dante flows through a loaded
   hour (`tools/diag/dante-pcap-zeros.py`).

**Rules that bit on 2026-10-28.**
- The gadget's rate controls report the Mac's rate only while it streams; for any
  rate test keep the silent hold client running (`outputs/latency/holdopen-20261028/
  hold.swift`, `usb-hold "USB 16x16" 32`), and set the Mac with `setrate.swift`.
- The arbiter's 30 s reversal guard counts from its own `done`, not from the Mac's
  change; rate8 retries, but a test that waits for `done` must match the newest
  result, not an older one in the journal window.
- The arbiter drives `usb16x16-dante` only; a candidate's `--rate-request-file`
  must point elsewhere (`/dev/shm/...`), so the arbiter path is tested on the
  installed service.
- `journalctl --since` with an absolute time reads it as the Pi's local time
  (EDT); use `-Nmin`.
- The soak fails on any Mac-side skipped IO cycle (`discontinuities` non-zero);
  rerun it, it is not the Pi.

## Current pickup — 2026-10-18: sample rate, step 6 (96 kHz end to end). (history).

You are picking up the USB 16x16 project (Raspberry Pi 5 UAC2 gadget, 16x16,
bridged to Dante through Inferno). Read `CLAUDE.md` (repo map), then
`PROJECT_HANDOFF.md`'s tail from the 2026-10-17 ACCEPTED entries to the end
(the multi-rate gadget, the 88.2 kHz finding, the 2026-10-18 ACCEPTED entry),
then `docs/design/dante/SAMPLE_RATE_DESIGN.md` from "Transparent switching" to the
end, then `history/experiments/multirate-gadget/MULTIRATE_GADGET_PLAN.md` (its last section is the
88.2 kHz rule). The handoff is authoritative where anything disagrees. The
operator was away for a few days from 2026-10-18; nothing was left running.

**Where it stands.** Point of record ACCEPTED 2026-10-18: the 2026-10-17 Dante
set (owner c8b484ac, plugin c6b012ae with patches 0001-0005, config 0a1688e1,
wrapper a6c3a197, `transport.conf` `RATE_REQUESTS=1`, the rate path unit,
applier 1.5.0, web 1.6.0) on the **multi-rate gadget**: `usb-16x16.service` runs
`/usr/local/sbin/setup-usb-16x16-rates` (d4f0ee7b, rates
`48000,44100,88200,96000`, bInterval 1) through the drop-in
`usb-16x16.service.d/10-rates.conf`, installed by
`history/installers/gadget/install-gadget-rates.sh` (its `rollback` restores the protected
48 kHz gadget, which it never writes). Level 338 / `daw_timeline` 490
(10.208 ms); five other anchors 328-350. The USB side offers four rates; the
Dante side still runs and offers 48 kHz only, so a Mac at another rate gives the
endpoint no USB audio (its USB half waits, `host_rate=mismatch`). Left at the
close: Mac at 48000, gadget, Statime and endpoint active, start check ok.

**The task: step 6, 96 kHz end to end** (design, "Revised steps", item 6): the
domain at 96 via Dante Switcher, the full battery and an hour on the loaded
preset, DSP inside its budget; only then does 96 join the arbiter's list and
the page's `OFFERED_RATES`. Start by surveying, read-only, what is missing on
the Pi side for the endpoint to run at 96: an Inferno config at 96 (only
`config/asound-inferno-owner-rate48*.conf` exist), the owner's `--rate 96000`
(step 3 made it a parameter; run it as a candidate through
`usb16x16-dante-candidate`), the DSP artifact at 96 (step 4d's per-rate store is
written, not installed), the arbiter's offered list, and the transport knobs per
rate (design, "Transport per rate"). Write that plan and tell the operator before
anything changes. Moving the domain is an outward change to every Dante device
(`dante-sync sync --rate 96000 --allow-band-up`; the Pulse, DVS, the D2USB and
the Pi's Inferno all move a band up and may drop channels): the operator's go,
at the Mac. Back to 48 the same way at the end.

**Measurement tools need two fixes before any reading at 96.**
`dante/measure-candidate.sh` hard-codes 48 kHz: the soak's "short"
check (`(seconds - 3) * 48000`, line ~140, which would pass a short capture at
96) and the `daw_timeline` milliseconds (`/ 48`, line ~218). The harness itself
follows the rate since 2026-10-17 (`continuous`, `bitexact` and `measure` all
report `sampleRate`); take the rate from the JSON. Harness `measure` at 96 was
used for the 2026-10-17 noise probes and works.

**Rules that bit on 2026-10-17/18.**
- At 88.2 kHz nothing may start audio for 10 s after a switch, or macOS passes
  silence on the device both ways until the next change (a macOS fault; the
  gadget's streams are correct). Dante Switcher's `sync` holds 10 s. 96 is not
  affected.
- After a reboot or gadget restart the Mac restores its last chosen rate; when
  it has none it takes the first listed (48000, which is why it is first).
- After a gadget re-enumeration CoreAudio once did not publish the device until
  the operator's `sudo killall coreaudiod` on the Mac.
- `systemctl restart usb-16x16.service` (password-free, the standard anchor) now
  restarts the multi-rate gadget. `sudo killall coreaudiod` is an accepted
  anchor too (used for the 2026-10-18 anchors).
- `daw_timeline` = lag + 152 on this gadget (it was + 188 on the protected one).
- Installs, gadget swaps, reboots, kernel tracing and `killall coreaudiod` are
  the operator's sudo. Password-free: `systemctl` on usb16x16-dante,
  usb16x16-statime and usb-16x16.service, and the candidate launcher.
- The gadget can be traced without rebuilding: `trace.sh` / `trace2.sh` in
  `outputs/latency/rate882-dirtest-20261018/` (kprobes: alt settings, stream
  starts, rate sets, and windowed per-packet IN/OUT length and content; the
  operator runs `on`/`off` with sudo). `setrate.swift` and `hold.swift` there set
  the Mac's rate and hold the device open with zeros.
- Monitors expire after 30 minutes; re-arm them for an hour soak.
- Never build on the Pi while the service runs. No transfers to or from the Pi
  during a measurement.

**Also owed, smaller:** a 17 MB root-owned `trace2.log` and `trace.log` in the
Pi's `/dev/shm/rate882/` (the operator can `sudo rm -r /dev/shm/rate882`; a reboot
clears it too); the per-rate DSP cost estimate on the page (admission); the
unidentified poller of the Pi's ARC port (since 2026-10-17); Dante Switcher's
88.2k hold has never run live.

## Current pickup — 2026-10-17: sample rate, step 5 (the multi-rate gadget). Start here.

You are picking up the USB 16x16 project (Raspberry Pi 5 UAC2 gadget, 16x16,
bridged to Dante through Inferno). Read `CLAUDE.md` (repo map), then
`PROJECT_HANDOFF.md`'s tail from the last ACCEPTED entry (2026-10-17), then
`docs/design/dante/SAMPLE_RATE_DESIGN.md` from "Transparent switching" to the
end, then `docs/design/dante/RESULTS.md`'s 2026-10-17 sections. The handoff is
authoritative where anything disagrees.

**Where it stands.** Point of record ACCEPTED 2026-10-17: owner c8b484ac
(`--rate`, the gadget-rate check, `--rate-request-file`, the unity-skip DSP
core), Inferno plugin c6b012ae (patches 0001-0005), config 0a1688e1, start
wrapper a6c3a197, `transport.conf` with `RATE_REQUESTS=1`, the rate path unit,
usb16x16-apply 1.5.0 (the `rate` kind: the arbiter), usb16x16-web 1.6.0.
Level 345 / `daw_timeline` 533 (11.104 ms). The whole stack is rate-aware but
offers 48 kHz only. A set to 48 restarts nothing; any other rate is refused.
Decided by the operator: the Mac decides the rate. Dante Switcher
(`~/Development/Dante Switcher`, private repo `squeaksquad/dante-switcher`)
owns the Mac side: it sets and watches the Metric Halo and the USB 16x16 and
sets every Dante device. DSP presets are compiled at all six rates. About 10 s
of dropout per change is acceptable. A DSP worker thread is acceptable only if
used at every rate (benches say it is not needed).

**The task: step 5, the multi-rate gadget, as an experiment.** The protected
gadget (`work/protected-baseline-2026-08-31/`, and the installed
`history/installers/gadget/setup-usb-16x16-req` that `usb-16x16.service` runs) offers
48000 only and must not be edited. Write a parallel setup script under a new
name (`setup-usb-16x16-multirate`: the same gadget with `c_srate` / `p_srate`
listing 44100,48000,88200,96000), with its own rollback to the protected one.
Then answer, by experiment with the operator at the Mac:
1. Does a CoreAudio rate change (Audio MIDI Setup, the DAW, `dante-sync`'s
   CoreAudio set) reach the gadget's `Capture Rate` / `Playback Rate` controls
   (`amixer -c UAC2Gadget cget iface=PCM,name='Capture Rate'`) cleanly?
2. Does the Mac re-open the device without it vanishing from the DAW?
3. Does sixteen-channel 24-bit audio hold at 96 kHz at 32 frames without the
   drops `req_number` fixed at 48 kHz (memory: "USB drops at small IO sizes")?
4. Which way does the Mac follow after a re-enumeration (design options (a)
   and (b))? "The Mac decides" makes this less important.

Write the script and plan, and tell the operator before anything touches the
USB side.

**Rules that bit on 2026-10-17.**
- Installs, the gadget swap and reboots are the operator's sudo.
- Password-free: `systemctl` on usb16x16-dante, usb16x16-statime and
  usb-16x16.service, and the candidate launcher.
- Never build on the Pi while the service runs.
- Candidate runs under `usb16x16-dante-candidate` cannot write
  `/run/usb16x16-dante/` (the launcher has no runtime directory), so meters
  and request files are exercised only on the installed form.
- A wait loop that uses `pgrep -f` over ssh matches its own command line.
- Today's anchors drew high (363, 379, 364 on the installed owner), so judge
  a level against a same-day control.
- The Mac occasionally misses two I/O cycles in both directions (one 64-frame
  all-channel hole with both CoreAudio discontinuity flags). The owner's
  counters tell it apart.
- `run-headtohead.sh` rebuilds the offline runner in
  `~/usb-16x16-work/dsp-verify/bridge-build/`, a path
  `install-web-control.sh` pins.
- The page must be staged with `web-ui/stage-page.sh`, only after the web
  service it needs is installed.

**Also owed, smaller:** the per-rate DSP cost estimate on the page
(admission, design DSP item 5); something on the network has polled the Pi's
ARC port with unknown opcodes since 2026-10-17 (control plane only,
unidentified); the installed owner's spread-8 impulse reading of 14:30 UTC
that day.

## Current pickup — 2026-10-13: the owner's stalls (closed 2026-10-14). Start here.

**Added 2026-10-13 10:45 UTC: first read done; read RESULTS.md's last
section before the paragraphs below.** The journal makes the stalls two
kinds (seven of eleven at a gadget departure, four not) and a separate
event of 3 to 6 ms, not the tail of the jitter. The gadget open and close
are on the steward thread, not the loop: the "owner's own doing" paragraph
below is wrong as written. A watcher runs on the Pi
(`diag/owner-sched-watch.py`, log in `/dev/shm/owner-sched-watch-*.log`):
after any minute whose `gap_us_max` is over 1.5 ms, read that minute's `S`
lines and the `E` lines marked `<--` before anything else. `--gap-trace`
is in `owner/main.cpp` (330c0e2e), not built. Next, with the operator's
word: gadget restarts under the watcher, then a `--gap-trace` candidate
(Pi build with the service stopped, `--gap-trace 1500 --log-every 1`,
check it with `--stall-at`).

**ACCEPTED 2026-10-14 ~21:05 UTC, newest: the sysctl file is part of the
Dante point of record; the owner's stalls are closed.** Handoff tail. The
idle kind was `kcompactd`; the gadget-restart late timer is left as found.
Next work is the operator's choice; still open from before: the
start-drawn loss of return packets (start check is the stopgap), a preset
and the fault paths at the accepted settings, `--tx-lead` under 128.

**Added 2026-10-14 21:00 UTC: the day is clean** (Pi: 1,179
minutes, worst gap 1,093 us, no resync; both Latency tabs 0 late, peaks
583 / 666 us). Awaiting only the operator's ACCEPTED of the sysctl file.
Noted, not a fault: Inferno's `flows RX` drifted onto CPU 0 at ~17:00 UTC
and waits ~400 us/s behind the interrupts there (RESULTS.md, last entry).

**Added 2026-10-14 01:27 UTC: the boot is done.** Value 0 after
it, service up by itself since 01:14:18 UTC, 331 / `daw_timeline` 519 on
the 01:20:16 anchor (the first anchor after the boot read 389, unexplained).
Owed now: read the journal for any minute over 1.5 ms since 01:21 UTC (a
day or more), the Ferrofish's Latency tab, his ACCEPTED.

**Added 2026-10-14 01:12 UTC: INSTALLED by the operator**
(`/etc/sysctl.d/90-usb16x16-compaction.conf`, 2db7c8b9). Owed: a boot (the
value must read 0 afterwards, start check `state=ok`, then a fresh anchor
and a noise probe), a day on it, the Ferrofish's Latency tab cleared and
read, his ACCEPTED. The watchers do not survive a boot; restart
`diag/owner-sched-watch.py` if a stall is to be caught.

**Added 2026-10-14 01:10 UTC: thirteen clean hours at 0; the
setting is staged as a file.** `sudo ./install-compaction-sysctl.sh` in
`~/usb-16x16-work/dante-mode/service/` is the operator's (b975d110, file
2db7c8b9, has a `rollback`). Check with `ls /etc/sysctl.d/` and `cat
/proc/sys/vm/compact_unevictable_allowed`. Then a boot, a day on it, and
his ACCEPTED.

**Added 2026-10-13 11:58 UTC: the setting is at 0 (runtime) and
the provocation is clean on two starts.** RESULTS.md's last section. The
service runs on it since 11:56:58 UTC with both watchers. Next: read the
journal for any minute over 1.5 ms since then
(`cat /proc/sys/vm/compact_unevictable_allowed` first; a reboot puts 1
back); after a clean day or so, stage `/etc/sysctl.d/` + installer +
rollback for the operator. The paragraph below is the step before.

**Added 2026-10-13 11:25 UTC: cause found for the idle kind, fix
untried.** RESULTS.md's last section. The idle stalls are `kcompactd`
migrating the owner's locked pages (provoked 3 of 3 with a traced
candidate); the gadget-restart kind is a late timer at the kernel's gadget
bind, one restart in four, harmless. Next is the operator's
`echo 0 | sudo tee /proc/sys/vm/compact_unevictable_allowed`, then
`provoke.sh` (in `~/usb-16x16-work/dante-mode/diag/stalls-20261013/`) on
the candidate `usb16x16-dante-owner-gaptrace` with the service stopped:
no `LOOPGAP` with `minor_faults` over 0 is the pass. Then hours on the
service, then a sysctl.d file as an install with a rollback. Check
`cat /proc/sys/vm/compact_unevictable_allowed` first: it is lost at a
reboot.

**State.** ACCEPTED 2026-10-13: the Dante service with both Inferno knobs
at 1 ms and the return queue at 96 is the point of record, 343,
`daw_timeline` 531 (11.062 ms). Handoff tail; RESULTS.md's last two
sections. It was running at 10:30 UTC on its 01:31:56 UTC start, nine
hours without a restart, resync or loop gap over 1.5 ms. Do not disturb it
without need: every endpoint start is a new draw and about one in four
comes up losing return packets (the start check restarts those; wait for
`state=ok` with the current InvocationID in
`/run/usb16x16-dante-startcheck/status` before measuring anything).

**The job, chosen by the operator: the owner's stalls.** Now and then the
owner's loop, which wakes every millisecond, is late by 4 to 6 ms. The
outgoing lead (128 frames) runs out, Inferno reports a playback overrun,
the owner logs `NETRESYNC dir=playback frames=N` and re-primes, and the
Mac hears tens of milliseconds of silence on all sixteen channels; the
level can also sit about 2 ms high afterwards until the USB side is next
re-primed. With the return queue at 96 its floor is about 46 frames, so a
stall of one to two milliseconds, harmless before, would now empty the
return too; none of that size has been seen.

Every instance in the record (`grep -n "NETRESYNC\|loop gap" RESULTS.md`):

| When (UTC) | Gap | Frames | Circumstance |
|---|---|---|---|
| 2026-10-10, owner 22fd2622's first start | 6.0 ms at 4.2 s; 3.7 ms at a cable replug | | near a start; the "early-start loop gap" |
| 2026-10-12 06:26:05 | 4,562 us | 91 | idle, two hours into a start, nothing in the journal, Mac awake |
| 2026-10-12 12:25:56 | 3,935 us | 60 | a candidate, within a second of a gadget restart |
| 2026-10-12 20:58:49 | 4,388 us | 83 | during a noise run, 13 s after a 4 s tcpdump ended; 54 ms of silence at the Mac |
| 2026-10-12 23:34:22 | 3.8 ms | 54 | a candidate, at a gadget restart 68 s into its start |

Two kinds are mixed there and should be separated first. Those at a
gadget restart may be the owner's own doing: it closes and reopens the
gadget's PCMs on its real-time loop thread (`owner/main.cpp`, the
`snd_pcm_close` / `snd_pcm_open` around lines 898 to 1080), and those
calls can block. Those at idle or under signal (06:26, 20:58) have no
such cause in view. Not yet looked at for any of them: what else was
running on that core, which thread was late (the loop, or Inferno's
`flows TX` at FIFO 81 / `flows RX` at FIFO 80 above the loop's 79), the
kernel's own latency.

**What exists to work with.** The owner's per-interval `gap_us_max` (the
service logs once a minute, so it gives the minute and not the instant;
candidates run with `--log-every 1`); its `THREADS` lines; `--stall-at` /
`--stall-ms`, a test-only injected stall, for checking any detector;
password-free on the Pi: `/usr/local/sbin/run-cyclictest-safe.sh` and
`/usr/local/sbin/usb16x16-stall-tuning` (governor, IRQ pinning; pinning
was tried on 2026-10-11 for the ARP holes and removed);
`tools/diag/eth-tx-watch.py`; the handoff's Phase 6 material on
scheduler latency and the AES67 bridge's gap bar
(`outputs/latency/phase6-gapbar-20260907/`), where the same class of
event was chased on the bridge: grep the handoff for it before designing
anything. A diagnostic owner build is a Pi build, service stopped, and a
candidate run, not an install.

**Rules that bind here.** Search the handoff and RESULTS.md first.
Nothing heavy on the Pi while the service carries audio (no builds,
transfers or filesystem walks). Candidate starts are not covered by the
start check: judge them by the receive rate
(`usb16x16-dante-startcheck --classify`). A rare event needs hours, not
ten-minute soaks. One variable at a time; nothing concluded or proposed
for install from one start. Installs and tcpdump are the operator's sudo.

**Also open, not this session's job unless he says:** the start-drawn
loss of return packets (between the Ferrofish, the Netgear GS305EP and
the Pi's port; a view of the wire that is not the Pi's is what would
split it); a boot, a preset and the fault paths at the accepted settings;
`--tx-lead` under 128 made 2 ms holes and why is unread.

## Current pickup — 2026-10-12: the Dante service has DSP, an applier and a page; its owed list is done. Start here.

**Added 2026-10-12 03:45 UTC: the three fault paths were run direct; read
this before the CHOSEN block below.** Handoff tail (two FOUND, one
MEASURED) and the last three sections of `docs/design/dante/RESULTS.md`.
Controller restart: PASS, no cost. Mac sleep, three times: the service
rides through (silence and a new level each time), but the first wake left
four-sample zero runs on a 32-sample grid on the return for at least nine
minutes; not reproduced in two more sleeps, hop not located; RESULTS.md
says what to do on a recurrence before touching anything. eth0 down 20 s
(software, the cable is the PoE feed): **FAIL**, Statime exits, the owner
restarts with it, panics three times with no IPv4 address and the unit's
start limit leaves it `failed` until a manual start (fixed the same hour,
next paragraph). The service is `direct` with meters.
**Unit fix, installed 04:02 UTC:** `/etc/systemd/system/usb16x16-dante.service`
is now 27b68877 (`service/usb16x16-dante-dsp-linkwait.service`: after the
clock wait, wait without limit for eth0's carrier and address; rollback
`install-dante-unit-update.sh rollback` to 9f5289dd). On it the 20 s bounce
comes back unaided on one start, `NRestarts` 0, 9 s after the link returns,
level stepping 2 (498 on the 04:02:43 process). So Ethernet loss now
passes at the cost of an endpoint restart. Open, the operator's to choose:
the sleep episode (do the recurrence procedure if it shows); making Statime
survive a link loss so the owner is not restarted; a loss of minutes; a
real carrier loss; the three paths with a preset.
**INSTALLED 04:15 UTC and measured:** `service/90-usb16x16-eth0-carrier.conf`
(NetworkManager `ignore-carrier` for eth0; `install-eth0-carrier.sh
rollback` removes it). A real 23 s pull of the Pi's cable then rode
through: same owner and Statime processes, no resync, level 488 before and
after, silence for the pull plus 2 s. The Pi stays up on the Mac's USB
port with the PoE cable out (rail lowest 4.92 V, no undervoltage flag), so
real pulls are a usable test here. Statime is not patched (handoff, the
STAGED entry of 04:12, says why). Battery and loaded hour PASSED on it 04:30-05:47 UTC (509 /
`daw_timeline` 697, 14.521 ms; the band is now 465 to 509); ACCEPTED by
the operator 2026-10-12: this form is the Dante point of record. Next, in
another session by his choice: the owner's stalls.
**Since then (11:30-11:55 UTC):** the operator turned AES67 mode off on
the Ferrofish and rebooted it. The service rode through; the level read
605 afterwards and 507 after a gadget restart: the Dante clock moved while
the leader rebooted and two transmit re-primes left about 94 frames on the
USB side (RESULTS.md, last two sections). A leader reboot therefore wants
a fresh anchor afterwards. The AES67 rollback now also needs AES67 mode
back on and a Ferrofish reboot. Level 507 on the 11:50:22 anchor.

**INSTALLED 2026-10-13 01:31 UTC, newest: the low-latency set is in
service and passed the battery and a loaded hour on the installed form:
343, `daw_timeline` 531 (11.062 ms).** Handoff tail. Config a91f5766,
wrapper 882f48ac, `transport.conf` 821bc306, Ferrofish 1.0 msec, start
check installed. Awaiting the operator's ACCEPTED (ask; do not assume).
Owed with it: a boot on these files, a preset and the fault paths at
these settings. Then, his stated order: explore the issues, which are the
start-drawn loss of return packets (cause between the Ferrofish, the
GS305EP and the Pi's port; the start check is the stopgap) and the owner
stall (4.4 ms at 20:58 UTC on 2026-10-12). Rollback
`install-dante-lowlatency.sh rollback`.

**STAGED 2026-10-13 01:18 UTC, newest: both latency gains, measured and
ready.** Both Inferno knobs at 1 ms plus the return queue at 96 read 328,
`daw_timeline` 516 (10.750 ms) through a battery and a loaded hour on a
candidate start, about 3 ms under the service. Installer
`service/install-dante-lowlatency.sh` (2328c77e, on the Pi; three files,
one rollback), the operator's sudo. First check what is installed:
`sha256sum /etc/usb16x16/dante/asound-inferno-owner.conf
/usr/local/libexec/usb16x16-dante/usb16x16-dante-start` (924cfa99 +
1f83825b is the old pair, a91f5766 + 882f48ac the new) and `cat
/etc/usb16x16/dante/transport.conf`. If installed: owed the battery and a
loaded hour on the installed form, on a start the check has passed
(`state=ok` in the status file), then his ACCEPTED. RESULTS.md's last
section says what the figures rest on and what the lower queue gives up.

**INSTALLED 2026-10-12 23:01 UTC, newest: the start check is in service
and has acted once** (a short start at 23:03:45 restarted after 65 s, the
next read whole). Handoff tail. Before any measurement after an endpoint
start, wait for `state=ok` with the current InvocationID in
`/run/usb16x16-dante-startcheck/status`. Owed: a boot with it; the stop at
four restarts on the real unit; the operator's ACCEPTED. In service:
Ferrofish 1.0 msec, config 924cfa99 (2 ms), 494 / 682 on the 23:06:15
anchor. Still open underneath: the cause of the loss; the owner stall;
the return queue at 96; 1 ms on both knobs.

**STAGED 2026-10-12 22:00 UTC, newest.** A start check for the service
(`service/usb16x16-dante-startcheck`, its oneshot unit, and
`install-dante-startcheck.sh`, on the Pi, the operator's sudo): after each
endpoint start it reads eth0's received audio frame rate and restarts the
endpoint if a flow is losing packets, at most four times. Check whether it
is installed: `systemctl is-enabled usb16x16-dante-startcheck`. If it is,
owed: watch it act on a short start (`journalctl -u
usb16x16-dante-startcheck`, `/run/usb16x16-dante-startcheck/status`), and a
boot; and remember that an endpoint restart may now be followed about 65 s
later by another one, so wait for `state=ok` in the status file before
measuring. `usb16x16-dante-startcheck --dry-run` judges a start without
root. The operator keeps the Ferrofish at 1.0 msec; the switch is the
Netgear GS305EP.

**MEASURED 2026-10-12 21:40 UTC, newest; read with the block under it.**
The Ferrofish's device latency is now 1.0 msec (operator): it sends
16-frame packets, 3,000 a second a flow. The loss is unchanged in count
(about 807 packets a second on 3 starts of 9), so a bad start now has
16-sample holes. START CHECK, replaces the noise probe (which hears only
channel 2 and missed holes on channels 5 to 12): on the Pi, `ethtool -S
eth0 | grep rx_256_511_byte_frames` twice ten seconds apart must give
6,000 a second; about 800 short is a bad start, restart and re-check.
Cause still between the Ferrofish, the switch and the Pi's port: next is
a view of the wire that is not the Pi's (switch port counters or mirror;
a multicast flow captured on a second machine), or a start-check in the
service as a stopgap. In service: start 21:34:19 at full rate, soak PASS,
472 / 660.

**FOUND 2026-10-12 21:05 UTC. READ THIS FIRST.** The four-sample holes are
located: on a start with holes, one of the Ferrofish's two return flows
(8 channels, 4-frame packets, 12,000 a second) is missing the packet due
80 to 120 us after the Pi's own transmit burst, about half the time, and
those packets never reach the Pi's port (MAC counters clean). The Pi's
transmit is whole. RESULTS.md's last section; `diag/dante-pcap-zeros.py`
reads a capture (tcpdump needs the operator's sudo; the command pattern
is in that section's evidence and the tool's header). Proposed and
awaiting the operator: Ferrofish device latency 1 msec in Dante
Controller (AES67 mode stays off), then one capture to see the packet
size and ten starts with noise probes. If he has done it, check first
what the Ferrofish's packets look like now. Until the loss is gone: a
noise probe after every endpoint start, restart on holes. In service:
config 924cfa99 (2 ms), 488 on the 21:02:42 UTC anchor. Open besides: the
owner stall (4.4 ms at 20:58:49, during a capture's noise run); the
return queue at 96 (owed five anchors an arm); 1 ms on both knobs (388 /
576 on a clean start, worth retrying once starts are clean).

**FOUND 2026-10-12 17:00 UTC. READ THIS FIRST; it overrides the two blocks
under it where they differ.** The four-sample holes (about 5 % of
samples, one position modulo 32, Dante side of the owner, Ferrofish 0
late) are drawn by endpoint starts at 2 ms as well: 4 service starts of
12 on the point of record's config, against 3 of 7 at 1 ms. Not unequal
knobs, not 1 ms as such. First seen 12:40 UTC on 2026-10-12; before that
day dozens of probed starts had none. Untested suspects: the Ferrofish
out of AES67 mode since 11:29 UTC that day; some forty endpoint restarts
minutes apart. RESULTS.md's last section has the counts and four ways to
locate it (Pi self-subscribed in Controller; Ferrofish back in AES67
mode; eth0 capture; spaced starts). RULE: a noise probe after every
endpoint start before reading anything; on holes, restart and probe
again. After about twenty endpoint restarts the Mac's input goes silent
(harness: no return, `rawInputPeak` 0.0, while the owner's `back_peak`
shows signal); a gadget restart fixes it. In service at 17:00 UTC: config
924cfa99 (2 ms), start 16:51:32, probe clean.
Also done that afternoon: a queue-depth sweep (RESULTS.md, the section
before last). `--rx-queue` 96 was clean on one start (return floor 44),
expected gain 48 samples, not yet shown: owed five anchors an arm, then
battery and hour. `--tx-lead` below 128 made 2 ms holes; leave it.

**FOUND 2026-10-12 15:20 UTC, read before the DONE block: 1 ms is NOT fit
for service.** Installed at 1 ms / 1 ms the service had four-sample holes
(5.7 % of samples, one position modulo 32, Ferrofish 0 late) on two starts
of five; with the candidates, three starts of seven. It is a draw at each
endpoint start, not unequal knobs: that reading in the DONE block is
retracted. RESULTS.md's last section. First thing: `sha256sum
/etc/usb16x16/dante/asound-inferno-owner.conf` (a91f5766 is 1 ms and
means the rollback has not been run: `sudo ./install-dante-latency.sh
rollback`, his; 924cfa99 is the point of record) and a noise probe on
whatever start is running. A noise probe after EVERY endpoint start from
now on. Next if 1 ms is wanted: locate the phase (eth0 capture on a start
with holes and one without; `flows_tx.rs`, how the first timestamp is
chosen). `TX_LATENCY_NS` alone at 1 ms (about 40 samples) was clean on
one start only. The 02:02 UTC sleep episode has the same signature.

**DONE 2026-10-12 12:00-14:56 UTC: the 1 ms experiment below was run; its
result is STAGED, not installed. Read this before the CHOSEN block.**
RESULTS.md's last section and the handoff's last two entries. Both knobs
at 1 ms (`config/asound-inferno-owner-both1ms.conf`, a91f5766) passed five
anchors (374 to 392), the battery and a loaded hour on a candidate start:
388, `daw_timeline` 576 (12.000 ms), about 100 samples under the day's
control (470 to 511). `TX_LATENCY_NS` alone at 1 ms was clean (438 to
463). `RX_LATENCY_NS` alone at 1 ms FAILED with four-sample holes on 5 %
of samples while the Ferrofish reported 0 late: keep the two equal, always;
why is not read. Staged: `service/install-dante-latency.sh` (b4d984be, on
the Pi), the operator's sudo, then `systemctl restart usb16x16-dante` and
a gadget restart. Check first whether it is installed (`sha256sum
/etc/usb16x16/dante/asound-inferno-owner.conf`: 924cfa99 is 2 ms,
a91f5766 is 1 ms). Owed after install: noise + 4 x 800 + 3,600 s on the
installed form, then his ACCEPTED; the Ferrofish's Peak and Late over the
candidate's hour (his read, asked for); a preset and the fault paths at
1 ms (a 4.6 ms owner stall is five windows late there); the mechanism of
the unequal-knob holes. The service runs the accepted 2 ms form, 474 on
the 14:54:02 UTC anchor. Rule from the day: after many gadget restarts
the Mac can stop listing the device; one more gadget restart restored it.
The anchor script used is not in the repo: per anchor, gadget restart,
30 s, `measure-candidate.sh noise 32`, `USB16X16_OTHER_LOAD=0.1
measure-candidate.sh 32 400`.

**CHOSEN 2026-10-12 for the next session: Inferno latency at 1 ms.**
Before-reads first (`journalctl -u usb16x16-dante -n 3`, `NRestarts`, the
neighbour entry, a noise probe for the level: 507 on the 11:50:22 UTC
anchor unless something has re-primed since; the stalls move it by 2).
The Ferrofish's own device latency reads 0.25 msec and it applies 2 msec
to the Pi's flows because that is what the Pi advertises; its Latency tab
for those flows read peak 583 us, average 550 us on 2026-10-12 with AES67
mode off. Both `RX_LATENCY_NS` and `TX_LATENCY_NS` are 2,000,000
in `/etc/usb16x16/dante/asound-inferno-owner.conf` (repo
`history/installers/dante/config/asound-inferno-owner.conf`); 2 ms is the only
value below the 10 ms default ever run, nothing at 1 ms is in the record.
Each is a receive latency for one direction and the two knobs are crossed
in this Inferno revision (RESULTS.md, "Latency settings as wired"): after
each change check which direction moved (Controller shows the Ferrofish's
figure for the Pi's flows as "USB-16x16-Inferno @ N msec"). Expected gain
about 48 samples per direction, 96 (2 ms) for both. The risk is the Pi to
Ferrofish direction: a packet later than the setting is dropped silently
(holes, not a latency change), and the Ferrofish's Latency tab has shown
the Pi's packets peaking at 708 us (2026-10-12) with a cluster near 0.9 ms
on an earlier night, so 0.1 to 0.3 ms of margin at 1 ms. How: one
direction at a time, the Pi's receive side first; a copy of the config
with one value changed, run through `usb16x16-dante-candidate start
<binary> CONFIG=...` with the service stopped, nothing installed; judge by
the noise probe, a soak and the Ferrofish's Late count read by the
operator, then the battery and an hour before anything is proposed. Any
level comparison needs the same kind of anchor on both arms (a gadget
restart under the running process), since a candidate start is itself a
new draw; the expected gain per direction (48) is about the size of the
draw band (465 to 509), so read several anchors per arm or compare within
one process if the setting can be changed without a re-prime (it cannot
through the config file: it is read at open). Check
first whether the Ferrofish accepts 1 ms at all for these flows. A five-minute pull also rode through (11:10 UTC, 511 before
and after). FOUND the same night: an unexplained 4.6 ms owner stall at
idle at 06:26:05 UTC, a 91-frame resync, level 509 to 511 (RESULTS.md,
last section): the loop-gap item, now also away from a start. Untested: a
pull during audio, the fault paths with a preset, the sleep episode's
cause.

## Current pickup — 2026-10-09: Dante (Inferno) is the development line; the alsaloop prototype reads level with AES67

Read the handoff's last two entries (`DONE 2026-10-08 / 09` and `DECIDED
2026-10-09`), then `docs/design/dante/RESULTS.md` from "Stage 2 gates after the
first night" to its end, then `docs/design/dante/PLAN.md` stage 3a. The sections
below this one describe the AES67 service; they are the rollback, not the
work.

**Do not be misled by the Pi's state.** `usb16x16-aes67.service` is stopped on
purpose and stays stopped. It is still enabled, so if the Pi has rebooted it
will be running against routing that no longer feeds it: a silent return and
host-absent cycling there are expected, not a fault to chase. Check uptime
first. The operator has given standing permission for `sudo systemctl start`
and `stop` of that one unit; every other root command on the Pi still needs
his go, and Statime and the prototype are root processes he starts in his own
terminals.

**What exists.** On the Pi under `~/usb-16x16-work/dante-mode/`: the Statime
fork and the Inferno ALSA plugin, built; the probe; the prototype wrapper;
configs. In the repo under `dante/`: the same scripts,
`measure-candidate.sh` for the Mac harness (impulse runs, `noise`, `soak`),
`SOURCES.lock`, `RESULTS.md`, `PLAN.md`. Nothing is a service and nothing
starts at boot.

**How to bring the Dante path up** (the operator runs the two sudo lines):

1. `sudo systemctl stop usb16x16-aes67` if it is active. Never with Statime
   already running: they use the same PTP ports.
2. Terminal 1: `sudo ~/usb-16x16-work/dante-mode/statime/target/release/statime -c ~/usb-16x16-work/dante-mode/config/statime-first-run.toml`.
   Its repeating `got DelayReq, master operation not implemented` warning is
   noise.
3. Terminal 2: `sudo SYNC=pitch ~/usb-16x16-work/dante-mode/run-alsaloop-prototype.sh 3600 5000 2000000`
   (seconds, `alsaloop` microseconds per direction, Inferno latency in ns).
4. In Dante Controller the device is `USB-16x16-Inferno`. If the Pi's receive
   cells stay orange, reload device information before concluding anything.
5. If `USB 16x16` is missing from the Mac's audio devices although USB shows
   it, `sudo killall coreaudiod` on the Mac.

**Figures to hold on to** (all from one night, prototype, conditions in
RESULTS.md): RTL at 32 frames 884 samples, 18.417 ms; harness 705 samples,
four loaded 800-impulse runs, spread 0; 600 s sixteen-channel soak PASS; noise
probe clean. AES67 record for scale: 703 / 891 (18.563 ms). Bit transparency
of the Inferno endpoint itself passed over 30 minutes with
`TX_SOURCE_BIT_DEPTH=24`. An xrun with audio flowing costs about 5.7 s.

**Rules the night produced.**

- One process per Inferno device: stop the prototype before running the probe
  and the reverse.
- Never design a recovery that re-prepares the Inferno PCM; it is a
  six-second dropout.
- The harness and RTL Utility never share the device; ask for RTL to be
  closed before `measure-candidate.sh`.
- `dns-sd` browsing from the Mac is not a stand-in for what Controller sees.
- Background measurement commands piped through `grep` show nothing until
  they end; do not read silence as a hang.
- A `sudo` over ssh from Claude Code was blocked once by the permission layer
  and passed later; if it is blocked, hand him the command.

**Added 2026-10-09 ~14:45 UTC (second session, no audio run).** Item 3 below
now has its design, `docs/design/dante/OWNER_DESIGN.md`: read it whole before
touching the owner, and RESULTS.md's last section for what it rests on. Two
readings changed the picture: an ioplug only xruns when the plugin's pointer
says so, and the transmit thread sends whatever the mmap buffer holds, so a
late write is an echo of the previous lap, not zeros. Steps 1 to 3 of
the design PASSED the same day (17:58-18:08 UTC, RESULTS.md's last three
sections): the free-run resync on the stock and the patched plugin (a 100 ms
stall cost about 21 ms beyond itself against 5.7 s), and the stale-lap
reading confirmed with the zero-behind rule as its fix. The operator accepted
the patch and running as root by hand. On the Pi: probe 381f348c
(`--free-run`, `--hold-forward`, `--zero-behind`), patched plugin 55dee5d8 in
`plugins/xrun-option/` (select with `INFERNO_PLUGIN_DIR` and
`INFERNO_CONFIG=.../config/asound-inferno-freerun.conf`), stock ca99efd7
still in `inferno/target/release`. Steps 4 passed (an hour as root, zero resyncs) and the USB half is written and
has run once as root: owner 48d51783 on the Pi, `sudo
~/usb-16x16-work/dante-mode/run-owner.sh [SECONDS] --log-every 1` (`NO_USB=1`
for the network half alone), RTL 14.646 ms at 32 by the operator on its first
start (one reading, servo still settling). Read RESULTS.md's last three
sections and the "Changes made while building the USB half" block at the top
of OWNER_DESIGN.md. **Done 21:13-21:39 UTC on one start with `--seed-ppm -15`: noise probe clean, 4 x 800 loaded impulses all 516 samples (10.750 ms) spread 0, 600 s soak PASS; the return-queue reading is an artefact, not delay.** Still owed from the list that follows: RTL on a battery start, (c) and (d), bit transparency through the owner, the extended hour, and taking the artefact out of the return servo's input. The list as written before the battery: (a) `measure-candidate.sh noise 32`
then `measure-candidate.sh 32 800` against a running owner, RTL closed: spread
0 or impulses 37 apart settles the return-queue question; (b) start with
`--seed-ppm -15` (the Mac read 15.3 ppm slow) and check both depths start and
stay at 128 / 144; (c) the open/close, DAW quit and `usb-16x16.service`
restart checks of step 5, none of which has been exercised: the Mac held both
streams for the whole first run; (d) three starts, harness and RTL on each.
The resync must
forward a margin past the deficit (the clock moved 4 to 5 frames in between).

**Added 2026-10-10 15:16 UTC.** The Mac is healthy after the reboot (noise
probe clean) and a third fresh anchor is in: owner d4ebd576 started after the
reboot reads harness 482, RTL 670 (13.958 ms) at 32, plus 188 exactly. Fresh
anchors are 507 / 489 / 482 harness, 695 / 677 / 670 RTL, span 25, mean 493 /
681 (14.18 ms); quote the three, not one. The first two items of the owed
list below are done, except that the `usb-16x16.service` restart under a
running owner (the untested fault path) was not the way this anchor was
drawn and is still owed, as is the battery on one fresh anchor. The
`error_lines` in `measure-candidate.sh` output are Inferno refusing unknown
control opcodes, not faults. Bring-up after a Mac reboot is only Statime and
`run-owner.sh` on the Pi.

**ACCEPTED 2026-10-11 09:15 UTC: the installed services are the Dante point
of record (465 / `daw_timeline` 653, 13.604 ms; band 465 to 507). Start
here.** Both services are running and enabled at boot. The next work is DSP
for the Dante owner (`docs/design/dsp/DSP_MODE_DESIGN.md` and
`LIVE_COEFFICIENTS_DESIGN.md` describe the stage in the AES67 bridge;
`OWNER_DESIGN.md` says where it would sit in the owner, which today copies
integers and has no float stage). Before relying on the candidate launcher:
check which copy is on the Pi (`sha256sum /usr/local/sbin/usb16x16-dante-candidate`): 8afe885c and earlier cannot start an owner (the last of three faults: `/run` is noexec); if it is not e20b9874 ask the operator to run
`sudo ~/usb-16x16-work/dante-mode/service/install-dante-candidate-launcher.sh`, then try it once with the accepted binary as in the
09:05 block below. Rules that this day produced: an acceptance needs a
3,600 s soak; check `ip -s neigh` stays REACHABLE for any Dante receiver;
the Mac cannot send true full scale; `daw_timeline` is the accepted RTL
figure; the session cannot reboot the Pi or add sudo rules by itself.

**Added 2026-10-11 09:05 UTC.** The installed services passed everything
owed on them: a reboot coming up on Dante unaided, then on a fresh anchor
noise + 4 x 800 (465 / `daw_timeline` 653, 13.604 ms) + a 3,600 s soak PASS.
Awaiting only the operator's ACCEPTED for the installed form. Fresh draws
now span 465 to 507. The candidate launcher on the Pi is the buggy 252c07d8
(refuses every start); the fixed 8b4b5d92 is staged in
`~/usb-16x16-work/dante-mode/service/` for his `sudo
./install-dante-candidate-launcher.sh`, then try it: stop the service,
`sudo -n /usr/local/sbin/usb16x16-dante-candidate start
/home/bdimaio/usb-16x16-work/dante-mode/owner/usb16x16-dante-owner
--log-every 1`, check it runs as `usb16x16-dante` with FIFO threads, `...
stop`, start the service. This supersedes the "owed" list of the block
below.

**INSTALLED 2026-10-11 07:45 UTC. Read this first.** ACCEPTED by the
operator the same morning: owner 22fd2622 on plugin 0ee61f2f is the Dante
point of record, 472 / `daw_timeline` 660 (13.750 ms) at 32 frames, with a
loaded hour behind it. It now runs as two services on the Pi, enabled at
boot: `usb16x16-statime.service` and `usb16x16-dante.service` (user
`usb16x16-dante` with two capabilities; `dante/service/`). Operate
with `sudo -n /usr/bin/systemctl start|stop|restart usb16x16-dante` (and
`usb16x16-statime`); fresh anchor: `sudo -n /usr/bin/systemctl restart
usb-16x16.service`; logs: `journalctl -u usb16x16-dante`. The old
`run-owner.sh` sudo rule is gone. Owed on the installed form: a reboot test
(operator's), then noise + 4 x 800 + 3,600 s soak on a fresh anchor, then
his ACCEPTED. Candidate builds: once the operator has run
`install-dante-candidate-launcher.sh`, stop the service and use `sudo -n
/usr/local/sbin/usb16x16-dante-candidate start <binary under
dante-mode/owner/> [PLUGIN_DIR=...] [CONFIG=...] [options]`, `... stop`,
then start the service again. Next work: DSP for the Dante owner; the web
page still reads the AES67 service's state. Open: the early-start loop gap.

**Added 2026-10-11 06:15 UTC. Read this first.** Fixed, as far as two hours
show. Owner 22fd2622 on plugin 0ee61f2f (patch 0003), unpinned, passed the
battery and a 3,600 s loaded soak on one fresh anchor: 472 / `daw_timeline`
660 (13.750 ms), soak PASS; an hour on the diagnostic owner before it also
clean. Awaiting the operator: ACCEPTED for 22fd2622 + 0ee61f2f, and making
`plugins/xrun-option-retry1-confirm` the `run-owner.sh` default (today it
still defaults to 5c6b1c0a, which has the ARP fault, so start the owner with
`INFERNO_PLUGIN_DIR=/home/bdimaio/usb-16x16-work/dante-mode/plugins/xrun-option-retry1-confirm`).
IRQ pinning is removed. Open: the early-start stall (a loop gap of some ms
in the first 30 s of some starts); persistence.

**Added 2026-10-11 03:55 UTC. Read this first; it supersedes the 02:50
block's suspect.** The holes are ARP, not the Ethernet controller: the
Ferrofish ignores the Pi's unicast ARP probes, the neighbour entry failed
every 8 s and each re-resolution queued all flows' packets (now and then
for 5-10 ms). Shown by `eth-tx-watch.py` (zero bytes in flight during a
hole) and `ip -s neigh show 169.254.248.189 dev eth0` (DELAY/PROBE cycle).
Fix: `patches/0003` (MSG_CONFIRM after each keepalive), plugin 0ee61f2f in
`plugins/xrun-option-retry1-confirm/`; the entry now stays REACHABLE. A
loaded hour on it started 03:54:38 UTC on the diagnostic owner (pinned,
`OWNER_CPUS=2,3`, IRQs on CPU 1). To do: read that hour; a second hour;
then accepted owner 22fd2622 + 0ee61f2f unpinned: battery and loaded hour;
make it the `run-owner.sh` default only after that; undo the IRQ pinning
(`sudo -n /usr/local/sbin/usb16x16-stall-tuning irqs unpin`) unless needed.
Check the neighbour state first whenever a Dante receiver changes.

**Added 2026-10-11 02:50 UTC. Read this first.** Pinning (IRQs to CPU 1,
owner to CPUs 2-3) did not stop the holes: one in its hour. The suspect is
now the Pi 5's Ethernet controller: a known RP1 MACB transmit stall (missed
TSTART), one `TX stall detected ... re-kicking TSTART` in this boot's kernel
log, upstream patch thread June 2026. `tools/diag/eth-tx-watch.py`
watches eth0's in-flight bytes and tx counter at 2 kHz without root; run it
on CPU 0 beside a soak and match its EVENT lines to the owner's `back_holes`
times. State on the Pi: IRQ pinning in place (`sudo -n
/usr/local/sbin/usb16x16-stall-tuning irqs unpin` reverts), diagnostic owner
0d13ee3c with `OWNER_CPUS=2,3` on plugin 5c6b1c0a.

**Added 2026-10-11 01:40 UTC. Read this first.** A hole is a burst of the
Pi's transmit packets reaching the Ferrofish up to 10 ms late (Dante
Controller, Ferrofish Latency tab: peak 10.1 ms, Late 52 = 13 packets x 4
flows for one hole; the other direction 0 late). Plugin 55dee5d8 has it too
(one hole in its hour), so the retry patch is cleared. Inferno's TX thread
reports no lag and the clock did not move: the delay is after `send` (Pi
kernel TX path, NIC, or switch). Unmeasured hypothesis: eth0's IRQ lives on
CPU 0 with ordinary-priority softirq work while FIFO 79-81 threads float.
Next: eth0 capture across a hole (root), or a per-core starvation monitor,
then try pinning (IRQ and threads) as the fix, an hour each.

**Added 2026-10-11 00:35 UTC. Read this first.** The holes are located to
the Dante side: diagnostic owner 0d13ee3c (`OWNER_BIN=usb16x16-dante-owner-diag`,
prints `out_holes=N/max back_holes=N/max`) counted none on the stream from
the Mac and both of an hour's two holes on the stream back from Inferno.
Mac, USB and the owner's copy are cleared. Left: Inferno TX, network to the
Ferrofish, Ferrofish + Metric Halo loop, network back, Inferno RX. Inferno
logs nothing when it happens. To separate next, one variable at a time, an
hour each: plugin 55dee5d8; the Ferrofish looping without the Metric Halo
(operator's routing); and read the Ferrofish's late-packet counts in Dante
Controller. The diagnostic owner is what is running on the Pi.

**Added 2026-10-10 23:30 UTC. Read this first.** The loaded hour FAILED: two
holes of 224 and 352 zeros on all sixteen channels in 3,600 s, nothing on
the Pi. Two more of the same in the bit-exact runs (the 22:15 block's
"checker's allocation" attribution is withdrawn). Four in about 100 minutes,
each a multiple of 32 samples, not located: Mac output, or consecutive Dante
packets lost or late in one direction. All on plugin 5c6b1c0a, with too
little all-channel time on 55dee5d8 to compare. Ten-minute soaks cannot see
this. First job: a diagnostic owner build counting all-channel zero runs on
the gadget stream and the Dante stream, then a soak until a hole occurs;
then an hour on 55dee5d8 if the hole is on the Dante side.

**Added 2026-10-10 22:15 UTC.** Bit transparency through the owner: PASS for
every code a Mac can send (`usb16x16-latency bitexact --seconds 600`, 460.8 M
samples, 16 channels). FOUND on the way: macOS multiplies by 0.999998 on
output and again on input for this device, so nothing from a CoreAudio float
client is bit-exact and codes beyond +/-8388590 cannot be sent; the returned
0.25 impulse has read 0.24999902 since 2026-09-03 for this reason. The
`bitexact` signal is full-scale noise on all sixteen outputs: have the
monitors muted. Owed: the loaded hour, persistence.

**Added 2026-10-10 20:31 UTC.** Plugin 5c6b1c0a is in service (operator's
decision) and passed the full battery on a fresh anchor: 473 / `daw_timeline`
661 (13.771 ms), soak PASS. `run-owner.sh` defaults to it now. Running on the
Pi: 22fd2622 on 5c6b1c0a from 20:04:22 UTC, detached. ACCEPTED by the operator:
that pair is the point of record. Owed: bit transparency through the owner, the
loaded hour, persistence. This supersedes the 19:58 block.

**Added 2026-10-10 19:58 UTC.** Plugin 5c6b1c0a as root: sixteen receive
channels in 28 to 31 s against 69 s, no resync. Not in service: no audio
measurement on it yet; select it with `run-owner.sh 0
INFERNO_PLUGIN_DIR=.../plugins/xrun-option-retry1 --log-every 1` (the script
now takes NAME=value arguments). In service: 22fd2622 on 55dee5d8 from
19:53:25 UTC, level 492 / 680 on that start. Owed: decide on 5c6b1c0a and
battery it; bit transparency through the owner; the loaded hour;
persistence.

**Added 2026-10-10 19:40 UTC.** 22fd2622 passed the full battery on a fresh
anchor (gadget restart): harness 506, `daw_timeline` 694 (14.458 ms), soak
PASS; four clean starts since its one 6 ms stall. ACCEPTED by the operator
the same evening: 22fd2622 is the point of record, d4ebd576 the fallback. Fresh draws span 470 to 507: quote the band. The session can now
run the Pi side alone: `/etc/sudoers.d/usb16x16-dante` allows, without a
password, exactly `sudo -n /home/bdimaio/usb-16x16-work/dante-mode/run-owner.sh
...`, the Statime binary, `sudo -n /usr/bin/pkill -INT -x usb16x16-dante-`,
`/usr/bin/pkill -INT -x statime` and `/usr/bin/systemctl restart
usb-16x16.service` (full paths, as written). Start the owner detached with
`setsid -f sudo -n .../run-owner.sh 0 --log-every 1 </dev/null
>/dev/shm/run-owner-ssh.log 2>&1`. Owed: plugin 5c6b1c0a as root, bit
transparency, the loaded hour, persistence.

**Added 2026-10-10 18:56 UTC.** The harness prints the RTL figure itself:
`measure-candidate.sh 32 N` ends with `daw_timeline=<ms> (<samples>) = <lag>
+ io_offset 188 (steady)`. The 188 (252 at 64) is the IOProc's output minus
input buffer sample time, now measured every callback. Checked against RTL
Utility on one start: 654 / 654 at 32, 718 / 718 at 64. DECIDED by the operator the
same day: `daw_timeline` with a steady offset counts for an acceptance. RTL Utility was
quit afterwards.

**Added 2026-10-10 17:30 UTC.** RTL readings can be taken from the session:
RTL Utility logs every measurement to `~/Library/Logs/RTL Utility/RTL Utility
measurements log.txt`. Set Input USB 16x16 FIRST, then Output, then buffer 32
(needs screen control), check the application log says both sides `Opened:
USB 16x16`, press Measure RTL, run `tools/latency-harness/read-rtl-log.sh 1
<harness>`. First such reading: 654 (13.625 ms) on harness 466. The operator
decides whether these count for acceptance. Standing permission now covers
owner, services, Statime and installs on the Pi.

**Added 2026-10-10 17:18 UTC.** Owner 22fd2622 (source e53c8407) is the
binary on the Pi: the host stop goes idle at once and tops up with silence,
no resync (checked by a cable pull). Not accepted; d4ebd576 is kept beside
it and is still the point of record (`OWNER_BIN=usb16x16-dante-owner-d4ebd576`).
Its first start had an unexplained 6.0 ms loop gap at 4.2 s and a 3.7 ms gap
at the cable replug; its second start had neither. Levels: 470 after the
replug, 466 after an owner restart (a step of 4; the restart on the reboot's
young anchor did not step). The operator now allows owner and service
starts, stops and restarts without asking; an owner started over ssh is
detached, stop it with `sudo pkill -INT -x usb16x16-dante-`. Owed, in order:
a few more starts of 22fd2622 watching the first ten seconds, then a fresh
anchor (`usb-16x16.service` restart) and its battery with RTL; plugin
5c6b1c0a as root; bit transparency; the loaded hour; persistence.

**Added 2026-10-10 16:50 UTC.** `sudo systemctl restart usb-16x16.service`
under the running owner: gadget gone and back, audio in 1.8 s, no Inferno
prepare, the Mac resumed without a coreaudiod kill. New draw 476 harness, 664
RTL (13.833 ms). Fresh draws on d4ebd576: 507 / 489 / 482 / 476, span 31;
the accepted record stays 482 / 670. Draw fresh anchors this way, not by
killing coreaudiod. Owed, in order: top up with silence when the host stops
(owner change); why a stop/start cost frames on aged anchors (it did not on
a young one today); plugin 5c6b1c0a as root; bit transparency through the
owner; the loaded hour; persistence.

**ACCEPTED 2026-10-10 (after the 16:15 block below).** The operator read RTL
13.958 ms (670) on the battery's start and accepted it: the Dante point of
record is owner d4ebd576, plugin 55dee5d8, lead 128 / queue 144 / Inferno
2 ms, **harness 482, RTL 670 (13.958 ms) at 32 frames**, 221 samples under
the AES67 record. Owed: the `usb-16x16.service` restart under the running
owner; bit transparency through the owner; the loaded hour; persistence.

**Added 2026-10-10 16:15 UTC.** The battery passed on one owner start
(d4ebd576, 15:49:01 UTC, `run-owner.sh 0`): noise clean, 4 x 800 loaded at
482 spread 0, 600 s soak PASS. That start was an owner restart on the
reboot's anchor and read 482 like the start before it: no step at the
restart this time. Not marked ACCEPTED, the operator's call. Owed: his
decision; the `usb-16x16.service` restart under the running owner; bit
transparency; the loaded hour. This supersedes the 15:47 block's last
sentence.

**Added 2026-10-10 15:47 UTC.** Four loaded 800-impulse runs on the 482
anchor all read 482, spread 0 (3,200 impulses over 53 minutes of one owner
start). The soak was not run: the owner's 3,600 s timer ran out. Start the
owner with `run-owner.sh 0 --log-every 1` when a battery is intended, draw
the fresh anchor (`sudo systemctl restart usb-16x16.service` under the
running owner, which is also the untested fault path), then noise probe,
four loaded runs and `measure-candidate.sh soak` on that one start.

**State 2026-10-10 14:40 UTC (the Mac was rebooted here; this supersedes the
23:30 block below it).** Owner d4ebd576 on the Pi (`run-owner.sh`; older
builds kept beside it, `OWNER_BIN=`). Read RESULTS.md from "the harness finds
no return on most opens" to the end. What is established: (1) the level is a
frame count fixed when a direction is primed; the pitch servos only move
frames between the Pi's queues and the Mac's driver, so depths can move 15
frames with the level unchanged. (2) Fresh anchors (coreaudiod restart with
the owner running) at lead 128 / queue 144 / Inferno 2 ms, 32 frames: harness
507 and 489, RTL 695 (14.479 ms) and 677 (14.104 ms), each harness + 188;
AES67 record 703 / 891. Two anchors, 18 apart: a third is owed before a
figure is quoted. (3) The fault path works: host stop and return with no
Inferno prepare, no flow loss, return queue held at 144 while idle. (4)
Yesterday's aged-anchor figures (516 down to 412) and "3.9 ms" are withdrawn.
(5) After twenty-odd owner starts the Mac sent silence on most opens; after
four coreaudiod restarts in an hour CoreAudio stopped listing the device and
the operator rebooted the Mac. Do not draw anchors by killing coreaudiod
repeatedly. **Owed, in order:** confirm the Mac is healthy after the reboot
(noise probe); a third fresh anchor by `sudo systemctl restart
usb-16x16.service` with the owner running (also the untested fault path);
top up with silence instead of 98 resyncs in the 100 ms after the host stops;
find why each owner stop/start costs the Mac's input a few frames against its
output (read u_audio's behaviour at PCM close/open); plugin 5c6b1c0a (retry
after 1 s) under root; bit transparency; the loaded hour.

**State 2026-10-09 23:30 UTC, read this before the lists above it.** Owner
f013b1fd on the Pi (live gadget pointer, depth filter, ppm state file;
`OWNER_BIN=` on `run-owner.sh` picks an older build kept beside it). The
harness level steps DOWN 3 to 9 samples at every owner start (516 to 412 over
seventeen starts on one evening), spread 0 inside a start, cause not known:
RESULTS.md's last section. Every Dante level read so far is on an aged
anchor, so no comparison with the AES67 record is valid yet. First job: three
root starts with `measure-candidate.sh 32 400` on each; then a fresh anchor
(`sudo systemctl restart usb-16x16.service`, the operator's) and three more.
Also waiting: build `patches/0002` (`build-patched.sh xrun-option-retry1 0001
0002`) and re-time the subscriptions; the fault-path checks; bit transparency.

**Owed, in order.**

1. Per-start level: harness and RTL on the same start, three starts.
2. PLAN stage 3a step 1: the subscription-resolution baseline with the probe
   at `RUST_LOG=debug`, three cold starts, and what Controller shows unprompted.
3. The endpoint owner process (design first): long-lived, never re-prepares,
   clears its capture buffer, calls the poll revents function, detects capture
   overruns itself, carries the bridge's pitch servo, opens Inferno before USB.
4. Bit transparency from the Mac through that owner.
5. PTP lock evidence, timesyncd on and off, hardware timestamps separately.
6. Persistence: Controller restart, Ethernet reconnect, cold boot, Mac sleep.
7. Decide what the Pi does at boot: the AES67 unit is enabled and the Dante
   stack is hand-started.

## Earlier pickup (AES67 service, now the rollback) — 2026-09-15: user-immersive-one-sub (7.1.4) live from the page; shutdown set installed, its press owed

Read the handoff from `ACCEPTED 2026-09-14` to the tail (the fan curve, the
STAGED shutdown entry and its CORRECTION, the 01:46 UTC install and the page
rework). The 2026-09-14 pickup below still holds for the live-coefficient
mechanism and its rules; this section is what changed on top of it.

**In service.** Unchanged bridge 7e8f1064 and supervisor 8b42e4ec. Web set
now `usb16x16-apply` e6e7e844 (1.3.0, sixth request kind `shutdown`) and
`usb16x16-web` 207ff5cb (health reports 1.4.0; the middle-dot store name
fix is in it, so the reinstall the old item 3 asked for is done). Page files
in `~/usb-16x16-work/web-ui/`: app.mjs 0f16dfb5, style.css b1578d6b,
backend.mjs e6f590ee, live.mjs c6d2287a. The live profile is
`user-immersive-one-sub`, a 7.1.4 fixed-shape user preset (shape 2b31e8d3,
302 biquads, `DSP_LIVE=1`), installed from the page at 01:46:40Z in nine
clean steps; `user-immersive-stereo-subs` (7.2.4, shape 064ef631) is
installed beside it and is one row-Switch away. The compiler warned that the
7.1.4 draft's output 4 (LFE) can reach +3.6 dBFS from coherent full-scale
inputs; the operator accepted it, nothing has been trimmed.

**What the page does now.** The bus card's button is "Apply format to
draft": a bus format is a shape change, it edits only the draft, and the
toast and the panel note name Compile & apply as the step that reaches the
Pi (the 7.2.4 to 7.1.4 change had looked as if it did not take for exactly
that reason; the receipts directory showed nothing had been sent). Compile &
apply asks for the preset name first, prefilled with the draft name; the
answer becomes the draft name and the `user-<slug>`. The Service profile
panel leads with a Running now card, then the user presets as rows with
their own Switch and Remove and this draft as the last row beside Compile &
apply; the accepted profiles sit behind a disclosure, the servo-aligned
lineage in one select with the prefix trimmed. Every switch still goes
through `applyProfile` and its confirm. A Power box on the System overview
posts `/api/apply/shutdown` (confirm word required).

**Owed, in this order.**

1. The real Shut down press, playback stopped: then, after PoE brings the
   Pi back, the receipt under `~/usb-16x16-work/web-apply/receipts/` (kind
   `shutdown`, steps validating / stopping / powering-off, state done) and
   the journal order (AES67 stop before poweroff). The same boot also
   settles whether the 2026-09-14 fan-curve entry's pending reboot has
   happened.
2. The edit tally on the reworked page: `POST /api/apply/live` 202 vs 409
   in the web journal against `DSPLIVE applied` in the bridge journal, on
   the 7.1.4 preset. Bar unchanged: every edit applied within a second.
3. `dsp_us_max` over a quiet hour (item 1 of the 2026-09-14 list, still
   unread).
4. The criterion-aware soak on a preset arm (item 2 of that list). The
   7.1.4 preset routes 12 of 16 outputs, so the legacy activity gate still
   fails on it; thread `--signal-criterion reference-events-v1` through the
   battery or soak on a preset that routes all 16.
5. If the LFE warning matters in practice: lower the sub sends or the LFE
   gain on the draft and Compile & apply again (same name replaces).

**Rules learned on 2026-09-14/15.** When a page action "does not take",
read `~/usb-16x16-work/web-apply/receipts/` and the web journal's POST
lines first: they say whether anything reached the Pi at all before any
page code is suspected. The connected-page mock must serve
`/compiler/*.mjs` from `dsp-compiler` and `/web-ui/*.mjs` from
`web-ui` or compileDraft fails with "compiler is not served"; the
browser pane caches `style.css` and modules across server restarts, so
`fetch(url, {cache: 'reload'})` before `location.reload()`. Light theme is
what the operator sees: colours in new CSS must come from the theme
variables or translucent values, never dark literals. A `<details>` in the
Settings page keeps its open state across the 1 Hz rebuild by class name,
so give each one a class.

**Not started.** AoIP-only, the Dante mode plan (unchanged from below).

---


## Previous pickup (2026-09-14) — live coefficient updates are ACCEPTED; owed: two reads and one reinstall

Read the handoff from `STAGED 2026-09-13 (design only)` to the tail: one
day, about thirty entries, ending in ACCEPTED 2026-09-14. Then
`docs/design/dsp/LIVE_COEFFICIENTS_DESIGN.md` (its Corrections and
Results sections carry what changed against the plan) and
`history/aes67/phase4-bridge/LIVE_INSTALL_PLAN.md` (the sequence that ran).

**In service.** Bridge 7e8f1064 (the meter-tap bridge plus two coefficient
sets in `DspStage`, a control thread polling `/run/usb16x16/dsp-live.dsp`,
the `DSPLIVE` status line, `dsp_live_*` on BRIDGE and SUMMARY), supervisor
8b42e4ec (pins 7e8f1064, passes the live file for blocks with `DSP_LIVE=1`,
DSP-build check is a list), `usb16x16-web` df9490b8 and `usb16x16-apply`
c9bd9181 1.2.0 (kinds `live`, `commit`, `revert`; drains queued requests;
units e11f0fc9 / 6d53b053 without a start limit), the page files staged
under `~/usb-16x16-work/web-ui/` (app.mjs c2c1500b, backend.mjs 9c949398,
live.mjs c6d2287a, compiler copies). The service runs
`user-immersive-stereo-subs`, a fixed-shape user preset (shape 064ef631)
with `DSP_LIVE=1`, committed by the operator; every page edit is a live
preview until Commit preview. The accepted transport figure on this bridge
is dsp-direct 746 at 64 (4 x 800, spread 0), 600 s soak, floors 85 / 96
(`outputs/dsp-service/live-direct-20260913/`). Repo artifact pin moved;
947e8b4d kept beside it. Rollback: `~/usb-16x16-work/live-install-20260913/
install-live-set.sh rollback` plus `rollback/web-control/` copies (switch to
dsp-direct first if a user block is live: the old supervisor does not know
`DSP_LIVE`).

**Owed, in this order.**

1. `dsp_us_max` over a quiet hour, page closed then open. It crept 133 ->
   334 us across the evening's live session with the mean flat at ~53 us;
   candidates are the first cold read of a freshly published set and the
   page's ~10 Hz `/api/meters` polling. Read-only: BRIDGE line via
   `/run/usb16x16/last-bridge`.
2. A criterion-aware soak on the preset arm. `meter_battery.py` applies the
   legacy activity gate, which fails on a preset's low-passed subs and unused
   outputs (as the 2026-09-11 loaded arm did); either thread validate.py's
   `--signal-criterion reference-events-v1` through the battery or soak on a
   preset that routes all 16 outputs. Transport counters of the 2026-09-13
   swap soak were clean (~340 swaps, zero RECOVERs, cost unmoved).
3. Reinstall the web-control set once (`~/usb-16x16-work/web-control/
   install-web-control.sh`, operator's sudo): the staged `usb16x16-web`
   396a2fa0 lets the preset store accept the shipped draft's middle-dot
   name; the page saves as "Immersive - stereo subs" meanwhile.
4. Repeat the edit tally after any page change: count `POST /api/apply/live`
   202 vs 409 in the web journal against `DSPLIVE applied` in the bridge
   journal. The bar is every edit applied within a second; the day ended at
   43 of 43.

**Rules learned on 2026-09-13, all in memory too.** Page changes must be
tried in a browser against a mock of the control service (the scratchpad
pattern: serve `web-ui` with a fake `/api/health` built from the real
profile row, on a fresh port each time because the browser pane caches
modules); Node's tests cannot see `crypto.subtle` missing on plain HTTP,
timers called with the wrong receiver, or the 1 Hz Settings rebuild. Two
writers to the live file (a pusher and the page) make the page's
expected-hash guard refuse; the page now answers a foreign state once and
retries a stale refusal once. Candidate wrapper runs log the bridge to
tmpfs (an SD-card log stalled the audio thread on the 5 s writeback and
three runs aborted before that was found). A `pgrep -f` over ssh matches
its own command line. The applier is one process per request; the units
carry no start limit and it drains what is queued.

**Not started.** AoIP-only (the entry below), the Dante mode plan, the
`--shape` runner is not needed by the applier.

---


## Current DSP pickup — the meter tap is ACCEPTED; next is AoIP-only or the UI items

Read the handoff's 2026-09-11 entries from FOUND onward (the last fifteen).
Accepted: DSP bridge 406699bd with dsp-direct / dsp-transparent / dsp-loaded
under reference-events-v1. In service: UI Apply (profile switches, verified,
receipted, rolled back on failure) and browser-compiled user presets (the
page compiles with the verified compiler served as web-ui/compiler/, the
applier validates by loading through the bridge's own runner, installs
user-<slug>.dsp and a STATUS=experimental block copied from dsp-direct's
transport, the supervisor validates the file, then the switch). The full
cycle passed from the user's browser (outputs/dsp-service/user-preset-
20260911/). Installed: supervisor f3f099b9, usb16x16-web 1.3.0,
usb16x16-apply 1.1.0, usb16x16-dsp-offline 8469c2e8; the service runs
dsp-direct. Read web-control/README.md before touching any of it.

The level meter tap is ACCEPTED (2026-09-11 23:55 UTC): bridge 947e8b4d on
dsp-direct with METERS=1, 703 at 64 (4 x 800, spread 0), RTL at 32
18.563 ms = 703 + 188, floors 83 / 72, zero RECOVERs, meter tap 1.4 us
mean / 56 us max on the audio thread; supervisor 23e40f8c, conf b01588df
live (repo conf carries the new labels, one copy behind), usb16x16-web
1.4.0 with /api/meters, the page drawing live peaks. The battery runner is
history/experiments/dsp-service/meter_battery.py (no bundle). Lesson kept: never create a
std::thread after capture start in the bridge. dsp-transparent and
dsp-loaded keep their 406699bd figures, unmeasured on 947e8b4d.
Rollback: METERS=0 and a restart, or 406699bd from commit 47a6f42.
No filesystem walks, transfers or builds on the Pi during a run.

AoIP -> DSP -> AoIP, 2026-09-12: designed, built (bridge 0a39f4a6 at
~/usb-16x16-work/phase4-aoip-src/build, hash pinned in the wrapper) and
measured once: 8.227 ms wall / ~419 samples at the Pi's port, TX queue flat
at 198 so TX_PLAYBACK_PRIME is the first lever; handoff MEASURED 2026-09-12
13:24 and the design note's MEASURED section. Not installed, not accepted. Three runs by 22:41 UTC: the stream-stop test
answered (a lost source is silence, the capture keeps delivering zeros, the
loop resumes by itself; the supervisor takes no action on input in loop
mode), one RECOVER per run with the cause open (tcpdump window a suspect:
the capture-off control read zero in 420 s). Prime 96 measured 5.844 ms
but is unsafe (queue to 6 on a 96-frame pull, one RECOVER; the driver's
144-frame skip bounds the prime at 192): the loop's figure is 8.2 ms at
192. The Ferrofish's stamp phase moved 41 -> 11 (a 44.1 kHz Logic session via
the Metric Halo, 2026-09-12 23:34 UTC) and the lead shrank to 0.64 ms,
but sink delay 103 does NOT cross: lead positive, zero ravenna-capture
zero runs in four minutes of 15-channel noise (handoff CORRECTION
2026-09-13 02:00). No switch. Read the lead pair at the start of every
measuring day; a lead under ~0.3 ms or any ravenna-capture zero-run
event under signal triggers a >=133 profile. The frame model of
stamp-phase.py disagreeing with the measured lead is an open item. The Wi-Fi keepalive unit is installed (gadget). aoip-stream-stop.sh is the timed helper for the sink test. Read history/aes67/phase4-bridge/AOIP_LOOP_DESIGN.md first (status
paragraph, then "Steps"). Bridge --mode aoip-loop with --loop-impulse in
main.cpp (syntax-checked on the Mac, the accepted binary untouched),
loop-measure preset 1e417960 (outputs/dsp-service/aoip-loop-20260912/),
history/aes67/aes67-candidate/run-aoip-candidate-safe.sh (hash pin FILL-AFTER-PI-BUILD),
history/aes67/phase4-bridge/build-aoip-candidate.sh, analyze-aoip-loop.sh, and
rtp-impulses.py --loop. Next: stage and build on the Pi with the service
stopped, pin the hash, first candidate run, then the stream-stop test and
the supervisor MODE work (steps 5-8 of the design).

Rules that stand: a user preset is never accepted and never soaked unless
the user asks; every profile switch is a restart and a new draw; Pi root
changes are stated and waited for; no coreaudiod kills; no measurement
campaign without a stated purpose. Open, in the record's order: AoIP -> DSP -> AoIP (the supervisor's failure
model waits on the USB host); in the UI, showing which user preset is live
inside the editor rather than only by name in Settings.

The earlier battery remains FAILED under its original zero-run criterion:
`outputs/dsp-service/acceptance-20260911/RESULTS.md`. Direct/transparent passed
preflights, 4 x 800 impulses and ten-minute soaks at 725/766 samples; user RTL
at 32 frames was 19.021/19.875 ms. The 48-sample AES67 index step between
those two starts is read in the handoff's FOUND 2026-09-11 entry as a TX queue
start draw that predates the stage's first filtered render; n = 1 per arm, so
"accounted for", not "proven equal". Keep it separate from the now-explained
filter/quantization events.

Implementation and policy: `history/experiments/dsp-service/REFERENCE_VALIDATION.md`.
The legacy gate remains default; new receipts bind the chosen criterion,
checker/exporter/validator hashes, bundle, harness and service/bridge identity.
Only retained event windows are compared; wholeRunValidated=false. No general
whole-stream integrity proof is claimed. 26 Python and 11 Swift tests pass.
Earlier replay/capture evidence is in `offline-loaded-20260911/`,
`event-capture-20260911/` and `reference-check-20260911/` under outputs/dsp-service.
Do not rerun the one-use historical wrappers or reuse their receipts.

Candidate bridge 406699bd / supervisor cdc0768d remain installed. Direct
restoration is recorded in the newest campaign's final-state.json and
run-status.json. dsp-direct disables DSP on the candidate, not a binary rollback.
Baseline rollback remains 05f37bd9 / 427982dc / 306cfa85.

Corrections to older claims below:
- 1042 versus 1061 on separate starts does not establish latency neutrality.
- Do not run the loaded preset through the impulse latency/RTL battery.
  Use the continuous 16-output stability test, with explicit returned inputs.
- Readiness-probe retries plausibly explain the loaded-arm recoveries;
  a single-open continuous test must confirm that, rather than assuming it.
- The four impulse runs per direct/transparent arm test within-session
  stability, not four independent startup draws. Do not repeat restart campaigns.
- The package installs the three pinned files together with service stopped;
  use its deploy.py and rollback, not the historical legacy installer recipe.

For any future hardware arm, obtain a fresh process-bound preflight. No coreaudiod kill,
remote polling during audio, or attempt to enable UI Apply before service
validation. The detailed older session record follows for provenance.


Paste the block below into a fresh Codex or Claude Code session to resume work.
It points at `PROJECT_HANDOFF.md`, which is authoritative where it conflicts
with this summary.

Updated 2026-09-11 01:00 UTC: step 4 of the DSP roadmap -- the filter
stage inside the bridge -- is built, verified against CamillaDSP, and
measured under the harness, but NOT installed and NOT accepted. That is
this file's live work; see THE DSP STAGE and THE DSP BATTERY. Phase 6 (the pull-gap
bar under the TX prime) is still a standing daily read. The sd103
acceptance of 2026-09-07 is untouched and is still what the service runs.
Where this summary and the handoff tail differ, the handoff wins.

---

Raspberry Pi 5 USB 16x16 / AES67 bridge. Repo: ~/Development/USB 16x16
(github.com/squeaksquad/usb-16x16-aes67, main, pushed and clean).

If you are picking up the DSP work, read first:
docs/design/dsp/DSP_MODE_DESIGN.md whole (the decision, where the stage
sits, the real-time budget, the acceptance criteria, and the three MEASURED
sections at the end -- the last one carries what is and is not established),
then dsp-compiler/README.md's verification sections, then
history/aes67/aes67-candidate/run-dsp-candidate-safe.sh (the wrapper's four
differences from run-phase4-candidate-safe.sh are in its header comment),
and the DspStage block in dsp-core/include/usb16x16/bridge_core.hpp
plus its use in src/main.cpp (search --dsp-preset, renders_after_prime and
dsp_us_max). The transport work below is unchanged and still applies.

Read the Rollback rules at the end of PROJECT_HANDOFF.md, then everything
from "FOUND 2026-09-07 21:30 UTC" to the end (the phase arithmetic, the
gate, the sd103 set and its acceptance)
(chronological, bold lead-ins; a CORRECTION paragraph wins over the entry
it amends), then the BUDGET entry "BUDGET 2026-09-06 00:40 UTC" for the
lever pricing (its sink-delay pricing is corrected in the 17:23 UTC
MEASURED entry of 2026-09-07), then history/aes67/aes67-bridge/aes67.conf's blocks
for ...-rxtrim-age50-sd132 and ...-rxtrim-age50-sd103 (the point of record),
history/aes67/ravenna-lead-export/README.md (the export: units, what sink_min_time
means, the frame step, how the phase is read),
outputs/latency/stage-trace-20260906/stamp-phase.py (its docstring is the
phase arithmetic) and stamp-phase-20260906-captures.txt beside it, and
dsp-core/src/main.cpp: the aligned
TX prime (the hold, the front drop, the target, kAlignPrimeMarginNs and
kAlignPrimeAgeMarginDefaultUs near line 85-100, the prime itself from
about 1400), the PRIMED overshoot/trim code just after it, and
align_playback_trigger (about 1325, target= and slack_us=).

NOTHING IS BROKEN. The service runs the accepted profile (sd103 on
bridge 05f37bd9, supervisor 631e88e1, module bc694c24) with zero RECOVERs,
restarted 2026-09-11 00:55 UTC after the DSP session. The DSP work changed
nothing it runs: the installed binary is still 05f37bd9 and the supervisor
still pins it. The sd103 labels are copied; nothing pending on the Pi.
Every read starts with a fresh anchor as always. Playback is on.

THE DSP STAGE (built and measured 2026-09-10/11, NOT installed, NOT accepted)
Step 4 of web-ui/README.md's sequence. The filtering goes inside the
bridge rather than into a separate engine; DSP_MODE_DESIGN.md has the
reasoning and the three alternatives it rejected.

What exists. DspStage in bridge_core (load an artifact off the audio path,
process() in place with no allocation, locks or throws; double arithmetic,
float only at the buffer boundary). Wired into main.cpp behind
--dsp-preset, usb-to-ravenna only. The aligned prime renders unfiltered --
renders_after_prime is the gate, because the prime block falls through to
the same render call and `primed` is already true by then -- and the stage
engages on the next render. The bridge reports dsp_us_max and dsp_us_mean
on the BRIDGE line and in SUMMARY. dsp-compiler emits the coefficient
artifact from the same compilation as the CamillaDSP YAML, so the two
cannot describe different pipelines.

What is proven.
- The bridge's filtering and CamillaDSP 4.1.3 differ by no more than one
  unit in the last place -- one float32 ULP at the channel's own level, or
  one LSB of the integer container -- on all 28 channels of three presets,
  compared sample by sample on the Pi (headtohead-20260910T173732Z).
- The stage is latency-neutral: transparent arm 1042 samples against the
  direct arm's 1061, 800 of 800 impulses identical in both, correlation
  peaks 0.250031 and 0.249999. Separate candidate starts draw their own
  level, and a stage adding transport depth could only move it up.
- Its cost is 0.0046-0.0048 us per frame per biquad, flat across idle and
  harness-loaded runs at 256 and 308 biquads. The mean scales with biquad
  count and nothing else. (The "+32% under load" of an earlier note is
  RETRACTED: that compared two maxima, and the maximum tracks the largest
  block rendered plus any re-prime disturbance.)
- The prime bypass works and the aligned start is undisturbed: ALIGN
  status=ok, target=prime, PRIMED front_age_frames 296 under_prime 0, the
  age50 figures exactly.

What is NOT established, and what the next session is for.
- Every level measured is an aged-anchor CANDIDATE draw. 1042 and 1061 are
  internally consistent and are NOT comparable with the accepted 719.
- Candidate runs, not service runs. The accepted figures come from
  measure-under-service.sh against usb16x16-aes67.service.
- One run per arm, no soak, no RTL figure. The battery asks for four
  800-impulse runs and a 600 s soak per arm.
- The Mac-side hole check has no valid result: zeros.py is for the
  continuous-noise probes, and run on an impulse capture its "100% zeros
  inside the span" is the silence between impulses.

INSTALLED ON THE PI BY THE DSP SESSION (root changes, still in place)
/usr/local/sbin/run-dsp-candidate-safe.sh (55c70ab4, root:root:755) and
/etc/sudoers.d/usb16x16-dsp, one NOPASSWD line for it, because
measure-aes67-roundtrip.sh launches candidates with sudo -n. Remove both to
revert. Nothing else was installed.

STAGED ON THE PI, NOT INSTALLED
~/usb-16x16-work/dsp-verify/: the candidate bridge
bridge-build/usb16x16-rt-bridge (406699bd = the accepted 05f37bd9 source
plus the stage), the build tree, usb16x16-dsp-offline, the verification
harnesses, and the compiled presets loaded.dsp (2b6baa04, 308 biquads),
transparent.dsp (ad695984, 256 biquads at 0.01 dB, no crossovers, no
delay), crossover.dsp and phones.dsp. The wrapper accepts loaded and
transparent by hash; a new preset needs its hash added to
expected_dsp_sha256_list.

THE POINT OF RECORD (accepted 2026-09-07 22:25 UTC)
Profile servo-aligned-both-240-rx120-sd144-tx192-target48-trace-txoff950-rxtrim-age50-sd103
(TARGET 48, ALIGN_TX_OFFSET_US 950, RX_PRIME_TRIM 1, ALIGN_PRIME_AGE_MARGIN_US
50, SINK_DELAY 103; the "sd144" in the name is historical) on bridge
05f37bd9 (--align-prime-age-margin-us, default 150 = the older
behaviour), supervisor 631e88e1 (module_binary ravenna-lead-install/,
expected_module_sha256 bc694c24), module bc694c24 (the transmit-slot fix
0001 plus the arrival-lead export 0002; rollbacks cc6852f0 in
ravenna-tx-fix-install/ and the original f65a4955 in the v2.1 tree), conf
556cc2b6, installer 21448108. Fresh anchor: 719 at 64 frames, RTL
Utility at 32 frames 18.896 ms = 719 + 188 to the sample; 4 x 800 loaded
and the 600 s soak all on 719, zero RECOVERs; TX floor 78 loaded, RX 72,
tx_pullmax 48, tx_occ / rx_occ 51; TX PRIMED front_age_frames 296
under_prime 0, RX PRIMED ring_at_prime 192 trimmed 21, ALIGN trigger
target=prime; split pos_tx -19 / pos_aes67 544 / pos_rx -22 / pos_pi 503,
pi_total about 678, usb_time about 41-46; the arrival lead 947-1032 us per
interval on both sinks. The day's chain on fresh anchors, RTL at 32:
age50 19.875 (766), the 14:48 anchor at 144 on the new module 19.729
(759), sd132 19.479 (747), sd103 18.896 (719). Yardstick: Dante Virtual
Soundcard 11.312 ms at 32. Rollbacks by switch-profile, conf only:
...-rxtrim-age50-sd132 (132), ...-rxtrim-age50 (144), ...-rxtrim (age
margin 150), ...-target48-trace-txoff950 (no RX trim). Bridge and
supervisor sets: phase4-age50-install/ (current bridge),
aes67-sd103-install/ (current conf, installer, labels script),
aes67-age50-install/ (supervisor 7a5d2362 with module cc6852f0: the module
rollback, service stopped).

WHAT THE RECORD SETTLED (do not re-derive)
- The Mac reports a level set on usbaudiod's timeline at each gadget PCM
  restart; only a fresh anchor (sudo systemctl restart usb-16x16.service;
  the AES67 service restarts itself, systemd's restart counter shows it,
  about 60 s to STAGE running) reads a known figure. The level follows
  the bridge's start depth 1:1 only when the rest of the draw holds: two
  anchors with identical PRIMED lines read 748 and 766 on 2026-09-07 (the
  748 had a stalled first second, both devices pulling 96 in one gap: re-
  draw such anchors); 759 and 747 the same afternoon differed by exactly
  the lever. Compare levers by the index chain (pos_aes67, pos_pi) and
  pi_total, and by the level only across anchors whose PRIMED lines match.
- The aligned wait allowance is TX cover; the ring target is not; the RX
  prime overshoot was permanent RX depth (trimmed since rxtrim); the
  prime margin's age is priced at 50 us while the target keeps 150
  (age50). Floors: TX 75-87 loaded across the accepted sessions (the
  session's own draw of pull gaps, worst gap about 1.15 ms), RX 72.
- The arrival lead: the RAVENNA driver computes, per packet, how long
  before the TIC that copies its first sample it arrived; the export
  (module bc694c24) fixed its units (100 ns against 100 us, a factor of
  1000), seeded its minimum, and carries it to GET /api/sink/status/N as
  sink_min_time, the least lead in microseconds since the previous GET of
  that sink, -1 with no packet, negative for a late packet (a hole). Read
  it in pairs around a run (history/aes67/ravenna-lead-export/read-lead.sh
  [label]). Both Ferrofish sinks read within 25 us of each other:
  0.93-1.06 ms per interval at 144 and at 132, worst 930 us over 35
  loaded minutes.
- Sink delay's cost is a step of one TIC frame, not a slope: the driver
  places a packet at stamp plus delay and rounds down to the 48-sample
  frame whose TIC copies it, so the deadline moves only when the
  Ferrofish stamp phase plus the delay crosses a frame boundary. 132 read
  144's lead (free, 12 samples); 96 had crossed (lead about 40 us, the
  41-sample holes of 2026-09-04). The BUDGET entry's "120 leaves 430 us"
  was wrong: below the crossing nothing between 96's lead and 144's
  exists.
- Sink delay changes no audio at any value; its only failure is a late
  packet, copied as a stale slot.
- The Ferrofish stamp phase is 41 (handoff FOUND 2026-09-07 21:30 UTC):
  read from the two 2026-09-06 eth0 captures still in the Pi's tmpfs as
  the sink 0 stream's wire phase ((RTP timestamp - mediaclk offset) mod
  2^32, mod 48) minus the Pi's own source's, mod 48. The Pi's source is
  stamped with the TIC SAC minus one frame, a multiple of 48, so its wire
  phase (16) is the 2^32 mod 48 = 16 shift of the SAC high word, which
  moves every 24.855 h and cancels in the difference; a bare "timestamp
  mod 48" is wrong by that shift and by the 32-bit wrap. The same 41 on
  every packet of both captures, 70 minutes apart across a module
  reload; consistent with 132 reading 144's lead (needs 12 or more) and
  with the Ferrofish's packets arriving about 1.0-1.15 ms after the PTP
  time of their first sample (measured against the Pi's own packets in
  the same captures; the earlier "about 2 ms" is corrected). For phase
  p the free delays are 144 - p .. 191 - p: at 41, 103..150, so 103 is
  the lowest free value (29 under 132, 0.604 ms) and 102 crosses. Sink 1
  was not in the captures; its lead within 5-25 us of sink 0's on every
  interval puts its phase within a sample of 41. Any delay under 144 is
  exposed to a Ferrofish flow restart re-drawing the phase (132 to 12 of
  48 draws, 103 to 41); the lead export shows it in one read, the
  rollback is switch-profile to 144.
- Nothing compiles the RAVENNA module on the Mac; the Pi build in a
  service-stop window is the syntax gate (build.sh in ravenna-lead-src/
  refuses while the service is active).

THE PROCEDURE (every measurement session starts with it)
1. Playback off (ask). Nothing on the Mac holds the device open; the
   harness and RTL Utility never share it.
2. Fresh anchor: the user runs sudo systemctl restart usb-16x16.service.
   usbaudiod logs fresh setStartingUSBFrame lines (/usr/bin/log show
   --last 10m --predicate 'process == "usbaudiod"'; the bare word log is
   a zsh builtin). Wait for STAGE running on the Pi (journal: "sinks
   applied, delay N", both sinks' "delay" read back), read the ALIGN,
   PRIMED and ALIGN trigger lines: front_age_frames 296, under_prime,
   intended 171, ring_at_prime 192, trimmed 21, target=prime, slack_us;
   the first second's pulls (48, not 96). Take the first lead pair.
3. Gate: channel-2 noise probe at 64 (--input-channel 2 --output-channel
   1 --other-channel-load-amplitude 0.1, 100 impulses, USB16X16_DUMP to
   the scratchpad, zeros.py in outputs/latency/usb-holes-20260904/): 0.0%
   zeros, no run. A Mac hole state is cleared by sudo killall coreaudiod
   on the Mac (itself a fresh anchor).
4. Read: history/aes67/aes67-candidate/measure-under-service.sh 64 100 <label>,
   a lead read after it. Then copy /run/usb16x16/bridge.log into
   outputs/latency/stage-trace-20260906/ (between runs, never during)
   and split it: python3 outputs/latency/stage-trace-20260906/impulse-index.py
   <log> --level <N>. Report level, pi_total, usb_time, pos_aes67, the
   PRIMED lines, the lead.
5. Acceptance: four 800-impulse runs and the 600 s soak, all with
   USB16X16_OTHER_LOAD=0.1, detached (Popen start_new_session, a Monitor
   polling the log for an exit= line; the chain scripts of 2026-09-07
   put a read-lead.sh pair around every run), zero RECOVERs inside runs,
   no negative lead, floors reported, RTL at 32 by the user, on one
   fresh-anchor session; then the block's MEASURED/COVER/STATUS, the conf
   pin, and a copy-<tag>-labels.py for the live conf (labels only, dry
   run without --apply).

THE DSP BATTERY (the next session's job, if the DSP work continues)
Run it ONCE, properly, rather than repeating tonight's candidate runs. What
makes it acceptable rather than reconnaissance:
1. Cold start, so the anchor is fresh without a coreaudiod kill.
2. Install the candidate bridge so it is service-versus-service, the way
   the accepted figures were taken. That moves THREE pins (see BUILD AND
   INSTALL RULES) and the supervisor's expected_bridge_sha256, and the
   rollback is the artifact in dsp-core/artifacts/pi-aarch64/.
   Without this every figure carries the candidate caveat.
3. The channel-2 noise probe FIRST (procedure step 3). It is the only form
   that answers the Mac-hole question; an impulse capture cannot.
4. Three arms, interleaved rather than four-of-one-then-four-of-the-other,
   because separate starts draw their own level and interleaving makes the
   drift hit both arms equally: no preset (direct), transparent.dsp
   (latency), loaded.dsp (cost and stability). Four 800-impulse runs and
   the 600 s soak per arm, USB16X16_OTHER_LOAD=0.1.
5. RTL at 32 by the user, per arm, never sharing the device with the
   harness.
Latency may only be read through transparent.dsp. loaded.dsp cannot
measure it at all: its 80 Hz high-pass means the impulse the harness
correlates against is not in the signal, and the 2090 it produced is a
smeared peak 13 dB down, not transport depth. That also causes its
RECOVERs -- the attenuated impulse fails the harness's signal gate, it
re-probes, and every probe closes and reopens the device, which is the
recorded both-PCM XRUN pair. Expect zero RECOVERs on the other two arms.

THE LEVERS, IN ORDER, ONE AT A TIME
(The transport levers below are paused while the DSP work is live. They are
unchanged and still correct.)
1. Phase 6 is running (handoff STARTED 2026-09-07 23:05 UTC): the TX
   prime (192) sits over a bar of one period plus the Pi's worst pull
   gap, and the RAVENNA playback queue's running floor (tx_qfloor on the
   bridge's once-per-second line, since process start) prices it
   directly: a prime cut of X lowers the floor by X. Daily, between
   runs, never during one: outputs/latency/phase6-gapbar-20260907/read-bar.sh
   [label] (read-only, a few KB over ssh; saves reads/bar-<label>-<UTC>.txt
   and prices it with gap-bar.py; commit the read). The rule, stated
   before the data: a conf-only block only when the worst floor over
   three or more days of real use plus the loaded set leaves one period
   (48) at the new prime, in steps of 24. The record so far: floors
   75-94 over nine sessions of the current lineage, 78 on the live
   process after 1.3 h, longest clean-session gap 1629 us (a
   stalled-first-second anchor), so 168 is the candidate (24 samples,
   0.5 ms at RTL 32) and 144 is out unless the days say otherwise. A
   floor under 72 closes the lever at 192. The block when the days
   allow: sd103 with TX_PLAYBACK_PRIME=168, one variable, tag prime168
   (not tx168: a tag must prefix no field key), the usual acceptance,
   expected 24 under 719 on a matching anchor. The sink delay is at its
   floor for the Ferrofish stamp phase 41 (103; 102 crosses); the Mac
   constant (188 over the harness level at RTL 32) and the gadget's
   share of the USB legs are not reachable by profile.
2. Standing rule for the sink delay: after any Ferrofish, switch or Dante
   Controller change, and after unexplained ravenna-capture zero runs,
   read the lead pair first (history/aes67/ravenna-lead-export/read-lead.sh). Near
   zero or negative on both sinks means the flow re-drew its phase:
   switch-profile ...-rxtrim-age50 (144), then a fresh 4 s root capture
   (sudo timeout 4 tcpdump -i eth0 -s 1500 -B 65536 -c 8000 -w
   /tmp/phase-$(date -u +%Y%m%dT%H%M%SZ).pcap 'udp and dst port 5004')
   read with stamp-phase.py (the Pi's own streams must be in it) gives
   the new floor, 144 minus the phase, as one conf-only block.
3. If a measurement session is wanted for its own sake: the procedure
   above on the sd103 profile; expect 719-class levels on anchors whose
   PRIMED lines match (the fresh-anchor draw of the USB remainder is
   about +-10).

DSP BUILD AND MEASUREMENT RULES (learned the expensive way on 2026-09-10)
- Prove a changed wrapper with a 60 s candidate over ssh before any 480 s
  measured run: sudo -n /usr/local/sbin/run-dsp-candidate-safe.sh 60 none.
  Check metadata.txt has direction_restarts, the bridge log has DSP loaded
  and DSP engaged with the right biquad count, and RECOVERs is 0. Three
  minutes. Skipping this cost two 40-minute runs to a $2 collision and an
  unbound variable under set -u.
- Touch NOTHING on the Pi between launching a measured run and its
  completion -- no ssh, no pgrep, no scp. Watch the Mac-side output file
  only.
- pgrep -f matches its own ssh command line. "candidate up" was reported
  twice from a pattern matching the very command asking the question. Use
  pgrep -c -x with exact names, or check for an artifact (a result
  directory, a log line) instead of a process.
- A direction restart under the harness is COUNTED, not fatal: the
  readiness probes open and close the device and every close re-primes the
  gadget PCM. The wrapper counts them, records direction_restarts, and
  fails only above USB16X16_DSP_RESTART_LIMIT (8). Its post-run marker
  check excludes RECOVER lines for the same reason.
- The Pi has no ALSA dev package. Build the bridge there with the README's
  temporary sysroot: apt-get download libasound2-dev, dpkg-deb -x to
  /tmp/alsa-dev, then -DALSA_INCLUDE_DIR=/tmp/alsa-dev/usr/include
  -DALSA_LIBRARY=/usr/lib/aarch64-linux-gnu/libasound.so.2. No sudo
  needed. The Pi has no node, so presets and artifacts compile on the Mac.
- The Pi has no bc. The supervisor's mawk is there; use awk.
- dsp-compiler/run-headtohead.sh re-runs the CamillaDSP comparison and
  refuses while the service is up; run-verifications.sh and run-load.sh the
  same.

BUILD AND INSTALL RULES
- Syntax-check bridge changes on the Mac first: clang++ -std=c++20
  -fsyntax-only -Wall -Wextra -Wpedantic -Werror with the Pi's ALSA
  headers as system includes (~/usb-16x16-work/deps/libasound2-dev/usr/include/alsa
  on the Pi; copies in earlier scratchpads under
  /private/tmp/claude-501/-Users-bryandimaio-Development-USB-16x16/*/
  scratchpad/alsa-include) and shims for endian.h, clock_nanosleep /
  TIMER_ABSTIME and ESTRPIPE (86). Core tests build on the Mac without
  ALSA. Build on the Pi only with the service stopped (the user stops
  it); stage the source in a fresh ~/usb-16x16-work/phase4-<tag>-src/
  with a build.sh that refuses while the service is active (copy
  phase4-age50-src/build.sh). Module changes: a patch on top of 0001 and
  0002, history/aes67/ravenna-lead-export/build.sh's form, ~/usb-16x16-work/
  ravenna-<tag>-src/ and ravenna-<tag>-install/, the supervisor's
  module_binary and expected_module_sha256 moved after the build. No
  transfers while a measurement runs; stage file by file while the
  service runs, not as one tar stream.
- A new bridge binary needs THREE pins moved: install-candidate.sh,
  install-aes67-service.sh (bridge and supervisor pins, the full 64-hex
  hash), and the supervisor's expected_bridge_sha256; the artifact in
  dsp-core/artifacts/pi-aarch64/ and the README paragraph.
  Stage phase4-<tag>-install/ (binary, wrapper 6282b108, installer) and
  aes67-<tag>-install/ (supervisor, unit, conf, installer, block); the
  user installs (state the exact sudo commands and wait). A supervisor
  that passes a new flag must never be installed ahead of the bridge
  that accepts it. A conf-only block needs no installer run: the user
  appends the block (sudo tee -a), switch-profile with the service
  stopped, start, then the fresh anchor.
- Conf values with a comma must be double-quoted; a trailing comment on
  a value line is a parse error. A profile tag must prefix no field key
  (never another's name plus tx or rx). The supervisor's parser needs
  bash 4: validate on the Pi with USB16X16_AES67_CONF=<file>
  usb16x16-aes67-supervisor profiles, against the repo conf and against
  the live conf plus the block. The harness refuses --maximum-lag-ms at
  or above 250; use 200.
- Pi commands are given bare (the user has an ssh session open); from
  this tool use ssh bdimaio@192.168.1.201 (scp without -q; the Pi's
  modinfo is /usr/sbin/modinfo). Pi root changes and Mac daemon kills
  are the user's. Each accepted step is committed and pushed with its
  evidence (harness JSON and -api/ dirs; bridge logs and .ko files are
  gitignored).

OPEN, NOT THIS SESSION'S WORK
On the DSP side: metering (still needs the separately benchmarked tap the
web-control README asks for; the filter stage is a natural place to take it
from and a natural place to make the audio thread late); Apply from the UI
(step 5, nothing exposes a control surface yet); AoIP -> DSP -> AoIP, whose
supervision is largely a separate problem because the supervisor's failure
model is built on the USB host down to host_absent waiting on dwc2
enumeration lines; the --target alsa device section, still stamped
unvalidated; and coefficient double-buffering for live preset changes,
designed in DSP_MODE_DESIGN.md but not implemented -- today a preset is
loaded once at startup and a change is a restart.
On the transport side: a supervisor rule to re-bind after a re-prime storm (the re-prime count
over days now comes from the Phase 6 daily read); the Pi's re-prime split (805
once after an RX RECOVER at start); the Mac constant and the gadget's
share of the USB legs (not reachable by profile); the sink status flags
(rtp_seq_id_error, rtp_sac_error, all_muted on sink 1) that read true
on 2026-09-07 14:12 UTC, accumulated since an earlier fetch and reset by
it, never gated on.
