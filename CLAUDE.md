# USB-AoIP (USB / Dante and AES67 bridge)

Raspberry Pi 5 as a class-compliant UAC2 gadget (`USB-AoIP`, 32 x 32 or 16 x 16,
44.1-96 kHz, packed 24-bit), bridged both ways to Dante through Inferno. The older
AES67 / RAVENNA path is the rollback; its service is stopped. The Mac measures the
round trip with a CoreAudio impulse harness.

Priorities, in order: protect the verified USB baseline, sample-accurate latency
measurement, a sub-10 ms research target, persistent services, optional DSP mode.

This file holds rules and pointers only. Don't add status, dates, hashes or install
history here: those go in `PROJECT_HANDOFF.md`, which wins over every other document.

## Start of a session

1. Read the top section of `docs/NEXT_SESSION_PROMPT.md`: installed versions and open list.
2. Read the tail of `PROJECT_HANDOFF.md`: the last ACCEPTED entry and everything after it.
3. For what a file or directory is, or why it exists, search `docs/REPO_MAP.md`. Never
   read it whole.

`PROJECT_HANDOFF.md` is about 20,000 lines, chronological and append-only. Never read it
whole or rewrite an entry. Corrections are RETRACTED / CORRECTION notes on the section they
amend: trust the note, keep the measurement. To find entries:

```bash
grep -nE '^#{2,4} ' PROJECT_HANDOFF.md
grep -nE '^\*\*(MEASURED|ACCEPTED|INSTALLED|FOUND|ROOT CAUSE|CORRECTION|DEFERRED|SOAKED|IMPLEMENTED|STAGED|DONE|DECIDED|CHECKED)' PROJECT_HANDOFF.md | cut -c1-200 | tail -40
```

Paths in entries before 2026-11-10 use the old layout; `work/MOVED.md` maps them.

## Hosts

- Pi: `ssh -o HostKeyAlias=audio-dev.local bdimaio@169.254.92.97` (`eth0`). Backup when
  eth0 is down or being changed: `bdimaio@192.168.1.201` (`wlan0`), same `HostKeyAlias`.
  The page is `http://aoip.local`.
- `eth0` also carries the Dante audio. Working SSH doesn't mean the flows are healthy, and
  bulk copies must stay out of measurement runs.
- Pi staging directory: `/home/bdimaio/usb-16x16-work`.
- Services: `usb-16x16` (gadget, protected), `usb16x16-dante` (the owner),
  `usb16x16-statime` (PTP), `usb16x16-web` and `usb16x16-apply` (page and applier),
  `usb16x16-governor`; `usb16x16-aes67` is the stopped rollback.
- Service, binary and file names keep the `usb16x16` / `usb-16x16` prefixes. Mac tools take
  the device name from `USB16X16_DEVICE` (default `USB-AoIP`).

## Where things are

| Path | What it is |
|---|---|
| `dante/` | Network side: the owner, Inferno and Statime patches, config, units, discovery and rate control |
| `gadget/`, `kernel/` | USB gadget setup and units; UAC2 and dwc2 patches, builds, DKMS |
| `dsp-core/`, `dsp-compiler/` | DSP stage and bridge core (C++); preset compiler and its verifiers |
| `web-control/`, `web-ui/` | Control service and root applier; the page (ES modules, no build) |
| `install/` | From-scratch installer (`docs/INSTALL.md`; owed on hardware: `docs/install/TO-VERIFY.md`) |
| `install/dev-unit/` | Staged, hash-pinned updates for the author's Pi, which `install.sh install` refuses |
| `tools/` | Latency harness, diagnostics, capture analysis |
| `docs/design/`, `docs/web/` | Designs and results; page access model and file contracts |
| `history/` | Superseded installers and experiments, for rollback and reasons. They don't run in place |
| `outputs/` | Nested clone of `squeaksquad/USB-AoIP-evidence`, ignored here. Commit evidence there |

Each product directory has a README; the ones in `web-ui/` and `web-control/` are long, so
read them by section.

## Never

- Edit `work/protected-baseline-2026-08-31/`, or change the gadget module,
  `setup-usb-16x16` or `usb-16x16.service` in place. Experiments use distinct names and
  carry restore commands.
- Check out in place a commit that still tracks `outputs/` (before aa9541e, and the tag
  `layout-2026-11-01`): switching back deletes the evidence clone's files. Use
  `git worktree add` or `git show`. To recover: `git -C outputs checkout -- .`
- Touch `Pi Testing/` (private session and audio).
- Run `bitexact` before the operator has muted the monitors: it plays full-scale noise on
  every output.
- Poll the AES67 daemon's `/api/sink/status/N`: reading it resets the arrival-lead minimum.
- Run two rate controllers at once: keep `DanteSwitcher.app` quit while the Pi's own USB
  rate following is on.

This repository is public: no passwords, private notes or session audio in commits.

## Changing code

- Installed text files are repository files with values substituted, so editing a product
  file changes what gets installed. Run `bash install/test-render.sh`.
- Installers refuse on a SHA-256 mismatch. When a pinned file changes on purpose, re-pin it
  (`install/pins.sha256`, `install/dev-unit/*.sha256`) and record the hash in the handoff.
  For the page, web service, applier or their units, run `bash install/dev-unit/test-access.sh`.
- `dante/owner/point-of-record/` is the accepted owner that the installer builds;
  `dante/owner/` and `dsp-core/` are the development line. `install/dev-unit/*-src/` and
  `install/dev-unit/wrapper-*/` are frozen copies: don't edit them.
- Roll back installers in the reverse of the order they were installed.
- `web-ui/` modules stay flat (installers copy `web-ui/*.mjs` only), and `dsp-compiler/`,
  `web-control/` and `web-ui/` stay siblings (they import and serve each other by path).
- `docs/web/MONITOR-FILES.md` is the contract for the monitor's files. The web service,
  applier and owner all parse them, so change all three together.
- List any new patch to a GPL upstream in `LICENSING.md`.

Run the tests for what you touched; `.github/workflows/ci.yml` has the full set, including
the C++ builds:

```bash
node --test web-ui/*.test.mjs
node --test dsp-compiler/*.test.mjs
python3 -m unittest discover -s web-control -p 'test_*.py'
python3 -m unittest discover -s dante/discovery -p 'test_*.py'
bash dante/service/test-dante-start.sh transport
```

## Measuring and accepting

- Change one variable at a time. Record hashes, commands, logs and results for every
  accepted point.
- Measurements gate on a detected return signal, never on sink flags. The standard figure is
  RTL Utility at 32 CoreAudio frames; the harness's `daw_timeline` line is accepted as that
  figure.
- **Audio path changed** (buffer or queue depths, servo or timing, owner or bridge builds,
  Inferno or plugin config, the gadget's data path): four loaded 800-impulse runs and a
  ten-minute soak of all channels before ACCEPTED.
- **Audio path unchanged** (control, status, UI, arbiter or applier decisions, a kernel patch
  outside the data path whose control build reproduces the installed module): its own
  behavioural checks, a noise probe at 32, and `dante/measure-candidate.sh soak 120 32`.
- ACCEPTED is the operator's word, not the session's.
- Locate a failed soak or probe before blaming the change: the owner's `out_holes` /
  `back_holes` first (they count only all-channel runs of 8+ frames), then an eth0 capture
  read per channel with `tools/analysis/channel-zeros.py`. The far loop (Pulse, MADI, Metric
  Halo) can produce zeros by itself.
- Launch long runs detached and poll them. A bridge RECOVER during a service measurement is
  counted, not fatal.
- Evidence file naming is described in `docs/REPO_MAP.md`, "`outputs/latency/` naming".
