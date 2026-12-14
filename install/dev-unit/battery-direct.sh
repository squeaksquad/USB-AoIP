#!/bin/bash
# battery-direct.sh direct|restore (2026-12-14): the battery's direct form of the endpoint, as the
# 2026-12-11 batteries did by hand. direct: keeps owner.conf as owner.conf.battery-keep, writes
# METERS=1 and owner.conf's RATE= line (if any) alone, restarts usb16x16-dante. restore: puts owner.conf.battery-keep back and restarts.
set -eu
C=/etc/usb16x16/dante/owner.conf; K=$C.battery-keep
[ "$(id -u)" = 0 ] || { echo "run as root"; exit 1; }
case "${1:-}" in
  direct)  [ ! -e "$K" ] || { echo "$K exists; restore first"; exit 1; }
           cp -p "$C" "$K"; { printf 'METERS=1\n'; grep '^RATE=' "$K" || true; } > "$C"; systemctl restart usb16x16-dante ;;
  restore) [ -e "$K" ] || { echo "nothing kept"; exit 1; }
           cp -p "$K" "$C"; rm -f "$K"; systemctl restart usb16x16-dante ;;
  *) echo "usage: $0 direct|restore"; exit 2 ;;
esac
grep -v '^#' "$C"; echo "battery-direct: $1 done"
