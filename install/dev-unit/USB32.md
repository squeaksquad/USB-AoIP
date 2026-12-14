# USB-AoIP 32 x 32 on the development unit

The operator DECIDED on 2026-12-11 that 32 x 32 replaces the 16-channel USB-AoIP
device: one device, the same name. Three pieces make the switch. This file gives
their order. Nothing here was installed or run on the Pi when it was written
(2026-12-13).

## The pieces

| Piece | What it changes | Script |
|---|---|---|
| Owner | Owner 201667ed -> e30b5639 (the anchored candidate 32 x 32 was measured with), start wrapper dc0db95a -> 3b4f64f3 (keys `USB_CHANNELS`, `PRIME_ANCHOR`, `TIE_PITCH`, `STARVE_FLOOR`), `transport.conf` 6818176f -> `dante/service/transport-usb32.conf` 34356349 (`USB_CHANNELS=32`, `PRIME_ANCHOR=1`, `TIE_PITCH=1`, `STARVE_FLOOR=41`) | `stage-owner-usb32.sh`, `build-owner-usb32.sh`, `install-owner-usb32.sh` |
| Gadget | `u_audio.ko` ed539ca8 -> 562792bd, `usb_f_uac2.ko` 505c6ad0 -> 9e62451d, `setup-usb-aoip-32x32` and `usb-16x16.service.d/20-usb-aoip-32x32.conf` | `kernel/build-usb32.sh`, `install-usb32-gadget.sh` |
| Page | Web and applier 1.17.0: 32-entry maps when the owner's status says `usb 32` | `install-access.sh` (access bundle) |

The module pair is the four installed patches plus `kernel/uac2-channels32`,
`kernel/uac2-high-bandwidth-624` and `kernel/uac2-in-close20` (all `-6.18.34.patch`,
copied from `history/experiments/usb32/`). The gadget script is `gadget/setup-usb-aoip`
(65d26567) with the masks set to 4294967295 and `p_hs_bint` / `c_hs_bint` set to 1.
Nothing else changes, so the name, serial, rates and `req_number` 4 stay the same.

## Staging and building (unprivileged)

Copy these files into `~/usb-16x16-work/gadget-usb32/` on the Pi:

- `kernel/build-usb32.sh` and the seven `kernel/uac2-*-6.18.34.patch`;
- `install/dev-unit/install-usb32-gadget.sh`;
- `gadget/setup-usb-aoip-32x32`;
- `gadget/usb-16x16.service.d/20-usb-aoip-32x32.conf`.

Run `./build-usb32.sh` there. It runs at nice 19 with one job. It refuses if the
control build does not reproduce the installed pair. It also refuses unless
`build/usb32/` comes out as the pinned 562792bd / 9e62451d. Measurement runs
share the Pi, so build between them.

## Install order

1. **Owner bundle** (steps 1 and 2 in one). On the Mac, `install/dev-unit/stage-owner-usb32.sh`
   makes `build/usb-aoip-owner-usb32.tgz` (list `owner-usb32.sha256`; owner sources frozen in
   `owner-usb32-src/`). On the Pi, in the unpacked bundle: `./install-owner-usb32.sh status`,
   `./build-owner-usb32.sh` (unprivileged, nice 19, must print e30b5639), then
   `sudo ./install-owner-usb32.sh install`. It swaps the owner, the start wrapper and
   `transport.conf` together, keeps the old ones as `*.pre-usb32`, and does not restart
   the owner.
2. **`USB_CHANNELS=32`** is in the `transport.conf` that step 1 installs. The owner is not
   restarted. The wrapper reads the key only when the owner starts, and step 3 stops and
   starts the owner around the swap. That makes the switch clean.

   If anything restarts the owner between steps 1 and 3 (an Apply, the start check, a
   reboot), it starts 32 wide on the 16-wide gadget. The endpoint's USB half then stays
   closed until step 3, so run step 3 right away. If the gadget was already made 32 wide
   with `--force-owner-later`, step 1 says so, and the owner needs
   `sudo systemctl restart usb16x16-dante`.

   Do not add `USB_CHANNELS` to `transport.conf` by hand first: step 1 refuses a
   `transport.conf` that is not 6818176f.
3. **`sudo ./install-usb32-gadget.sh install`.** It refuses unless the owner side is
   ready: `USB_CHANNELS=32`, a wrapper that knows the key and an owner that knows
   `--usb-channels`. `--force-owner-later` overrides that check. It stops
   `usb16x16-dante` and `usb-16x16.service`, swaps the modules, adds the gadget script
   and drop-in, and runs depmod. It then waits up to 20 s for configured/high-speed,
   masks 4294967295, bInterval 1 and the four rates. If any check fails, it puts the
   16-channel set back by itself. Finally it starts `usb16x16-dante` again if it was
   running.
4. **Access bundle 1.17.0** (`install-access.sh install`).

## Rollback order

1. Roll back the access bundle.
2. Set `USB_CHANNELS=16` in `transport.conf`, or remove the key. Do not restart. Change
   nothing else in the file: step 4 takes it back only with that one line changed.
3. Run `sudo ./install-usb32-gadget.sh rollback`. It refuses while `USB_CHANNELS` is 32
   unless you pass `--force-owner-later`. It restores the `*.pre-usb32` modules,
   removes the gadget script and drop-in, and waits for the 16-wide gadget (65535,
   bInterval 0).
4. Run `sudo ./install-owner-usb32.sh rollback`. It refuses while the gadget is 32 wide
   (the `20-usb-aoip-32x32.conf` drop-in, the usb32 `u_audio.ko` or a 32-wide gadget in
   configfs). It puts back owner 201667ed, wrapper dc0db95a and `transport.conf` 6818176f,
   and restarts the owner.

`setup-usb-aoip` and `10-usb-aoip.conf` are never written, so the 16-channel gadget is
always there to fall back to. The protected baseline is not touched.

## Still owed on hardware

- **`build-usb32.sh` has never run.** The patch chain and the patched sources' hashes
  were reproduced on the Mac from Linux v6.18.34 with `patch -F0`:
  - control: 6c68dc36 / 15202d6f
  - usb32: 44d1ed70 / 45e85260

  The script also requires the tree's `f_uac2.c.before-shared-clock` to be upstream's
  b1702f01. That has not been checked on the Pi, and if it differs the script refuses.
- **`install-usb32-gadget.sh` has only run against a stand-in root**
  (`test-install-usb32-gadget.sh`). Its real module unload and load, depmod and
  drop-in override have not run on the Pi. Neither has a reboot with the pair under
  `updates/usb-16x16/`.
- **`install-owner-usb32.sh` has only run against a stand-in root** (`test-owner-usb32.sh`).
  `build-owner-usb32.sh` ran on the Pi on 2026-12-14 and gave e30b5639; `status` ran there.
  The wrapper's line with `transport-usb32.conf` adds `--usb-channels 32 --prime-anchor
  --tie-pitch --starve-floor 41` to today's at every rate. The measured runs gave the owner
  the same flags by hand through the candidate launcher, not through the service.
- **The Mac.** The same name and serial (AUDDEV001) come back with 32 channels. Check
  that Audio MIDI Setup, Pro Tools and Dante Switcher take the new width. If they do
  not, `sudo killall coreaudiod`.
- **Acceptance** is the audio path's full battery at each rate in use: noise probe at
  32, 4 x 800 loaded impulses and the 600 s soak. The in-close20 pair has been measured
  only at 32 channels / 48 kHz in a short loop. The handoff tail has the open 88.2 and
  96 kHz items.
- **The from-scratch installer** (`install/install.sh`, `kernel/dkms/`) still builds
  16 x 16.
