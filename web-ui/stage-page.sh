#!/bin/zsh
# Copy the page to the directory the Pi's web service serves
# (~/usb-16x16-work/web-ui/), with the three compiler modules as copies in its
# compiler/ (they are symlinks here). Unprivileged; run from the Mac.
#
# The installed web service serves that directory (its unit's --static), so a
# copy changes the live page at once, outside the access bundle's pins
# (install/dev-unit/install-access.sh installs the page there too; its status
# then reports the files as changed). For trying a page by hand; --check first.
# (Until 2026-12-14 it refused to copy unless web 1.6.x was installed.)
#
#   work/web-ui/stage-page.sh            copy, then print each file's hash on the Pi
#   work/web-ui/stage-page.sh --check    print what differs, copy nothing
set -euo pipefail
here=${0:A:h}
compiler=${here:h}/dsp-compiler
# The Pi over Wi-Fi; USB16X16_PI=user@host reaches another unit or SD card, and
# USB16X16_PI_KEYALIAS the name its SSH host key is recorded under.
pi=${USB16X16_PI:-bdimaio@192.168.1.201}
key=(-o "HostKeyAlias=${USB16X16_PI_KEYALIAS:-audio-dev.local}")
target=usb-16x16-work/web-ui

page=($here/index.html $here/style.css $here/*.mjs(N))
page=(${page:#*.test.mjs})
compiler_files=($compiler/compile.mjs $compiler/bridge-artifact.mjs $compiler/coefficients.mjs)
if [[ "${1:-}" == --check ]]; then
  for f in $page; do
    local_hash=$(shasum -a 256 $f | cut -c1-8); remote=$(ssh $key "$pi" "sha256sum ~/$target/${f:t} 2>/dev/null | cut -c1-8")
    [[ $local_hash == $remote ]] || print -r -- "differs: ${f:t} (here $local_hash, Pi ${remote:-absent})"
  done
  for f in $compiler_files; do
    local_hash=$(shasum -a 256 $f | cut -c1-8); remote=$(ssh $key "$pi" "sha256sum ~/$target/compiler/${f:t} 2>/dev/null | cut -c1-8")
    [[ $local_hash == $remote ]] || print -r -- "differs: compiler/${f:t} (here $local_hash, Pi ${remote:-absent})"
  done
  exit 0
fi
scp -q $key $page "$pi:$target/"
scp -q $key $compiler_files "$pi:$target/compiler/"
ssh $key "$pi" "cd ~/$target && sha256sum index.html app.mjs backend.mjs compiler/*.mjs | cut -c1-8,65-"
