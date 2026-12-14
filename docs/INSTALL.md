# Installing USB-AoIP on a Raspberry Pi 5

From a blank SD card to a device a computer sees as a 32 x 32 USB audio
interface (16 x 16 with `USB_CHANNELS=16`) and a Dante network sees as a
16 x 16 device (32 x 32 with `DANTE_RX_CHANNELS` / `DANTE_TX_CHANNELS`). You
edit one config file; you do not edit a script.

In outline: write the SD card, clone this repository, `sudo install/install.sh
config`, then `sudo install/install.sh install`, rebooting and running it again
each time it stops to say so (the kernel, the USB-C port and, at 32, the kernel
it builds: 2 to 3 hours in all at 32, mostly unattended; under an hour at 16).

Read the README's "What you need" first. In short: a Pi 5 powered by
something other than its USB-C port, wired Ethernet on a network that
already has a Dante clock leader, and a second way in (Wi-Fi) for the web
page and SSH.

> **State of this document, 2026-11-10 (32 x 32 added 2026-12-14).** The
> installer was written and tested off the Pi: every file it installs is checked byte for byte against
> the development unit's, and its build steps and the kernel modules are
> built on arm64 in CI. It has **not yet been run end to end on a Pi**. The
> steps marked *(unverified on hardware)* are the ones that could not be
> checked without one; `docs/install/TO-VERIFY.md` lists them.

## 1. The SD card

1. With Raspberry Pi Imager, write **Raspberry Pi OS Lite (64-bit)**, the
   release based on Debian 13 "trixie".
2. In the Imager's settings, set a hostname, a user and password, your Wi-Fi,
   and enable SSH. The Wi-Fi is how you will reach the Pi; the wired port is
   for audio.
3. Boot the Pi with Ethernet connected to the Dante switch and power from
   PoE or the GPIO header. Do not power it from the USB-C port: that port
   becomes the connection to the computer.
4. SSH in over Wi-Fi.

## 2. Get the repository

```bash
sudo apt-get update && sudo apt-get install -y git
```

```bash
git clone https://github.com/squeaksquad/USB-AoIP.git && cd USB-AoIP
```

## 3. Write the config

```bash
sudo install/install.sh config
```

This writes `/etc/usb-aoip/install.conf` with values detected on the
machine and prints it. Check, and edit if needed:

| Key | What to check |
|---|---|
| `AUDIO_IF` | The wired port on the Dante network. `eth0` on Raspberry Pi OS. |
| `AUDIO_IF_SETUP` | `none` leaves the port's network settings alone: right when the Dante network has a DHCP server. `link-local` makes a NetworkManager connection with a 169.254.x.y address: right for a Dante network with no DHCP server, which is most small ones. It is the connection the development unit runs with (link-local, never the default route); the installer making it has not been tried. |
| `MGMT_IF` | Where the web page listens. `wlan0` if the Pi has Wi-Fi. |
| `DEVICE_NAME` | The name the computer and Dante Controller show. |
| `USB_SERIAL` | Derived from the Pi's serial number, so two units on one computer do not collide. |
| `DANTE_DEVICE_ID` | The wired port's MAC address followed by `0000`; unique on the network. |
| `WEB_TLS` | `self-signed` (the default) encrypts the page with a certificate made on the unit; your browser warns once. `provided` uses your own; `off` is plain HTTP. `docs/web/ACCESS.md` explains the choice. |
| `DANTE_RX_CHANNELS`, `DANTE_TX_CHANNELS` | The Dante receive and transmit widths, 16 (the default) or 32. At 32 the page picks which receive channels return to the computer and routes the computer's playback onto the transmit channels; `install` refuses 32 if the owner it builds lacks either feature. |
| `USB_CHANNELS` | The USB gadget's width, 32 (the default) or 16. 32 is the development unit's 32 x 32 set and needs a kernel built on the Pi first (1-2 h, in `install`); 16 runs on Raspberry Pi's own kernel and is the choice for a host other than a Mac. Read "USB 32 x 32" below. |
| `OPERATOR_USER` | Your login. It gets password-free `systemctl start/stop/restart` for the audio services and nothing else. Empty it to install no such rule. |

`install/install.conf.example` describes every key. Nothing in this file
tunes audio.

## 4. Install

```bash
sudo install/install.sh install
```

It stops twice on a fresh system, each time telling you what to do, and is
safe to run again:

1. **The kernel.** The unit runs on kernel `6.18.34+rpt-rpi-2712`, the one
   every measurement was made on, and holds it there. A fresh Raspberry Pi
   OS has a newer one. The installer installs 6.18.34 beside it and stops,
   printing the commands that remove the newer kernel packages so the Pi
   boots 6.18.34. Run them, reboot, run `install` again.
   *(unverified on hardware: how Raspberry Pi OS chooses among installed
   kernels at boot)*
2. **The USB-C port.** If the port is not yet a USB device controller, the
   installer adds `dtoverlay=dwc2,dr_mode=peripheral` to
   `/boot/firmware/config.txt` (keeping the old file beside it) and stops.
   Reboot, run `install` again. That line is the development unit's own; the
   installer adding it has not been tried.

Then it runs to the end, most of the time compiling Rust (the two Rust
builds took about five minutes together on the development unit):

- installs packages (compiler, cmake, ALSA headers, DKMS, ethtool);
- installs a Rust toolchain under `/var/lib/usb-aoip/build`, checked against
  its published hash;
- fetches Inferno and Statime at the pinned revisions, checks the revisions,
  submodules and lock files, applies the five Inferno patches and builds;
- builds the owner and the DSP runner from this repository;
- builds the two patched gadget modules with DKMS and checks that they, not
  the stock ones, are what `modprobe` loads;
- writes every unit, script and config with your values;
- records the hash of everything it installed in
  `/var/lib/usb-aoip/manifest`;
- enables and starts the services.

Sources and patches are verified against hashes pinned in the repository;
a mismatch is a refusal. What is built on your Pi is hashed and recorded,
not compared with anyone else's build.

## 5. The web page login

When `install` is run at a terminal it ends by asking for a password for a
first login, named after `OPERATOR_USER`. To add one later, or another:

```bash
sudo install/install.sh set-password yourname
```

It asks for the password twice and prints the page's address,
`https://<the Pi's Wi-Fi address>:8088`.

The first time a browser opens it, it warns that the certificate is not
trusted: the unit made it itself, and nobody vouches for it. The installer
printed the certificate's SHA-256 fingerprint; the browser's warning has a
"view certificate" link that shows one too. If they match, the page is your
unit and the connection is encrypted; accept it. The warning returns only
if the Pi's address changes and the certificate is remade.

Anyone with a login can do everything the page can, including shutting the
unit down. The page is for a local network, not the internet.

## 6. Check it

```bash
sudo install/install.sh status
```

Every installed file should be "as installed", the kernel the pinned one,
the modules loaded from `updates/dkms`, the services active, and the start
check `state=ok` (it takes about a minute after a start, and says `idle`
until something is sending the Pi audio).

Then:

1. Connect the computer to the Pi's USB-C port. A device named as
   `DEVICE_NAME` should appear with 16 inputs and 16 outputs (32 and 32 with
   `USB_CHANNELS=32`, after the reboot).
2. In Dante Controller the same name should appear with 16 transmit and 16
   receive channels. Route channels to and from another device.
3. Play audio. If the device is there but silent, check that the network has
   a clock leader: `journalctl -u usb16x16-statime -n 20`.

## Running it

| To | Do |
|---|---|
| See the endpoint's log | `journalctl -u usb16x16-dante -f` |
| Restart the endpoint | `sudo systemctl restart usb16x16-dante`, then wait for the start check |
| Change the sample rate | From the computer or from Dante Controller. Not from the page. Not under an open DAW session. |
| Change a value in `install.conf` | Edit it, then `sudo install/install.sh install` again |
| Update | `git pull`, then `sudo install/install.sh install` again |
| Undo the 32 x 32 kernel alone | `sudo install/install.sh kernel-boot rollback`, then reboot |
| Remove | `sudo install/install.sh uninstall` (keeps settings, presets and the Dante identity; `--purge` removes those too) |

## What the tuning assumes

The audio path is installed as measured. Two files hold its tuning, with
the development network's values as their contents. The installer never
overwrites them once they exist.

**`/etc/usb16x16/dante/transport.conf`: buffer and queue depths.** Every
depth is in frames, per sample rate. The values give the round trips in the
README on a network of one switch with a far device sending 1 ms packets and
a Mac as the host. They assume:

- one switch hop between the Pi and the devices it exchanges audio with;
- gigabit Ethernet throughout;
- macOS's class driver on the host. `PRIME_DROP` and `CAPTURE_DRAIN` cancel
  a start-up offset specific to it. On another host they are harmless but
  the round trip may differ from the README's and has not been measured.

On a bigger or busier network the depths may be too shallow, which shows as
dropouts, not as a wrong latency. The start wrapper refuses values outside
the ranges it knows (`dante/service/usb16x16-dante-start-transport` lists
them); it does not know what your network needs. Changing a depth is a
change to the audio path: measure before and after.

**`/etc/usb16x16/dante/startcheck.conf`: the start check.** After each
endpoint start it counts received Ethernet frames of 128 bytes and over on
the audio port and compares the rate with a whole number of Dante flows; a
start that is losing packets is restarted, at most four times. It assumes:

- Dante audio is the only steady traffic of that size on the audio port. A
  video stream or a backup running over the same port would make every
  start look wrong;
- the port's driver has per-size receive counters (`ethtool -S`); without
  them the check says so and does nothing;
- a lossy start is short by the amounts seen on the development network
  (about 800 or 115 packets a second). A loss of exactly one whole flow's
  worth would pass;
- the tolerance and idle floor were measured at 48 kHz.

If it restarts the endpoint over and over on a network that sounds fine,
raise `USB16X16_STARTCHECK_TOLERANCE` or set `USB16X16_STARTCHECK_MAX=0`;
`journalctl -u usb16x16-dante-startcheck` shows the rates it read.

## Hardware PTP timestamps

By default Statime uses software packet timestamps (`PTP_TIMESTAMPS=software`,
rendering `hardware-clock = "none"` in `statime.toml`), which works on any
wired Ethernet port without touching `/dev/ptp*` or kernel clock state and is
what the README's latency figures were measured on.

Boards whose wired port exposes an IEEE 1588 PTP hardware clock (such as the
Raspberry Pi 5's `eth0` / `/dev/ptp0`) can opt into hardware timestamps in
`/etc/usb-aoip/install.conf`, then run `install` again:

- `PTP_TIMESTAMPS=software` — software timestamps only (`hardware-clock = "none"`).
- `PTP_TIMESTAMPS=auto` — uses the port's PHC when present and falls back to
  software timestamps on boards without one (`hardware-clock = "auto"`).
- `PTP_TIMESTAMPS=hardware` — requires a PHC on `AUDIO_IF` (`hardware-clock = "required"`);
  both the installer and Statime refuse to start without one.

On the development Pi 5 (`eth0`, `macb`), the stock pinned Statime binary locks
over `/dev/ptp0` with no patch needed (settled median offset 73 ns vs. 1,343 ns
software, delay span 122 ns vs. 3,272 ns, `CLOCK_TAI` offset untouched). At
48 kHz direct (`USB16X16_LOOP_CHANNELS=8`), it passed the full Mac measurement
battery (noise probe at 32 frames, four loaded 800-impulse runs all at `368` /
`daw_timeline` `520` with spread 0 and score 1.000 matching the software
control to the sample, 30 s bit-exact with 0 mismatches/slips, and a 600 s
soak with 0 discontinuities and 0 owner/Statime errors). `software` remains the
default for maximum board portability. When combined with `PTP_SANDBOX=1`, the
installer also grants Statime `CAP_NET_ADMIN` and `CAP_SYS_TIME`, replaces
`PrivateDevices=yes` with `DevicePolicy=closed` + `DeviceAllow=char-ptp rw`,
and writes `/etc/udev/rules.d/90-usb-aoip-ptp.rules` so the service account can
open `/dev/ptp*` *(unverified on hardware with the sandbox on)*.

## The clock service as an ordinary user

By default the PTP follower, Statime, runs as root with its clock socket in
`/tmp`, as the project was measured. `PTP_SANDBOX=1` in `install.conf`,
then `install` again, runs it as the audio account with only the two
capabilities it needs, sandboxed, with the socket in
`/run/usb16x16-statime` where only that account can reach it.

It is off by default for one reason: it changes the Statime unit and
config, one line of the Inferno config and the socket path in the Dante
unit, and the clock is what the whole audio path hangs on. Nobody has run
it. If you turn it on, check that `journalctl -u usb16x16-statime` shows no
permission errors, that the Dante service starts, and that audio passes;
then measure as for any change to the audio path. `PTP_SANDBOX=0` and
`install` puts everything back.

## Showing whether the clock has a leader

The unit is a PTP follower: with no other Dante device leading the clock, no
audio flows. As built from the pinned sources, the clock service says nothing
that shows whether it has a leader, so the page reports the clock state as
unknown.

`PTP_STATE=1` in `install.conf`, then `install` again, builds Statime with
one extra patch (`dante/patches/statime/0001-publish-port-state.patch`) that
writes its PTP port state to `/run/usb16x16-clock/port-state` each time it
changes. The page then shows "Locked to a leader", or a warning that no
device is leading the clock.

It is off by default because it changes the clock service's binary, and the
patch is a draft: it applies and compiles (CI builds it), and has never run.
With the option off the patch is not applied and the unit file is the
accepted one. If you turn it on, check the file appears and changes when you
unplug the leader, then measure as for any change to the audio path.
`PTP_STATE=0` and `install` builds the pinned Statime again.

## The Control Room without a login

By default every part of the page needs a login. `MONITOR_OPEN=1` in
`install.conf`, then `install` again, lets anyone who can reach the page on
the management network use the Control Room without one: the level of each
set up to the maximum set under Level safety, dim, mute, solo, Listen as,
the speaker set. They also see the device's status and meters. Everything
else still needs a login, through the Sign in link the page then shows in
its header. The installer adds `--open-monitor` to the web service's
arguments in `/etc/usb-aoip/web.env`; `MONITOR_OPEN=0` and `install` takes it
out. It changes nothing on the audio path. `docs/web/ACCESS.md`, "Open
monitor access", says what it opens and to whom.

## USB 32 x 32

With `USB_CHANNELS=32` the computer sees 32 inputs and 32 outputs at every rate
(44.1 to 96 kHz). It is the set the development unit runs since 2026-12-14:
three more gadget patches (32 channels, two transactions a microframe at 88.2
and 96 kHz, the IN close guard), the 32 x 32 gadget script and its drop-in,
the owner's `--usb-channels 32` with the transport keys of
`dante/service/transport-usb32.conf`, and a rebuilt kernel. The Dante widths
(`DANTE_RX_CHANNELS`, `DANTE_TX_CHANNELS`) are separate keys.

The kernel is needed because at two transactions a microframe dwc2, the USB
controller driver, loses two microframes each way at the first frame-number
wrap of a stream (`kernel/dwc2-isoc-frame-wrap-6.18.34.patch` fixes it).
dwc2 is built into the kernel, so DKMS cannot replace it. `install` therefore:

1. builds Raspberry Pi's own kernel package source for `KERNEL_PIN` (only
   `6.18.34+rpt-rpi-2712` is pinned), fetched from `archive.raspberrypi.com`
   and checked against `install/sources.pins`. It first builds the unpatched
   source as a control, which must give the package's own kernel image byte
   for byte, then the patched one, which must give the development unit's
   image (1d30ad4a). Either mismatch is a refusal and nothing is installed.
   This takes 1 to 2 hours on a Pi 5 and several GB under
   `/var/lib/usb-aoip/build/kernel` (the tree may be removed afterwards; the
   image is kept in `kernel/out/`). It can be run alone first,
   `sudo install/install.sh build-kernel` (the build itself runs as the user
   who ran sudo); `install` then finds the image built and goes on.
   *(unverified on hardware: that the Pi's compiler reproduces the package's
   image; docs/install/TO-VERIFY.md)*
2. copies the image to `/boot/firmware/kernel_2712-dwc2wrap.img`, keeps
   `config.txt` as `config.txt.usb-aoip-before-kernel` and appends

   ```
   [all]
   kernel=kernel_2712-dwc2wrap.img
   initramfs initramfs_2712 followkernel
   ```

   so the next boot and every one after it starts the patched kernel (it is
   the same release, so the installed modules and DKMS's build serve both).
   It refuses if `config.txt` already chooses a kernel. `[tryboot]` is not
   used.
3. ends by asking for a reboot. Until then the gadget runs on the stock
   kernel, where 88.2 and 96 kHz lose those microframes.

`sudo install/install.sh kernel-boot status` says whether the image is in
place, whether `config.txt` boots it and whether it is running.
`sudo install/install.sh kernel-boot rollback` puts `config.txt` back as it
was and removes the image; reboot to run the stock kernel. It refuses, and
changes nothing, if `config.txt` was edited after the lines went in: take
the three lines out by hand (compare with the kept copy), remove the kept
copy, and run it again.

Going back to 16: set `USB_CHANNELS=16` and run `install` again. It rebuilds
the modules with the four patches, removes the 32 x 32 gadget script and
drop-in, puts the 16 x 16 `transport.conf` back (refusing if you edited the
32 x 32 one: move it aside first), and rolls the kernel back as above.
`uninstall` rolls the kernel back too. A `transport.conf` you edited is kept
across reinstalls at the same width.

## Kernel upgrades

The gadget needs two kernel modules (`u_audio`, `usb_f_uac2`) with this
project's four patches (seven at `USB_CHANNELS=32`). They are built by DKMS, which rebuilds them for any
new kernel: it fetches that kernel release's own copies of the five source
files, applies the patches, and builds.

The patches apply exactly to Linux 6.18.34 through 6.18.49. From 6.18.50
the upstream code changed and `uac2-rate-request` no longer applies. DKMS
then refuses, with the reason in its log, instead of building something
approximate; the stock modules load and the gadget does not start.

That is why the installer holds the kernel at `KERNEL_PIN`. To stay safe:

- leave the hold in place (`apt-mark showhold`);
- before moving to another kernel, check it:
  `kernel/dkms/prepare-sources.sh <release>` exits 0 if the patches apply;
- to pin a different release in the 6.18.34 to 6.18.49 range, set
  `KERNEL_PIN` and run `install` again. Only 6.18.34 has measurements
  behind it.

Without network at build time, put the five files
(`f_uac2.c u_audio.c u_audio.h u_uac2.h uac_common.h` from
`drivers/usb/gadget/function` of that release) in
`/var/cache/usb-aoip-uac2/<X.Y.Z>/`.

## A unit built by the old installer chain

The development unit was built by the incremental installers in
`history/installers/`, not by this one. `sudo install/install.sh adopt`
reads what is installed there and writes the `install.conf` and manifest
that describe it. It writes those two files and nothing else; `status` then
works on that unit. `install` is refused there while the old AES67 service
is enabled. `docs/install/author-pi-mapping.md` has the mapping.

## What gets installed where

| Path | What |
|---|---|
| `/etc/usb-aoip/install.conf` | The site config |
| `/etc/usb-aoip/web-auth`, `web.env`, `tls/` | The page's logins; its TLS, bind and open-monitor arguments; its key and certificate |
| `/var/spool/usb-aoip/inbox` | Requests from the page to the root helper: the page can drop files here and cannot list them |
| `/var/lib/usb16x16-apply` | The root helper's status and receipts; the monitor's limits (`monitor-limits`) |
| `/run/usb-aoip-monitor`, `/var/lib/usb-aoip-monitor` | The monitor's state, which the page's service writes and the Dante owner reads, and its remembered copy (made by systemd for the page's unit) |
| `/etc/usb16x16/dante/` | Inferno and Statime configs, `transport.conf`, `startcheck.conf`, `owner.conf` (written by the page) |
| `/etc/usb16x16/dsp/` | DSP presets applied from the page |
| `/usr/local/libexec/usb16x16-dante/` | The owner, Statime, the start wrapper, the start check |
| `/usr/local/lib/usb16x16-dante/alsa-plugins/` | The Inferno ALSA plugin |
| `/usr/local/sbin/setup-usb-aoip`, `usb16x16-stall-tuning` | The gadget script; governor tuning |
| `/usr/local/sbin/setup-usb-aoip-32x32`, `/etc/systemd/system/usb-16x16.service.d/20-usb-aoip-32x32.conf` | Only with `USB_CHANNELS=32`: the 32 x 32 gadget script and the drop-in that runs it |
| `/boot/firmware/kernel_2712-dwc2wrap.img`, `config.txt.usb-aoip-before-kernel` | Only with `USB_CHANNELS=32`: the dwc2 frame-wrap kernel and `config.txt` as it was before the three lines that boot it |
| `/usr/local/bin/usb16x16-web`, `usb16x16-apply` | The page's service; the root helper that applies its requests |
| `/etc/systemd/system/usb-16x16.service`, `usb16x16-*` | Units |
| `/lib/modules/<kernel>/updates/dkms/` | The two gadget modules |
| `/var/lib/usb16x16-dante/` | The Dante identity, saved subscriptions, the learned clock offset |
| `/var/lib/usb-aoip/` | The page's files and presets; the build tree; the manifest |
| `/etc/sysctl.d/90-usb16x16-compaction.conf`, `/etc/NetworkManager/conf.d/90-usb16x16-eth0-carrier.conf` | One sysctl; keep the audio port's address through a cable pull |
| `/etc/udev/rules.d/90-usb-aoip-ptp.rules` | Only with `PTP_SANDBOX=1` and `PTP_TIMESTAMPS=auto\|hardware`: lets the clock service account open `/dev/ptp*` |

Unit, binary and directory names keep the project's older `usb16x16`
prefix. The device is `USB-AoIP` (or your `DEVICE_NAME`) wherever a user
sees it.
