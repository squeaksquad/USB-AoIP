# Hand-run helpers for the 32-channel experiments (Mac side)

Used by the sessions of 2026-12-11 / 12 (handoff entries of those dates). Not
installed, not in CI. Copy them to a scratch directory and build `setrate`
there (`swiftc -O setrate.swift -o setrate`); `rate32.sh` looks for it beside
itself.

- `rate32.sh up RATE` moves the Dante side with `dante-sync` (skip with
  `NOSYNC=1`), stops `usb16x16-dante`, starts the test gadget
  (`MODE=hb624|hb|hb16|1x`, `REQ=4`), sets the Mac's device rate (`DEV=`,
  default `USB-AoIP 32`) and starts a candidate owner (`OWNERBIN=`, extra
  arguments in `OWNERX=`, which replaces the default `--usb-channels 32` and
  identity maps) with the installed wrapper's depths for that rate.
  `rate32.sh down` stops the candidate, rolls the gadget back, starts the
  service and waits for the start check. It does not return the Dante side to
  48 kHz: run `dante-sync sync --rate 48000 --interface en7` after it.
- `holes-opens.sh N IMPULSES [FRAMES]`: N opens of the harness on channel 1 with
  load 0.1, one line each (the level, the impulses off it, the owner's
  `out_holes` delta, `daw_timeline`). `KEEP=path/label` keeps each JSON.
- `setrate.swift NAME RATE`: sets a CoreAudio device's nominal rate.
