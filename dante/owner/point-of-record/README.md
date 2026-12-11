# The owner source of the point of record

`main.cpp` here is the owner's source as built for the installed, accepted
binary (`usb16x16-dante-owner` 201667ed: the Dante TX expansion and routing
matrix `usb16x16 dante-tx v1` and Control Room Talkback `usb16x16 talkback v1`,
monitor v3, on top of 22f73f2f's Control Room sources, input strips and
32-channel Dante receive with the USB return selector; accepted 2026-12-11
after the full hardware batteries at 48 kHz and 96 kHz with `RX_CHANNELS=32`
and `TX_CHANNELS=32`): sha256 bea0188c. The installer builds this file with
the headers, the bridge core and the input strips kept beside it (`*.hpp`,
`dante_tx.hpp` new, `bridge_core.cpp`, `input_strip.cpp`,
`usb16x16/bridge_core.hpp`, `usb16x16/input_strip.hpp`): copies taken on
2026-12-11 of the files 201667ed was built from on the Pi (the development
line at commit 97837bd3; bridge core b5db0626 and ce79563b, input strips
48dd32f3 and fe303357). Built with the installer's line under GCC 14.2.0
(Debian trixie, aarch64, on `audio-dev`) these files alone give 201667ed byte
for byte. Every file here is pinned in `install/pins.sha256`.

It runs with the start wrapper dc0db95a (`dante/service/usb16x16-dante-start-transport`,
the Inferno widths) and, with `DANTE_RX_CHANNELS=32` in `install.conf`, the
Inferno config's `RX_CHANNELS "32"`. On the author's Pi `TX_CHANNELS "32"` is
set by `install/dev-unit/install-dante-tx32.sh`; `install.conf` has no key for
the transmit width, so the installer renders `TX_CHANNELS "16"`. The runner
beside it is e7e9fcb6, built by the installer from the live `dsp-core/`.

Before 201667ed (both 2026-12-11) this directory held the owner 22f73f2f
(Phase A + Phase B + Milestone D2, main.cpp cecf0fdd) and the files it was
built from. They are kept, unchanged, in `install/dev-unit/owner-strips-src/`,
where the development unit's owner-strips bundle takes them from. Before
that it held bb3cd6ca (the idle-phase owner with the monitor block, accepted
2026-11-24, main.cpp 4d885b76), kept in `install/dev-unit/owner-idlephase-src/`
for the monitor and idle-phase bundles. Before 2026-11-24 it held c84e6a36
("ratepoll", accepted 2026-11-01, main.cpp ec8d60bc):
`git show 197945b:dante/owner/point-of-record/main.cpp`.

`../main.cpp` is the development line. Today it is the same file (bea0188c).
When a later owner is accepted, freeze these files where the bundles that
need them can read them, replace this file with the new source, replace or
remove the copies beside it, and update `install/pins.sha256` and the owner's
build line in `install/install.sh`.

Do not edit these copies.
