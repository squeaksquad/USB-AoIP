#!/bin/bash
# install-dwc2wrap-kernel.sh install|rollback|status (2026-12-14): makes the dwc2 frame-wrap kernel the
# development unit's default boot. Run as root from the directory holding the image.
#
# The image is the Pi's own 6.18.34+rpt-rpi-2712 kernel rebuilt with
# history/experiments/usb32/dwc2-isoc-frame-wrap-6.18.34.patch (dwc2 is built in, so it is a kernel,
# not a module); the control build was byte-identical to the running kernel_2712.img and
# Module.symvers identical, so /lib/modules and initramfs_2712 serve it unchanged (evidence
# usb32-closes-20261213/kernel-dwc2wrap/). Booted by tryboot and MEASURED 2026-12-14 (handoff).
#
# install   copies kernel_2712-dwc2wrap.img (1d30ad4a) to /boot/firmware, keeps config.txt as
#           config.txt.pre-dwc2wrap-default, and appends to config.txt:
#               [all]
#               kernel=kernel_2712-dwc2wrap.img
#               initramfs initramfs_2712 followkernel
#           (the explicit initramfs line: auto_initramfs would look for initramfs_2712-dwc2wrap).
#           Takes effect at the next boot; reboots nothing.
# rollback  restores config.txt from config.txt.pre-dwc2wrap-default and removes the image. Next boot
#           is the stock kernel_2712.img.
# An apt upgrade of linux-image-rpi-2712 replaces kernel_2712.img and /lib/modules but not this image:
# roll back before any kernel upgrade (the kernel is held at 6.18.34 on this unit).
set -eu
B=/boot/firmware
IMG=kernel_2712-dwc2wrap.img
SHA=1d30ad4a84b4e0d6f01d03b238e2eab618672aae29d34f4681e1a6a71ee8991a
KEEP=$B/config.txt.pre-dwc2wrap-default
BLOCK=$'\n[all]\nkernel=kernel_2712-dwc2wrap.img\ninitramfs initramfs_2712 followkernel\n'
here=$(cd "$(dirname "$0")" && pwd)
die() { echo "install-dwc2wrap-kernel: $*" >&2; exit 1; }
sha() { sha256sum "$1" | cut -d' ' -f1; }

status() {
  echo "running: $(uname -v)"
  [ -f "$B/$IMG" ] && echo "image: $(sha "$B/$IMG" | cut -c1-8)" || echo "image: absent"
  grep -q "^kernel=$IMG\$" "$B/config.txt" && echo "config.txt: boots $IMG" || echo "config.txt: stock kernel"
  [ -f "$KEEP" ] && echo "kept: $KEEP" || true
}

case "${1:-}" in
  status) status ;;
  install)
    [ "$(id -u)" = 0 ] || die "run as root"
    [ "$(uname -r)" = 6.18.34+rpt-rpi-2712 ] || die "running kernel is $(uname -r), not 6.18.34+rpt-rpi-2712"
    [ "$(sha "$here/$IMG")" = "$SHA" ] || die "$here/$IMG is not ${SHA:0:8}"
    grep -q "^kernel=" "$B/config.txt" && die "config.txt already names a kernel; refusing"
    [ ! -e "$KEEP" ] || die "$KEEP exists (installed already?)"
    [ ! -e "$B/tryboot.txt" ] || die "$B/tryboot.txt exists: run usb-aoip-tryboot remove first"
    cp -p "$B/config.txt" "$KEEP"
    install -m 0755 "$here/$IMG" "$B/$IMG"
    [ "$(sha "$B/$IMG")" = "$SHA" ] || { rm -f "$B/$IMG" "$KEEP"; die "copied image hash mismatch"; }
    T=$(mktemp); cp "$B/config.txt" "$T"; printf %s "$BLOCK" >> "$T"; install -m 0755 "$T" "$B/config.txt"; rm -f "$T"
    sync
    diff "$KEEP" "$B/config.txt" || true
    echo "installed: next boot is $IMG" ;;
  rollback)
    [ "$(id -u)" = 0 ] || die "run as root"
    [ -f "$KEEP" ] || die "nothing kept ($KEEP missing)"
    cp -p "$KEEP" "$B/config.txt"; rm -f "$KEEP" "$B/$IMG"; sync
    echo "rolled back: next boot is kernel_2712.img" ;;
  *) echo "usage: $0 install|rollback|status" >&2; exit 2 ;;
esac
