#!/bin/bash
# build-usb32.sh: build the 32 x 32 module pair on the Pi, as the normal user,
# at nice 19 and one job, without touching the kernel source tree or anything
# installed. Run from the directory holding this script and the seven patches
# (staged as ~/usb-16x16-work/gadget-usb32/; install/dev-unit/USB32.md).
#
# The pair is the "highband624" build of history/experiments/usb32/build-channels32.sh
# with uac2-in-close20-6.18.34.patch on its u_audio.c (PROJECT_HANDOFF.md, MEASURED
# 2026-12-14: 160 opens at four rates, no playback fault after a slow Mac close): the four installed patches (shared clock,
# channel names, rate report, rate request), then
#   uac2-channels32-6.18.34.patch           mask limit 27 -> 32, channel names 17-32
#   uac2-high-bandwidth-624-6.18.34.patch   two transactions of 624 bytes a microframe
#                                           when one 1024-byte packet is too small
#   uac2-in-close20-6.18.34.patch          a playback request canceled by free_ep()
#                                           (-ECONNRESET) consumes no PCM, nor does an
#                                           -ENODATA 20 ms or more after the last good
#                                           IN transfer (the delayed-close expiry burst);
#                                           u_audio only
# Two builds in build/, from copies of the tree's sources, as build-channels32.sh:
#   control/  the four installed patches: must reproduce the installed pair
#             (u_audio ed539ca8, usb_f_uac2 505c6ad0) or nothing else is built
#   usb32/    the candidate: must come out as usb_f_uac2 9e62451d and u_audio
#             562792bd, the pair install/dev-unit/install-usb32-gadget.sh pins
# Every patch, the tree's pristine files and each patched source are checked
# against pinned hashes first, and the patches apply with no fuzz (-F0), so a
# refusal says which input moved. Exit codes: 2 missing file or a pin mismatch
# on a patch, 3 wrong kernel, 4 the tree or a patched source is not the pinned
# one, 5 a build failed or warned, 6 control did not reproduce the installed
# pair, 7 the candidate is not the pinned pair.
#
# Written on the Mac on 2026-12-13 and NOT RUN: the source chain (pristine ->
# 6c68dc36 / 15202d6f -> 7120b26e -> 44d1ed70 / 45e85260) was reproduced there
# from the Linux v6.18.34 files that kernel/dkms/upstream.sha256 pins, with
# patch -F0; the module hashes are the ones the Pi built on 2026-12-12 / 13.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
tree=${KERNEL_TREE:-$HOME/src/linux-6.18.34}/drivers/usb/gadget/function
kdir=/lib/modules/$(uname -r)/build
expected_kernel_release=6.18.34+rpt-rpi-2712

# Patches, in the order they apply.
installed_patches="uac2-shared-clock-6.18.34.patch uac2-discrete-channel-names-6.18.34.patch uac2-rate-report-6.18.34.patch uac2-rate-request-6.18.34.patch"
usb32_patches="uac2-channels32-6.18.34.patch uac2-high-bandwidth-624-6.18.34.patch uac2-in-close20-6.18.34.patch"
patch_pins="273d878e7534e323917437e2417adbfe1bda4f3cc20778a1f9b86139f89442df  uac2-shared-clock-6.18.34.patch
696dc9129766b4d23e569617936f9e3bdffce71c77e307d78dad1713009c22f3  uac2-discrete-channel-names-6.18.34.patch
5c5eb32454dffaf62d78ca742a97c7a5ceb19df53d9d9358a6a042e56edbbef7  uac2-rate-report-6.18.34.patch
45beecea2c6c67d2bf371bd3168a0b8b7af20cbbcc348729d88e6c51039c35ec  uac2-rate-request-6.18.34.patch
9ca04ab3d572842ce02153e89ecf2bb0c57cf3625b40c40c8e10ba7a46294c8b  uac2-channels32-6.18.34.patch
7d6fd738776af201b4846f5f571b2ceb4cd28d8f5e407291d55f4e61e8225b87  uac2-high-bandwidth-624-6.18.34.patch
88c0d3a0cb536d2a57df6f00cd3c4932ceb6a7480a4dcac9059bf8172cdffbde  uac2-in-close20-6.18.34.patch"
# The tree's pristine files: Linux v6.18.34's (kernel/dkms/upstream.sha256).
# f_uac2.c is the tree's f_uac2.c.before-shared-clock, as every build script takes it.
tree_pins="b1702f01285043e22e1c8d7fb1fb9f40d64862ae818437b7dbf83a2fb70ef4cc  f_uac2.c.before-shared-clock
ab0e4719700344d9a81dfcc161d4b9213881b0ac840f64ccf4bfd4724276f146  u_audio.c
a40d04b8e8d9573303af8d1b0dbbb13c141f15b0b64bfd3666273cbd60293c11  u_audio.h
8e7b3513325ffc9f20d83d92a8a151bc06e220ec5d6cfeebea2f8e478806b7d9  u_uac2.h
0d268a8c31c61302bfdf2a9708b657a097371d22c0ec3aad3d2fc03f6bf2fab4  uac_common.h"
# The patched sources.
control_u_audio_c=6c68dc36d54169ae7f117c5064c019307020ef41e500795274a71c9663261384
control_f_uac2_c=15202d6f2e308e7f2770c3f0231cf447312459d374dd0c181da8fde4e0d06bca
usb32_u_audio_c=c3001aa61c4dff93628d78f0e7c427abbb22044945a3a3ebf175419e8ab77324
usb32_f_uac2_c=45e85260d00892c8fee54b39370546938fffb5ac41068d83e7f89eb78eef1686
# The modules.
installed_u_audio_sha256=ed539ca898298b3d90863db51808153f83a702f4f330d08bb12753ed7b9baf57
installed_f_uac2_sha256=505c6ad0bad44f92f5487988d2f192efd9bd7018b7fc60e45e86c90080e20fe2
usb32_u_audio_sha256=562792bd26f9952c0e090778042366f78677ebc1c1357bf28706790f5a4f63da
usb32_f_uac2_sha256=9e62451d873b6102dbecbe3221fafbd39d313a2c13d79f772a5d9d32a9b2bd4f
usb32_srcversions=BB768ABE7F31FED94A4600B/13D601B32A9DDD7D20A3C8B

die() { echo "build-usb32: $2" >&2; exit "$1"; }
sha() { sha256sum "$1" | awk '{print $1}'; }

[ "$(id -u)" -ne 0 ] || die 2 "run as the normal user, not root"
[ "$(uname -r)" = "$expected_kernel_release" ] || die 3 "kernel is $(uname -r), not $expected_kernel_release"
echo "$patch_pins" | while read -r want f; do
  [ -r "$here/$f" ] || die 2 "missing $here/$f"
  [ "$(sha "$here/$f")" = "$want" ] || die 2 "$f is not the pinned ${want:0:8}"
done
echo "$tree_pins" | while read -r want f; do
  [ -r "$tree/$f" ] || die 4 "missing $tree/$f (KERNEL_TREE)"
  [ "$(sha "$tree/$f")" = "$want" ] || die 4 "$tree/$f is not Linux 6.18.34's ${want:0:8}"
done

prepare() {   # prepare DIR PATCH...: copies of the tree's sources with the patches, no fuzz
  local dir=$1 p; shift
  rm -rf "$dir"; mkdir -p "$dir"
  cp "$tree/u_audio.c" "$tree/u_audio.h" "$tree/u_uac2.h" "$tree/uac_common.h" "$dir/"
  cp "$tree/f_uac2.c.before-shared-clock" "$dir/f_uac2.c"
  for p in "$@"; do patch -s -F0 -p5 -d "$dir" < "$here/$p" || die 4 "$p does not apply exactly in $dir"; done
  printf 'obj-m := u_audio.o usb_f_uac2.o\nusb_f_uac2-y := f_uac2.o\n' > "$dir/Kbuild"
}
check_sources() {   # check_sources DIR U_AUDIO_C F_UAC2_C
  [ "$(sha "$1/u_audio.c")" = "$2" ] || die 4 "$1/u_audio.c is $(sha "$1/u_audio.c" | cut -c1-8), not the pinned ${2:0:8}"
  [ "$(sha "$1/f_uac2.c")" = "$3" ] || die 4 "$1/f_uac2.c is $(sha "$1/f_uac2.c" | cut -c1-8), not the pinned ${3:0:8}"
}
build() {   # build DIR
  nice -n 19 make -s -j1 -C "$kdir" M="$1" modules >"$1.log" 2>&1 || { tail -20 "$1.log"; die 5 "the build in $1 failed; see $1.log"; }
  if grep -E 'warning|error' "$1.log"; then die 5 "the build in $1 has warnings; see $1.log"; fi
}
report() {   # report DIR
  local m
  for m in u_audio usb_f_uac2; do
    printf '  %-12s sha256=%s vermagic=%s srcversion=%s\n' "$m" "$(sha "$1/$m.ko")" \
      "$(/usr/sbin/modinfo -F vermagic "$1/$m.ko" | awk '{print $1}')" "$(/usr/sbin/modinfo -F srcversion "$1/$m.ko")"
  done
}

mkdir -p "$here/build"
rm -rf "$here/build/usb32" "$here/build/usb32.log" "$here/build/usb32.unpinned"

echo "control build (the installed pair)"
# shellcheck disable=SC2086
prepare "$here/build/control" $installed_patches
check_sources "$here/build/control" "$control_u_audio_c" "$control_f_uac2_c"
build "$here/build/control"
report "$here/build/control"
[ "$(sha "$here/build/control/u_audio.ko")" = "$installed_u_audio_sha256" ] &&
  [ "$(sha "$here/build/control/usb_f_uac2.ko")" = "$installed_f_uac2_sha256" ] ||
  die 6 "control differs from the installed pair (ed539ca8 / 505c6ad0): this tree or toolchain does not reproduce it, so the candidate's hashes would mean nothing"
echo "  control reproduces the installed pair"

echo "usb32 build ($usb32_patches)"
# shellcheck disable=SC2086
prepare "$here/build/usb32" $installed_patches $usb32_patches
check_sources "$here/build/usb32" "$usb32_u_audio_c" "$usb32_f_uac2_c"
build "$here/build/usb32"
report "$here/build/usb32"
got="$(sha "$here/build/usb32/u_audio.ko")/$(sha "$here/build/usb32/usb_f_uac2.ko")"
if [ "$got" != "$usb32_u_audio_sha256/$usb32_f_uac2_sha256" ]; then
  mv "$here/build/usb32" "$here/build/usb32.unpinned"
  die 7 "the candidate is $got, not the pinned 562792bd / 9e62451d; moved to build/usb32.unpinned so no installer takes it"
fi
srcv="$(/usr/sbin/modinfo -F srcversion "$here/build/usb32/u_audio.ko")/$(/usr/sbin/modinfo -F srcversion "$here/build/usb32/usb_f_uac2.ko")"
[ "$srcv" = "$usb32_srcversions" ] || die 7 "srcversions are $srcv, not $usb32_srcversions"
echo "  usb32 is the pinned pair: u_audio 562792bd, usb_f_uac2 9e62451d ($srcv)"
echo "  usb_f_uac2 needs: $(/usr/sbin/modinfo -F depends "$here/build/usb32/usb_f_uac2.ko")"
