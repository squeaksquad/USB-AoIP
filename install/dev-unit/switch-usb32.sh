#!/bin/bash
# switch-usb32.sh [--no-reboot] (2026-12-14): the development unit's USB 32 x 32 switch in one root run,
# in install/dev-unit/USB32.md's order, from the staged directories under ~/usb-16x16-work:
#   1. dwc2wrap/install-dwc2wrap-kernel.sh install      (next boot: the dwc2 frame-wrap kernel)
#   2. owner-usb32-bundle/usb-aoip-owner-usb32/install-owner-usb32.sh install   (no restart)
#   3. gadget-usb32/install-usb32-gadget.sh install     (stops/starts the owner around the module swap,
#                                                        checks the 32-wide gadget, reverts itself on failure)
#   4. access-1.17/usb-aoip-access/install-access.sh install   (web and applier 1.17.0)
# If 2 or 3 fails, the steps before it are rolled back (owner, kernel) and nothing reboots.
# A failure in 4 leaves 1-3 in place (the 1.16 page works at 32 with 16-entry maps) and does not reboot.
# Then, unless --no-reboot, reboots so the kernel takes effect and the switch is seen to survive a boot.
set -u
W=/home/bdimaio/usb-16x16-work
log() { echo "switch-usb32: $*"; }
[ "$(id -u)" = 0 ] || { log "run as root"; exit 1; }

log "1/4 kernel"
bash "$W/dwc2wrap/install-dwc2wrap-kernel.sh" install || { log "kernel step failed; nothing else done"; exit 1; }

log "2/4 owner"
if ! (cd "$W/owner-usb32-bundle/usb-aoip-owner-usb32" && ./install-owner-usb32.sh install); then
  log "owner step failed; rolling back the kernel step"
  bash "$W/dwc2wrap/install-dwc2wrap-kernel.sh" rollback; exit 1
fi

log "3/4 gadget"
if ! (cd "$W/gadget-usb32" && ./install-usb32-gadget.sh install); then
  log "gadget step failed (the gadget installer restores the 16-channel set itself); rolling back owner and kernel"
  sed -i 's/^USB_CHANNELS=32$/USB_CHANNELS=16/' /etc/usb16x16/dante/transport.conf
  (cd "$W/owner-usb32-bundle/usb-aoip-owner-usb32" && ./install-owner-usb32.sh rollback)
  bash "$W/dwc2wrap/install-dwc2wrap-kernel.sh" rollback; exit 1
fi

log "4/4 access bundle"
if ! (cd "$W/access-1.17/usb-aoip-access" && ./install-access.sh install); then
  log "access step failed; kernel, owner and gadget stay; not rebooting"; exit 1
fi

log "all four installed"
[ "${1:-}" = --no-reboot ] && exit 0
log "rebooting into the dwc2wrap kernel"
sync; systemctl reboot
