#!/bin/bash
# What can be checked of the installer's kernel part (USB_CHANNELS=32) without a Pi and
# without root:
#   1. kernel-boot install, against a stand-in /boot/firmware under --root: the image is
#      copied and checked, config.txt is kept and gets exactly the three lines, a second
#      run changes nothing; rollback puts config.txt back byte for byte and removes the
#      image and the kept copy;
#   2. what it refuses, changing nothing: another KERNEL_PIN, a config.txt that already
#      chooses a kernel or was changed after the lines went in, no initramfs_2712, no
#      built image or another one, the test hash without --root;
#   3. build-kernel's refusals before any build: another KERNEL_PIN, a patch that is not
#      the pinned one, a source package file that is not the pinned one (fetched from a
#      stand-in archive, file://), and its short cut when the image is built already.
# The build itself (1-2 h, Raspberry Pi's toolchain) is owed on hardware
# (docs/install/TO-VERIFY.md).
# Run: bash install/test-kernel.sh
set -uo pipefail
repo=$(cd "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/usb-aoip-kernel.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
fail=0
ok()  { echo "ok   $*"; }
bad() { echo "FAIL $*"; fail=1; }
sha() { if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -c1-64; else shasum -a 256 "$1" | cut -c1-64; fi; }
inst=$repo/install/install.sh
conf32=$repo/install/test/development-unit-32.conf
block=$'\n[all]\nkernel=kernel_2712-dwc2wrap.img\ninitramfs initramfs_2712 followkernel\n'

# --- a stand-in boot partition and a stand-in built image
unit() {   # unit DIR: a fresh stand-in root
  rm -rf "$1"; mkdir -p "$1/boot/firmware"
  printf '# the stock config.txt\nauto_initramfs=1\n\n[all]\ndtoverlay=dwc2,dr_mode=peripheral\n' > "$1/boot/firmware/config.txt"
  printf 'initramfs\n' > "$1/boot/firmware/initramfs_2712"
  printf 'stock kernel\n' > "$1/boot/firmware/kernel_2712.img"
}
mkdir -p "$tmp/build/kernel/out"
printf 'patched kernel stand-in\n' > "$tmp/build/kernel/out/kernel_2712-dwc2wrap.img"
img_sha=$(sha "$tmp/build/kernel/out/kernel_2712-dwc2wrap.img")
kb() {   # kb ROOT ARGS...: kernel-boot against ROOT with the stand-in image
  USB_AOIP_TEST_KERNEL_IMAGE_SHA256=$img_sha "$inst" kernel-boot "${@:2}" --root "$1" --config "$conf32" --build-dir "$tmp/build"
}
snapshot() { ( cd "$1" && find . -type f | LC_ALL=C sort | while read -r f; do echo "$(sha "$f") $f"; done ); }

# --- 1. install and rollback
before=$fail
r=$tmp/root; unit "$r"; cp "$r/boot/firmware/config.txt" "$tmp/config.orig"
kb "$r" install > "$tmp/out" 2>&1 || bad "kernel-boot install failed: $(cat "$tmp/out")"
b=$r/boot/firmware
[ "$(sha "$b/kernel_2712-dwc2wrap.img")" = "$img_sha" ] || bad "install: the image was not copied"
cmp -s "$b/config.txt.usb-aoip-before-kernel" "$tmp/config.orig" || bad "install: config.txt was not kept as config.txt.usb-aoip-before-kernel"
{ cat "$tmp/config.orig"; printf %s "$block"; } | cmp -s - "$b/config.txt" || bad "install: config.txt is not the old one plus the three lines"
[ "$(tail -3 "$b/config.txt" | tr '\n' '|')" = "[all]|kernel=kernel_2712-dwc2wrap.img|initramfs initramfs_2712 followkernel|" ] || bad "install: the last three lines are not the stanza"
grep -q tryboot "$b/config.txt" && bad "install: config.txt names tryboot"
[ ! -e "$b/tryboot.txt" ] || bad "install: a tryboot.txt was written"
grep -q '^\[tryboot\]' "$b/config.txt" && bad "install: a [tryboot] section"
[ "$(cd "$b" && ls | LC_ALL=C sort | tr '\n' ' ')" = "config.txt config.txt.usb-aoip-before-kernel initramfs_2712 kernel_2712-dwc2wrap.img kernel_2712.img " ] ||
  bad "install: other files in the boot partition: $(ls "$b" | tr '\n' ' ')"
snapshot "$r" > "$tmp/s1"
kb "$r" install > "$tmp/out" 2>&1 || bad "a second install failed: $(cat "$tmp/out")"
grep -q 'default boot already' "$tmp/out" || bad "a second install does not say it is done already"
snapshot "$r" | cmp -s - "$tmp/s1" || bad "a second install changed something"
"$inst" kernel-boot status --root "$r" | grep -q 'image .*, config.txt boots it, not running it' || bad "status: $("$inst" kernel-boot status --root "$r")"
kb "$r" rollback > "$tmp/out" 2>&1 || bad "rollback failed: $(cat "$tmp/out")"
cmp -s "$b/config.txt" "$tmp/config.orig" || bad "rollback: config.txt is not the original byte for byte"
[ ! -e "$b/kernel_2712-dwc2wrap.img" ] && [ ! -e "$b/config.txt.usb-aoip-before-kernel" ] || bad "rollback: the image or the kept copy is left"
[ -f "$b/kernel_2712.img" ] && [ -f "$b/initramfs_2712" ] || bad "rollback: took the stock kernel or initramfs"
kb "$r" rollback > "$tmp/out" 2>&1 || bad "a second rollback failed: $(cat "$tmp/out")"
cmp -s "$b/config.txt" "$tmp/config.orig" || bad "a second rollback changed config.txt"
"$inst" kernel-boot status --root "$r" | grep -q 'no image, config.txt boots the stock kernel' || bad "status after rollback: $("$inst" kernel-boot status --root "$r")"
[ $fail = $before ] && ok "kernel-boot: install copies the image and appends exactly [all] / kernel= / initramfs (no tryboot), keeps config.txt, does nothing the second time; rollback restores config.txt byte for byte"

# --- 2. refusals, nothing changed
before=$fail
refused() {   # refused LABEL ROOT ARGS...: kernel-boot ARGS refuses and ROOT is as it was
  local label=$1 root=$2; shift 2
  local s0; s0=$(snapshot "$root")
  if "$@" > "$tmp/out" 2>&1; then bad "$label: accepted"; fi
  grep -q 'REFUSED' "$tmp/out" || bad "$label: no refusal message: $(head -2 "$tmp/out")"
  [ "$(snapshot "$root")" = "$s0" ] || bad "$label: something changed"
}
r=$tmp/r2
unit "$r"; sed 's/^KERNEL_PIN=.*/KERNEL_PIN=6.18.40+rpt-rpi-2712/' "$conf32" > "$tmp/pin.conf"
refused "another KERNEL_PIN" "$r" env USB_AOIP_TEST_KERNEL_IMAGE_SHA256="$img_sha" "$inst" kernel-boot install --root "$r" --config "$tmp/pin.conf" --build-dir "$tmp/build"
grep -q 'pinned for 6.18.34+rpt-rpi-2712 only' "$tmp/out" || bad "another KERNEL_PIN: the refusal does not say why"
unit "$r"; printf '[pi5]\nkernel=kernel_custom.img\n' >> "$r/boot/firmware/config.txt"
refused "config.txt already names a kernel" "$r" kb "$r" install
unit "$r"; rm "$r/boot/firmware/initramfs_2712"
refused "no initramfs_2712" "$r" kb "$r" install
unit "$r"
refused "no built image" "$r" env USB_AOIP_TEST_KERNEL_IMAGE_SHA256="$img_sha" "$inst" kernel-boot install --root "$r" --config "$conf32" --build-dir "$tmp/none"
grep -q 'run install/install.sh build-kernel first' "$tmp/out" || bad "no built image: the refusal does not say what to do"
refused "another built image" "$r" env USB_AOIP_TEST_KERNEL_IMAGE_SHA256="$(printf x | { sha256sum 2>/dev/null || shasum -a 256; } | cut -c1-64)" "$inst" kernel-boot install --root "$r" --config "$conf32" --build-dir "$tmp/build"
refused "the real pin against the stand-in image" "$r" "$inst" kernel-boot install --root "$r" --config "$conf32" --build-dir "$tmp/build"
USB_AOIP_TEST_KERNEL_IMAGE_SHA256=$img_sha "$inst" kernel-boot status > "$tmp/out" 2>&1 && bad "the test hash was taken without --root"
grep -q 'only with --root' "$tmp/out" || bad "the test hash without --root: no refusal"
# After an install: config.txt changed by hand, so neither a second install nor a rollback acts.
unit "$r"; kb "$r" install >/dev/null 2>&1 || bad "install (for the changed-config case) failed"
echo 'dtparam=audio=on' >> "$r/boot/firmware/config.txt"
refused "install over a config.txt changed since" "$r" kb "$r" install
refused "rollback of a config.txt changed since" "$r" kb "$r" rollback
[ -f "$r/boot/firmware/kernel_2712-dwc2wrap.img" ] || bad "rollback of a changed config.txt removed the image config.txt still boots"
# config.txt boots the image but the kept copy is gone.
unit "$r"; kb "$r" install >/dev/null 2>&1; rm "$r/boot/firmware/config.txt.usb-aoip-before-kernel"
refused "rollback with no kept config.txt" "$r" kb "$r" rollback
[ $fail = $before ] && ok "kernel-boot refuses, changing nothing: another KERNEL_PIN, a kernel= already, no initramfs_2712, no or another image, the test hash without --root, config.txt changed after install (install and rollback; the image stays), no kept copy"

# --- 3. build-kernel, up to the build
before=$fail
build_kernel() { "$1/install/install.sh" build-kernel --config "$2" --build-dir "$3"; }
"$inst" build-kernel --config "$tmp/pin.conf" --build-dir "$tmp/bk" > "$tmp/out" 2>&1 && bad "build-kernel: another KERNEL_PIN accepted"
grep -q 'pinned for 6.18.34+rpt-rpi-2712 only' "$tmp/out" || bad "build-kernel: another KERNEL_PIN: no refusal: $(head -2 "$tmp/out")"
[ ! -e "$tmp/bk" ] || bad "build-kernel: another KERNEL_PIN made the build directory"
# A copy of what the kernel part reads: install/, kernel/ and every pinned file.
c=$tmp/repo
mkdir -p "$c"; cp -R "$repo/install" "$repo/kernel" "$c/"
while read -r _ path; do [ -n "$path" ] && mkdir -p "$c/$(dirname "$path")" && cp "$repo/$path" "$c/$path"; done < "$repo/install/pins.sha256"
echo '# changed' >> "$c/kernel/dwc2-isoc-frame-wrap-6.18.34.patch"
build_kernel "$c" "$conf32" "$tmp/bk" > "$tmp/out" 2>&1 && bad "build-kernel: a changed dwc2 patch accepted"
grep -q 'dwc2-isoc-frame-wrap-6.18.34.patch is not the pinned file' "$tmp/out" || bad "build-kernel: a changed dwc2 patch: no refusal: $(head -2 "$tmp/out")"
cp "$repo/kernel/dwc2-isoc-frame-wrap-6.18.34.patch" "$c/kernel/"
# A stand-in archive: the .dsc is not the pinned one.
mkdir -p "$tmp/archive"
for f in linux_6.18.34-1+rpt1.dsc linux_6.18.34.orig.tar.xz linux_6.18.34-1+rpt1.debian.tar.xz; do echo "stand-in $f" > "$tmp/archive/$f"; done
sed -i.bak "s|^kernel_source_url .*|kernel_source_url           file://$tmp/archive|" "$c/install/sources.pins"
build_kernel "$c" "$conf32" "$tmp/bk" > "$tmp/out" 2>&1 && bad "build-kernel: a source package file that is not the pinned one accepted"
grep -q 'linux_6.18.34-1+rpt1.dsc is not the pinned file' "$tmp/out" || bad "build-kernel: a wrong .dsc: no refusal: $(head -3 "$tmp/out")"
[ -z "$(ls "$tmp/bk/kernel/src" 2>/dev/null)" ] || bad "build-kernel: a wrong file was left in the source directory: $(ls "$tmp/bk/kernel/src")"
# Pinned to the stand-ins, the three pass and the build stops at what it needs next (on a Mac, the toolchain).
for k in dsc orig debian; do
  f=$(sed -n "s/^kernel_$k[[:space:]]\{1,\}//p" "$c/install/sources.pins")
  sed -i.bak "s|^kernel_${k}_sha256 .*|kernel_${k}_sha256 $(sha "$tmp/archive/$f")|" "$c/install/sources.pins"
done
build_kernel "$c" "$conf32" "$tmp/bk" > "$tmp/out" 2>&1 && bad "build-kernel built on this machine with stand-in sources"
[ "$(ls "$tmp/bk/kernel/src" | LC_ALL=C sort | tr '\n' ' ')" = "linux_6.18.34-1+rpt1.debian.tar.xz linux_6.18.34-1+rpt1.dsc linux_6.18.34.orig.tar.xz " ] ||
  bad "build-kernel: the three pinned files were not fetched: $(ls "$tmp/bk/kernel/src" | tr '\n' ' ')"
grep -qE 'the kernel build needs:|/boot/config-6.18.34\+rpt-rpi-2712' "$tmp/out" || bad "build-kernel: did not stop at the toolchain or the config: $(head -3 "$tmp/out")"
# A file corrupted after the fetch is fetched again, and refused when the archive's is wrong too.
echo corrupted > "$tmp/bk/kernel/src/linux_6.18.34.orig.tar.xz"; echo 'another' > "$tmp/archive/linux_6.18.34.orig.tar.xz"
build_kernel "$c" "$conf32" "$tmp/bk" > "$tmp/out" 2>&1
grep -q 'linux_6.18.34.orig.tar.xz is not the pinned file' "$tmp/out" || bad "build-kernel: a corrupted cached file was taken: $(head -3 "$tmp/out")"
# Built already: nothing fetched or built.
mkdir -p "$tmp/bk2/kernel/out"; cp "$tmp/build/kernel/out/kernel_2712-dwc2wrap.img" "$tmp/bk2/kernel/out/"
sed -i.bak "s|^kernel_image_sha256 .*|kernel_image_sha256         $img_sha|" "$c/install/sources.pins"
build_kernel "$c" "$conf32" "$tmp/bk2" > "$tmp/out" 2>&1 || bad "build-kernel with the image built already failed: $(head -2 "$tmp/out")"
grep -q 'built already' "$tmp/out" && [ ! -e "$tmp/bk2/kernel/src" ] || bad "build-kernel with the image built already did more: $(head -2 "$tmp/out")"
[ $fail = $before ] && ok "build-kernel refuses another KERNEL_PIN, a changed patch and a source file that is not pinned (removing it), fetches the three pinned files, and does nothing when the image is built"

[ $fail = 0 ] && echo "test-kernel: all passed" || echo "test-kernel: FAILED"
exit $fail
