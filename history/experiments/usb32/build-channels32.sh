#!/bin/bash
# build-channels32.sh: build the 32-channel candidate modules (PROJECT_HANDOFF.md,
# FOUND 2026-12-11, "USB 32 x 32") on the Pi, as the normal user, without touching
# the kernel source tree or anything installed. Run from the directory holding this
# script and the five patches (staged as ~/usb-16x16-work/gadget-channels32/).
#
# Two builds in build/, from copies of the tree's sources, as build-rate-request.sh:
#   control/     the four installed patches (shared clock, channel names, rate
#                report, rate request): says whether this build reproduces the
#                installed pair (u_audio ed539ca8, usb_f_uac2 505c6ad0).
#   channels32/  the same plus uac2-channels32-6.18.34.patch: the channel mask
#                limit raised from 27 to 32 and channel names 17 to 32. u_audio is
#                not patched, so its module must come out as the control's. For
#                setup-usb-aoip-32 only, never installed.
#   highband/    channels32 plus uac2-high-bandwidth-6.18.34.patch: a high-speed
#                endpoint that needs more than 1024 bytes a microframe gets two or
#                three transactions (wMaxPacketSize bits 12:11), and u_audio sizes
#                its requests by them, so 32 channels fit at 88.2 / 96 kHz (1248
#                bytes as 2 x 624). A gadget that fits one transaction gets the
#                descriptor it had. Both modules change. Never installed. Since
#                2026-12-11 20:50 UTC that patch sizes each transaction in whole
#                frames (2 x 672).
#   highband624/ the same with the patch as it was before that (2 x 624:
#                uac2-high-bandwidth-624-6.18.34.patch), kept because 2 x 672
#                loses two microframes at each 7-frame packet at 48 kHz
#                (PROJECT_HANDOFF.md, MEASURED 2026-12-12 03:05 UTC).
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
out=channels32
patch32=uac2-channels32-6.18.34.patch
installed_patches="uac2-shared-clock-6.18.34.patch uac2-discrete-channel-names-6.18.34.patch uac2-rate-report-6.18.34.patch uac2-rate-request-6.18.34.patch"
tree=${KERNEL_TREE:-$HOME/src/linux-6.18.34}/drivers/usb/gadget/function
kdir=/lib/modules/$(uname -r)/build
expected_kernel_release=6.18.34+rpt-rpi-2712
installed_u_audio_sha256=ed539ca898298b3d90863db51808153f83a702f4f330d08bb12753ed7b9baf57
installed_f_uac2_sha256=505c6ad0bad44f92f5487988d2f192efd9bd7018b7fc60e45e86c90080e20fe2

[ "$(uname -r)" = "$expected_kernel_release" ] || { echo "kernel is $(uname -r), not $expected_kernel_release" >&2; exit 3; }
patch_hb=uac2-high-bandwidth-6.18.34.patch
patch_hb624=uac2-high-bandwidth-624-6.18.34.patch
for f in $installed_patches $patch32 $patch_hb $patch_hb624; do
  [ -r "$here/$f" ] || { echo "missing $here/$f" >&2; exit 2; }
done

sha() { sha256sum "$1" | awk '{print $1}'; }

prepare() {   # prepare DIR: copies of the tree's sources with the four installed patches
  local dir=$1 p
  rm -rf "$dir"; mkdir -p "$dir"
  cp "$tree/u_audio.c" "$tree/u_audio.h" "$tree/u_uac2.h" "$tree/uac_common.h" "$dir/"
  cp "$tree/f_uac2.c.before-shared-clock" "$dir/f_uac2.c"
  for p in $installed_patches; do patch -s -p5 -d "$dir" < "$here/$p"; done
  printf 'obj-m := u_audio.o usb_f_uac2.o\nusb_f_uac2-y := f_uac2.o\n' > "$dir/Kbuild"
}

report() {   # report DIR
  local dir=$1 m
  for m in u_audio usb_f_uac2; do
    printf '  %-12s sha256=%s vermagic=%s srcversion=%s\n' "$m" "$(sha "$dir/$m.ko")" \
      "$(/usr/sbin/modinfo -F vermagic "$dir/$m.ko" | awk '{print $1}')" "$(/usr/sbin/modinfo -F srcversion "$dir/$m.ko")"
  done
}

mkdir -p "$here/build"

echo "control build (the installed rate-request pair)"
prepare "$here/build/control"
make -s -C "$kdir" M="$here/build/control" modules >"$here/build/control.log" 2>&1 || { tail -20 "$here/build/control.log"; exit 4; }
report "$here/build/control"
if [ "$(sha "$here/build/control/u_audio.ko")" = "$installed_u_audio_sha256" ] &&
   [ "$(sha "$here/build/control/usb_f_uac2.ko")" = "$installed_f_uac2_sha256" ]; then
  echo "  control reproduces the installed pair"
else
  echo "  control differs from the installed pair (ed539ca8 / 505c6ad0)"
fi

echo "$out build ($patch32)"
prepare "$here/build/$out"
patch -s -p5 -d "$here/build/$out" < "$here/$patch32"
make -s -C "$kdir" M="$here/build/$out" modules >"$here/build/$out.log" 2>&1 || { tail -20 "$here/build/$out.log"; exit 5; }
if grep -E 'warning|error' "$here/build/$out.log"; then echo "the build has warnings; see build/$out.log" >&2; exit 6; fi
report "$here/build/$out"
if [ "$(sha "$here/build/$out/u_audio.ko")" = "$(sha "$here/build/control/u_audio.ko")" ]; then
  echo "  u_audio is the control's"
else
  echo "  u_audio differs from the control's"
fi
echo "  usb_f_uac2 needs: $(/usr/sbin/modinfo -F depends "$here/build/$out/usb_f_uac2.ko")"

echo "highband build ($patch32 + $patch_hb)"
prepare "$here/build/highband"
patch -s -p5 -d "$here/build/highband" < "$here/$patch32"
patch -s -p5 -d "$here/build/highband" < "$here/$patch_hb"
make -s -C "$kdir" M="$here/build/highband" modules >"$here/build/highband.log" 2>&1 || { tail -20 "$here/build/highband.log"; exit 5; }
if grep -E 'warning|error' "$here/build/highband.log"; then echo "the build has warnings; see build/highband.log" >&2; exit 6; fi
report "$here/build/highband"

echo "highband624 build ($patch32 + $patch_hb624)"
prepare "$here/build/highband624"
patch -s -p5 -d "$here/build/highband624" < "$here/$patch32"
patch -s -p5 -d "$here/build/highband624" < "$here/$patch_hb624"
make -s -C "$kdir" M="$here/build/highband624" modules >"$here/build/highband624.log" 2>&1 || { tail -20 "$here/build/highband624.log"; exit 5; }
if grep -E 'warning|error' "$here/build/highband624.log"; then echo "the build has warnings; see build/highband624.log" >&2; exit 6; fi
report "$here/build/highband624"
