# The owner source of the point of record

`main.cpp` here is the owner's source as built for the installed, accepted
binary (`usb16x16-dante-owner` e30b5639: 201667ed with `--usb-channels 16|32`
and the anchored prime, tied pitch and starve floor options, the owner half of
USB 32 x 32, installed and accepted on `audio-dev` 2026-12-14 after the
batteries at all four rates): sha256 cecc4a31. The installer builds this file
with the headers, the bridge core and the input strips kept beside it (`*.hpp`,
`prime_anchor.hpp`, `prime_pair.hpp`, `prime_return.hpp` and `starve.hpp` new,
`bridge_core.cpp`, `input_strip.cpp`, `usb16x16/bridge_core.hpp`,
`usb16x16/input_strip.hpp`): copies of `install/dev-unit/owner-usb32-src/`,
the files e30b5639 was built from on the Pi (the bridge core and input strips
are 201667ed's, unchanged). Built with the installer's line under GCC 14.2.0
(Debian trixie, aarch64) these files alone give e30b5639 byte for byte (checked
2026-12-14 in a `debian:trixie` arm64 container; on the Pi by
`install/dev-unit/build-owner-usb32.sh`). Every file here is pinned in
`install/pins.sha256`.

At `--usb-channels 16` (the wrapper passes nothing when `transport.conf` has no
`USB_CHANNELS`) and with the new options off it behaves as 201667ed, with one
difference: a `DANTE_TX v=2` or `USB_RETURN v=2` file (32 entries) is taken,
entries past 16 dropped, where 201667ed refused it. The applier writes v=2 only
when the owner's status says `usb 32`.

It runs with the start wrapper 3b4f64f3 (`dante/service/usb16x16-dante-start-transport`:
the Inferno widths and the keys `USB_CHANNELS`, `PRIME_ANCHOR`, `TIE_PITCH`,
`STARVE_FLOOR`), with `transport-idlephase.conf` at `USB_CHANNELS=16` and
`transport-usb32.conf` (34356349) at `USB_CHANNELS=32` in `install.conf`. The
runner beside it is e7e9fcb6, built by the installer from the live `dsp-core/`.

Before e30b5639 (2026-12-14) this directory held 201667ed (main.cpp bea0188c)
and the files it was built from. They are kept, unchanged, in
`install/dev-unit/owner-txtalk-src/`, where the development unit's owner-txtalk
bundle takes them from.

Before 201667ed (both 2026-12-11) this directory held the owner 22f73f2f
(Phase A + Phase B + Milestone D2, main.cpp cecf0fdd) and the files it was
built from. They are kept, unchanged, in `install/dev-unit/owner-strips-src/`,
where the development unit's owner-strips bundle takes them from. Before
that it held bb3cd6ca (the idle-phase owner with the monitor block, accepted
2026-11-24, main.cpp 4d885b76), kept in `install/dev-unit/owner-idlephase-src/`
for the monitor and idle-phase bundles. Before 2026-11-24 it held c84e6a36
("ratepoll", accepted 2026-11-01, main.cpp ec8d60bc):
`git show 197945b:dante/owner/point-of-record/main.cpp`.

`../main.cpp` is the development line. Today it is the same file (cecc4a31).
When a later owner is accepted, freeze these files where the bundles that
need them can read them, replace this file with the new source, replace or
remove the copies beside it, and update `install/pins.sha256` and the owner's
build line in `install/install.sh`.

Do not edit these copies.
