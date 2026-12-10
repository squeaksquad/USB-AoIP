#!/bin/bash
# install-owner-sources.sh install|rollback|status
#
# For the development unit (the author's Pi, built by the old installer chain):
# put the Phase A Control Room sources owner and offline runner in place of the
# two the unit runs, and nothing else. In the manner of install-owner-monitor.sh:
# every file is checked against a pinned hash and every installed one against the
# hash it is expected to replace; usb16x16-dante.service is stopped for the swap;
# what is replaced is kept beside it as *.pre-sources; `rollback` puts it back.
#
# What it replaces:
#   /usr/local/libexec/usb16x16-dante/usb16x16-dante-owner   bb3cd6ca (accepted
#                                    point of record since 2026-11-24, installed
#                                    by install-owner-idlephase.sh) -> OWNER_NEW,
#                                    built from dante/owner/main.cpp at this
#                                    bundle's source list
#   /usr/local/libexec/usb16x16-dsp-offline                  46f36659 (installed
#                                    by install-owner-monitor.sh) -> RUNNER_NEW,
#                                    built from dsp-core at the same list
# What it requires and leaves alone: the start wrapper 203c6fa5 (installed by
# install-owner-idlephase.sh; the new owner's options all have defaults, so the
# wrapper passes none), transport.conf, owner.conf, the plugin, Statime, the
# units, the page.
#
# The two new hashes are known only once the operator has built the binaries on
# the unit (build-owner-sources.sh prints them). Until both are pinned below,
# `install` refuses: an install is always of a binary whose hash is on the record.
#
# Rollback:
#   This rollback refuses while a preset with a `monitor 2` section is the
#   running one (bb3cd6ca cannot load it): switch to Direct on the page, or
#   re-apply the preset after rolling back the page bundle (the old page
#   compiles it without `monitor 2`).
#
#   sudo ./install-owner-sources.sh install
#   sudo ./install-owner-sources.sh rollback
#        ./install-owner-sources.sh status       read-only
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
root=${USB_AOIP_TEST_ROOT:-}            # tests only: a directory standing in for /
systemctl=${USB_AOIP_TEST_SYSTEMCTL:-systemctl}
journalctl=${USB_AOIP_TEST_JOURNALCTL:-journalctl}
settle=${USB_AOIP_TEST_SETTLE:-12}
suffix=.pre-sources
unit=usb16x16-dante.service
libexec=$root/usr/local/libexec/usb16x16-dante
owner_path=$libexec/usb16x16-dante-owner
runner_path=$root/usr/local/libexec/usb16x16-dsp-offline
start_path=$libexec/usb16x16-dante-start
owner_conf=$root/etc/usb16x16/dante/owner.conf
# The hash of owner-sources.sha256, the list of everything the binaries are built from.
# stage-owner-sources.sh writes it in and checks the list against the repository's.
manifest_sha256=@MANIFEST@

# The new binaries, built on the unit by build-owner-sources.sh from this list. Empty, and
# install refused, until a build on the unit has given the hashes.
OWNER_NEW=5f85ffc1f1280bfccc093d52bfe907bb44b250ef16908bc902a5fe2ac38ae797
RUNNER_NEW=fe0704d74b0667ca165038dade8bb160e4f90e028357216d41f890fd9cbab2db
# What they replace (bb3cd6ca from install-owner-idlephase.sh, 46f36659 from
# install-owner-monitor.sh, start wrapper 203c6fa5 from install-owner-idlephase.sh).
OWNER_OLD=bb3cd6ca413ad4b498d42f479a15db7b42ff6768c2eb2c587b4e4cc5572c0ff4
RUNNER_OLD=46f36659410b612d3ad9da2ae849ec8cfcf40eda672c700c8338af0318cb316a
START_WRAPPER=203c6fa54df5989286a52e52ab3e7ee291d4ef24cdfa48c389172bb895baf99f

say()   { echo "install-owner-sources: $*"; }
die()   { echo "install-owner-sources: $2" >&2; exit "$1"; }
sha()   { if [ ! -f "$1" ]; then echo -; elif command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -c1-64; else shasum -a 256 "$1" | cut -c1-64; fi; }
short() { echo "$1" | cut -c1-8; }

# Hashes the tests stand in for (a test cannot make a file that hashes to bb3cd6ca). Taken only
# with a stand-in root: on the unit the pins above are the only ones.
for var in OWNER_NEW RUNNER_NEW OWNER_OLD RUNNER_OLD; do
  test_var=USB_AOIP_TEST_$var
  [ -n "${!test_var:-}" ] || continue
  [ -n "$root" ] || die 2 "$test_var is for the tests and is taken only with USB_AOIP_TEST_ROOT; unset it"
  # EMPTY stands for a pin not yet made, so the refusal for one stays tested once the pins are in.
  if [ "${!test_var}" = EMPTY ]; then printf -v "$var" '%s' ''; else printf -v "$var" '%s' "${!test_var}"; fi
done

# name | installed path | the bundle's file | new | old
files="owner|$owner_path|$here/out/usb16x16-dante-owner|$OWNER_NEW|$OWNER_OLD
runner|$runner_path|$here/out/usb16x16-dsp-offline|$RUNNER_NEW|$RUNNER_OLD"
field() { echo "$1" | cut -d'|' -f"$2"; }
state_of() {   # new | old | other (short hash) | absent
  local now; now=$(sha "$1")
  if [ "$now" = - ]; then echo absent
  elif [ -n "$2" ] && [ "$now" = "$2" ]; then echo new
  elif [ "$now" = "$3" ]; then echo old
  else echo "other ($(short "$now"))"; fi
}
active() { "$systemctl" is-active "$1" 2>/dev/null || true; }

# The preset the owner runs, and its artifacts at the other rates (the arbiter can move the
# owner onto one of those): any with a `monitor 2` section is one bb3cd6ca cannot load.
sources_presets() {
  local preset base f
  preset=$(sed -n 's/^DSP_PRESET=//p' "$owner_conf" 2>/dev/null | tail -1)
  [ -n "$preset" ] || return 0
  base=${preset%.dsp}; base=${base%@*}
  for f in "$root$base.dsp" "$root$base"@*.dsp; do
    [ -f "$f" ] || continue
    grep -Eq '^[[:space:]]*monitor[[:space:]]+2([[:space:]]|$)' "$f" && echo "${f#"$root"}"
  done
  return 0
}

status() {
  local line path
  echo "  binary pins: owner $( [ -n "$OWNER_NEW" ] && short "$OWNER_NEW" || echo EMPTY ), runner $( [ -n "$RUNNER_NEW" ] && short "$RUNNER_NEW" || echo EMPTY )"
  while IFS= read -r line; do
    path=$(field "$line" 2)
    printf '  %-52s %-16s kept: %s   bundle out/: %s\n' "${path#"$root"}" "$(state_of "$path" "$(field "$line" 4)" "$(field "$line" 5)")" \
      "$(short "$(sha "$path$suffix")")" "$(short "$(sha "$(field "$line" 3)")")"
  done <<< "$files"
  printf '  %-52s %s\n' "${start_path#"$root"}" "$( [ "$(sha "$start_path")" = "$START_WRAPPER" ] && echo "203c6fa5 (expected)" || echo "NOT 203c6fa5 ($(short "$(sha "$start_path")"))")"
  local running; running=$(sources_presets | tr '\n' ' '); running=${running% }
  echo "  running preset: $(sed -n 's/^DSP_PRESET=//p' "$owner_conf" 2>/dev/null | tail -1 | grep . || echo 'none (direct)')${running:+; WITH a monitor 2 section: $running}"
  for u in "$unit" usb16x16-dante-candidate.service usb16x16-dante-rate.service usb16x16-apply.service; do
    printf '  %-36s %s\n' "$u" "$(active "$u")"
  done
}

case "${1:-}" in
  status) status; exit 0 ;;
  install|rollback) mode=$1 ;;
  *) echo "usage: $0 install|rollback|status" >&2; exit 2 ;;
esac
[ -n "$root" ] || [ "$(id -u)" -eq 0 ] || die 2 "run with sudo"

# The start wrapper this owner was built to be started by; nothing else is checked for it.
[ "$(sha "$start_path")" = "$START_WRAPPER" ] || die 4 "${start_path#"$root"} is $(short "$(sha "$start_path")"), not the $(short "$START_WRAPPER") this expects; nothing changed"
[ "$(active usb16x16-dante-candidate.service)" != active ] || die 4 "usb16x16-dante-candidate is running; stop it first (sudo usb16x16-dante-candidate stop); nothing changed"
for u in usb16x16-dante-rate.service usb16x16-apply.service; do
  case "$(active "$u")" in
    active|activating|deactivating|reloading) die 4 "$u is running an operation; try again when it has finished; nothing changed" ;;
  esac
done

restart() {
  local since; since=$(date +%s)
  "$systemctl" reset-failed "$unit" 2>/dev/null || true
  "$systemctl" start "$unit"
  sleep "$settle"
  echo "  $unit is $(active "$unit")"
  echo "  owner $(short "$(sha "$owner_path")"), runner $(short "$(sha "$runner_path")"), start wrapper $(short "$(sha "$start_path")")"
  echo "  the owner's first MONITOR lines:"
  "$journalctl" -u "$unit" --since "@$since" --no-pager -o cat 2>/dev/null | grep '^MONITOR' | head -4 | sed 's/^/    /' || true
}
place() {   # place SOURCE DESTINATION: a temporary file and a rename
  install -m 755 "$1" "$2.new"
  [ -n "$root" ] || chown root:root "$2.new"
  mv -f "$2.new" "$2"
}

if [ "$mode" = rollback ]; then
  while IFS= read -r line; do
    path=$(field "$line" 2); old=$(field "$line" 5)
    [ "$(sha "$path$suffix")" = "$old" ] || die 3 "no verified ${path#"$root"}$suffix ($(short "$old")); nothing changed"
  done <<< "$files"
  running=$(sources_presets | tr '\n' ' '); running=${running% }
  [ -z "$running" ] || die 4 "the running preset has a monitor 2 section ($running), which bb3cd6ca cannot load: the unit would restart onto nothing. Switch to Direct on the page, or roll back the page bundle first (install-access.sh rollback) and apply the preset again from the old page, which compiles it without the section; nothing changed"
  "$systemctl" stop "$unit"
  while IFS= read -r line; do
    path=$(field "$line" 2)
    place "$path$suffix" "$path"
    [ "$(sha "$path")" = "$(field "$line" 5)" ] || die 6 "${path#"$root"} did not verify after the restore; the kept copy is still at ${path#"$root"}$suffix"
  done <<< "$files"
  while IFS= read -r line; do rm -f "$(field "$line" 2)$suffix"; done <<< "$files"
  say "rolled back: owner bb3cd6ca and runner 46f36659"
  restart
  exit 0
fi

# install
[ -n "$OWNER_NEW" ] && [ -n "$RUNNER_NEW" ] || die 8 "the new binaries' hashes are not pinned yet (OWNER_NEW, RUNNER_NEW are empty). Run ./build-owner-sources.sh here, report the two hashes it prints (out/BUILD.txt), have them pinned in install/dev-unit/install-owner-sources.sh in the repository, and use that installer; nothing changed"
[ "$(sha "$here/owner-sources.sha256")" = "$manifest_sha256" ] || die 5 "owner-sources.sha256 is not the list this script pins ($(short "$manifest_sha256")); stage the bundle again; nothing changed"
while read -r want path; do
  [ -n "$want" ] || continue
  [ "$(sha "$here/$path")" = "$want" ] || die 5 "$path in the bundle is not $(short "$want"); stage the bundle again; nothing changed"
done < "$here/owner-sources.sha256"
while IFS= read -r line; do
  src=$(field "$line" 3); new=$(field "$line" 4)
  [ -f "$src" ] || die 3 "no ${src#"$here/"}: run ./build-owner-sources.sh first; nothing changed"
  [ "$(sha "$src")" = "$new" ] || die 5 "${src#"$here/"} is $(short "$(sha "$src")"), not the pinned $(short "$new") (another build, or another source list); nothing changed"
done <<< "$files"

change=""
while IFS= read -r line; do
  name=$(field "$line" 1); path=$(field "$line" 2)
  case "$(state_of "$path" "$(field "$line" 4)" "$(field "$line" 5)")" in
    new) ;;
    old)
      [ ! -e "$path$suffix" ] || [ "$(sha "$path$suffix")" = "$(field "$line" 5)" ] || die 5 "${path#"$root"}$suffix exists with another hash; nothing changed"
      change="$change $name" ;;
    *) die 4 "${path#"$root"} is $(short "$(sha "$path")"), not the $(short "$(field "$line" 5)") this replaces (see: $0 status); nothing changed" ;;
  esac
done <<< "$files"
[ -n "$change" ] || { say "already installed"; status; exit 0; }

"$systemctl" stop "$unit"
undo=.sources-undo
while IFS= read -r line; do
  path=$(field "$line" 2)
  cp -p "$path" "$path$undo"
done <<< "$files"
fail() {   # put this moment back, start the unit, say why
  while IFS= read -r line; do
    path=$(field "$line" 2); place "$path$undo" "$path"; rm -f "$path$undo"
    [[ " $change " == *" $(field "$line" 1) "* ]] && rm -f "$path$suffix"
  done <<< "$files"
  restart || true
  die 7 "$1; what was installed before was put back"
}
while IFS= read -r line; do
  name=$(field "$line" 1); path=$(field "$line" 2)
  [[ " $change " == *" $name "* ]] || continue
  [ -e "$path$suffix" ] || install -m 755 "$path" "$path$suffix"
  [ -n "$root" ] || chown root:root "$path$suffix"
  place "$(field "$line" 3)" "$path"
  [ "$(sha "$path")" = "$(field "$line" 4)" ] || fail "${path#"$root"} did not verify"
done <<< "$files"
while IFS= read -r line; do rm -f "$(field "$line" 2)$undo"; done <<< "$files"
say "installed:$change; what was replaced is kept as *$suffix"
restart
[ "$(active "$unit")" = active ] || die 7 "$unit is not active (journalctl -u $unit -n 40); to go back: sudo $0 rollback"
cat <<EOF
install-owner-sources: to accept this (an owner change: the audio path's full battery):
  1. The MONITOR lines above: "MONITOR following ..." and "MONITOR first state=idle" while no
     preset with a monitor section runs; /run/usb16x16-dante/monitor.status exists.
  2. On the page: Apply a preset and back to Direct (the runner's load check).
  3. From the Mac: the noise probe at 32, four loaded 800-impulse runs and the ten-minute
     sixteen-channel soak (dante/measure-candidate.sh); daw_timeline as before.
  Anything wrong: sudo $0 rollback
EOF
