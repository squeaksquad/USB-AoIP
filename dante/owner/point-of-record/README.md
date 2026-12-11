# The owner source of the point of record

`main.cpp` here is the owner's source as built for the installed, accepted
binary (`usb16x16-dante-owner` 22f73f2f, the unified Phase A + Phase B +
Milestone D2 owner: the Control Room sources, the input strips, 32-channel
Dante receive with the USB return selector; accepted 2026-12-11 after the
full hardware batteries at 48 kHz and 96 kHz with `RX_CHANNELS=32`): sha256
cecf0fdd. The installer builds this file with the headers, the bridge core
and the input strips kept beside it (`*.hpp`, `bridge_core.cpp`,
`input_strip.cpp`, `usb16x16/bridge_core.hpp`, `usb16x16/input_strip.hpp`):
copies taken on 2026-12-11 of the files 22f73f2f was built from (the bundle
pinned by `install/dev-unit/owner-strips.sha256`, manifest c3a191a1; bridge
core 90e1d734 and e08133a6, input strips 48dd32f3 and fe303357). Built with
the installer's line under GCC 14.2 (Debian trixie, aarch64) these files give
22f73f2f byte for byte. Every file here is pinned in `install/pins.sha256`.

It runs with the start wrapper dc0db95a (`dante/service/usb16x16-dante-start-transport`,
the Inferno widths) and, with `DANTE_RX_CHANNELS=32` in `install.conf`, the
Inferno config's `RX_CHANNELS "32"`; the runner beside it is e3e5900f, built
by the installer from the live `dsp-core/`.

Before 2026-12-11 this directory held the owner bb3cd6ca (the idle-phase
owner with the monitor block, accepted 2026-11-24, main.cpp 4d885b76) and
the files it was built from. They are kept, unchanged, in
`install/dev-unit/owner-idlephase-src/`, where the development unit's
monitor and idle-phase bundles take them from. Before 2026-11-24 it held
c84e6a36 ("ratepoll", accepted 2026-11-01, main.cpp ec8d60bc):
`git show 197945b:dante/owner/point-of-record/main.cpp`.

`../main.cpp` is the development line. Today it is the same file (cecf0fdd).
When a later owner is accepted, replace this file with its source, replace or
remove the copies beside it, and update `install/pins.sha256` and the owner's
build line in `install/install.sh`.

Do not edit these copies.
