#!/bin/bash
# install-access.sh install|rollback|status
#
# For a unit built by the old installer chain (history/installers/), which
# `install.sh install` refuses: put the access work of 2026-11-10 on it and
# nothing else. In the manner of that chain: every file is checked against a
# pinned hash before and after, what it replaces is kept beside it, and
# `rollback` puts all of it back.
#
# What it replaces (docs/web/ACCESS.md says why):
#   /usr/local/bin/usb16x16-web             1.6.0 6b98e7cf -> the bundle's, 1.17.1 (or from an
#                                           earlier bundle's: 1.7.0 e7f6ba5a, 1.7.1 d6f6d1ab,
#                                           1.7.2 5b374f74, 1.8.0 956c8569, 1.9.0 51877ce9,
#                                           1.10.0 63b8a922, 1.11.0 077c4c4c, 1.12.0 ab05d6ca,
#                                           1.13.0 c39b2d1c, 1.14.0 a4d6372a, 1.15.0 88df3bde,
#                                           1.16.0 7b0e548d, 1.17.0 8c96b409)
#   /usr/local/bin/usb16x16-apply           1.8.0 347a7062 -> the bundle's, 1.17.0 (or from an
#                                           earlier bundle's: 1.9.0 32b13a72, 1.10.0 d8a97b2c,
#                                           1.11.0 e8468870, 1.12.0 395252ab, 1.13.0 4e5cf861,
#                                           1.14.0 63d01044, 1.15.0 3639c99c,
#                                           1.16.0 1c7f2017)
#                                           A unit already on the bundle's own files needs no
#                                           entry here: files that are the bundle's count as
#                                           installed, and a bundle with a newer page then
#                                           replaces the page alone. When a bundle's web
#                                           service or applier changes, add the hash it
#                                           replaces to the list in `files` below (done for
#                                           1.8.0 / 1.10.0, the System actions, 2026-11-17;
#                                           1.9.0 / 1.11.0, the monitor block, 2026-11-18;
#                                           1.10.0, open monitor access, with the applier
#                                           and the web unit unchanged; 1.11.0 / 1.12.0, the
#                                           PTP timestamp mode, 2026-12-10; 1.12.0 / 1.13.0
#                                           with all three units, 2026-12-10; web 1.13.0, the
#                                           clock leader's name, with the applier and the
#                                           units unchanged; 1.14.0 / 1.14.0, the Control
#                                           Room's sources, 2026-12-10, with the units
#                                           unchanged).
#   /etc/systemd/system/usb16x16-web.service f7c7d48c -> the bundle's (or from an earlier
#                                           bundle's: c908894d, the unit of 1.7.0 to 1.8.0;
#                                           since 1.9.0 it makes the monitor's two directories;
#                                           0997426f, the unit of 1.9.0 to 1.11.0)
#   /etc/systemd/system/usb16x16-apply.path  6d53b053 -> the bundle's (or from an earlier
#                                           bundle's: 60e7d451, PathChanged on the inbox)
#   /etc/systemd/system/usb16x16-apply.service 23cb5b2e -> the bundle's (or from an earlier
#                                           bundle's: bfdf2432)
#   the page: <work dir>/web-ui (index.html, style.css, the modules, compiler/)
# What it adds:
#   /var/spool/usb-aoip/inbox        root:<web user's group> 1730   requests from the page
#   /var/lib/usb16x16-apply          root 0755                      the applier's status and receipts
#   /etc/usb-aoip/web-auth           root:<web user's group> 0640   the page's logins, copied from
#                                    the file the old unit names; the old file is left where it is
#   /run/usb-aoip-monitor, /var/lib/usb-aoip-monitor   <web user> 0755   the monitor's state, which
#                                    the web unit (1.9.0) has systemd make; `rollback` leaves them
# What it leaves alone: /etc/usb-aoip/web.env, the web unit's extra arguments (USB_AOIP_WEB_ARGS;
#   --open-monitor there opens the Control Room without a login, web 1.10.0 and later). Neither
#   `install` nor `rollback` writes it. `rollback` returns to the old chain's unit, which does not
#   read it; an earlier bundle's web service (1.9.0 or older) does not know the flag and would
#   not start, so take it out before installing one.
#
# What it does not touch: the audio service, the clock service, the gadget,
# their configuration, the kernel modules, the rate arbiter's units. The page
# and the applier are stopped for a few seconds; audio keeps playing. The
# page stays on plain HTTP: TLS on this unit is a separate step.
#
# The new page and the new service go together: the service refuses a
# state-changing request without the header only the new page sends, so one
# is never installed without the other.
#
# Run from the bundle stage-access.sh made, on the unit:
#   sudo ./install-access.sh install
#   sudo ./install-access.sh rollback     back to 1.6.0 / 1.8.0 and the old page
#        ./install-access.sh status
# A login added after `install` is in /etc/usb-aoip/web-auth only; after a
# rollback the old file is in force again, without it.
#
# Acceptance (the operator's rule of 2026-10-29: these are outside the audio
# path): the page's own checks, a noise probe at 32 and one two-minute
# sixteen-channel soak. The last lines this prints say which.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
root=${USB_AOIP_TEST_ROOT:-}            # tests only: a directory standing in for /
systemctl=${USB_AOIP_TEST_SYSTEMCTL:-systemctl}
suffix=.pre-access
units=$root/etc/systemd/system
inbox=$root/var/spool/usb-aoip/inbox
state=$root/var/lib/usb16x16-apply
auth=$root/etc/usb-aoip/web-auth
# The hash of access.sha256, the list of everything in the bundle. stage-access.sh
# and install/test-render.sh both check it against the repository's files.
manifest_sha256=@MANIFEST@

# bundle file | installed path | mode | the hash the old chain left | hashes of earlier bundles
# A unit already on an earlier bundle is updated in place: its kept copies (the old
# chain's files) stay as they are, so `rollback` still goes all the way back.
files="bin/usb16x16-web|$root/usr/local/bin/usb16x16-web|755|6b98e7cfc171fb9c41d113dcdd1ad015f19b649b9289626a8e25cf4d4db71f8c|e7f6ba5a19922f75aef1669fa0afc5ec6217a44e7f1b4b62d10e54c3b71d4bec d6f6d1ab9ea7626adb052749d8a6e79950a014310a865d864483af5eee0375db 5b374f746f2e2a22e2a96203be9fb9a77bd8ebef9f275daee47bd20c1725c6b4 956c8569ceafebe89acdbac857b46f278ea1792da8c49e17c22b071d866c9ee3 51877ce959fac004d770dd62ca04e0b2eac36b7a8da0023bf3f6e71bc811ff59 63b8a922c8e7b263b29e5e22bcab78f35c51dfdb7cbafcd6a6bc8880818b8d80 077c4c4ce0533ae6fe708dfe3b03d291c8715ddd790e419630352398e0dee8cc ab05d6ca805edec6cf2c5fa6d156fdc735dd9744edda111bf54a3ff2d6ef906e c39b2d1ccc6669b4711c74b3d0b9e5f1fa06cc8790e8293806698aea513130bb a4d6372ac12e96504c8fd45241ff24a63d1a4c0d85986a8b8482f5ae2907df8f 88df3bdeebd487427a620be19a4c9581a2fd773df7569fbd40fefc51bd176573 7b0e548d7ab6dec442a92c34e59e6b33b7fab9514d389655a5d23a643159c5dc 8c96b409779117cd4e21344512a9aff87278c0d24ffa5f0407e6635747b1dbd9 fd0a4c51476fcdc7e1c0de6feaafdfd230a85c486494d557be39d898c54883e7 cc3c3444d125e14ad3abe211a40afdb7bed58b5f9f60ae0e4df7480bd9ad03cb 783f839cbd1e6665020007f8bb8a6762d7a66678e782fe2173f4f646e61b6ddd 510d7f5c3f4ad5440d362a843856e1f861b767f1271740cabae104780839a37a 503a0b42b3604044bcf1f0c3cc0d0bdaaaca15c28962d9100c20f888411fe053 674d50cde52db28e2b7808d6423d0261c7e39a0f47e84cfd55361865bb2949c4
bin/usb16x16-apply|$root/usr/local/bin/usb16x16-apply|755|347a70621f3c6bb9c10092f42ac52a0d280a756b14ba9c9f71175e7a3b28f3eb|32b13a72de79ff687891c312c69d987e055a6a0f6d79eb44b3fdb9893f681bb5 d8a97b2c90a0f76e0a1491e433d7d9844759c9a5f24823b4194fdbdad4547c85 e84688707d1d4b667b00df15a31340ef0f283317ad040ec45e18569862581910 395252ab031ff2e21e50f174ca02d869b9e46a8ea786b915718e23923555a324 4e5cf86119ff7c5b5f0e5abab88c142beff6f1e5a6fd4d0a04ad32cdae864151 63d01044c6a69f60320c266c775950762c0aaf3e50d66c0c1e2f841edae78b0a 3639c99cfe136cabd6b50cb3a029326a74f39f0866caddb90401bc802c9a58f0 1c7f20173cec09c169eaedcd37e3d906386b5edfdad39205bffafad08d530d08 3d364c259518354489064eec26f644a0d99559bfa8eed791b2e9a179c5b3656a ec26a0b5999e0c73e392bb87b2754438dd7fad14f76ba85a7f6f5996bf544e31 9178f8b26075f778ede4c670db3020426579edce938c39c8572ca79f4dd92c92
units/usb16x16-web.service|$units/usb16x16-web.service|644|f7c7d48cab8b12b9b7ed9f5a920efc497e9874760cc9434c979c25ee68b59761|c908894d3bf1a00b7201eec60ed372f004b0b02fdf1e015c6350584e7c875ca2 0997426ff84142f21fa5624fcc7a339f923629070b7606d30bd7c59dd4c10890
units/usb16x16-apply.path|$units/usb16x16-apply.path|644|6d53b053014a3cb7203de36f9e7472d370ccced6aee2c1d9a6d309b2d35bec61|60e7d451aea1d7d03b22e3434420bd84144f9404ccda4f4fb6602e1fe827cfa5
units/usb16x16-apply.service|$units/usb16x16-apply.service|644|23cb5b2e371fa47af288f4f4867bd4c4b55b9f0d2133ea08ed864a97697f9dd2|bfdf2432533f9407b191a2e0435b502d9fe9083502368615986883df31f51c77"

say()   { echo "install-access: $*"; }
die()   { echo "install-access: $2" >&2; exit "$1"; }
sha()   { if [ ! -f "$1" ]; then echo -; elif command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -c1-64; else shasum -a 256 "$1" | cut -c1-64; fi; }
short() { echo "$1" | cut -c1-8; }
field() { echo "$1" | cut -d'|' -f"$2"; }
new_of() { sed -n "s|^\([0-9a-f]\{64\}\)  $1\$|\1|p" "$here/access.sha256"; }
owned() { [ -n "$root" ] || chown "$@"; }   # ownership is not exercised under a test root
place() {   # place SOURCE DESTINATION MODE: a temporary file and a rename
  install -m "$3" "$1" "$2.new"
  owned root:root "$2.new"
  mv -f "$2.new" "$2"
}

web_unit=$units/usb16x16-web.service
unit_value() { sed -n "$1" "$2" 2>/dev/null | head -1; }

status() {
  local line dest old new now state_word
  while IFS= read -r line; do
    dest=$(field "$line" 2); old=$(field "$line" 4); new=$(new_of "$(field "$line" 1)"); now=$(sha "$dest")
    if [ "$now" = "$new" ]; then state_word=new; elif [ "$now" = "$old" ]; then state_word=old
    elif [ -n "$now" ] && [[ " $(field "$line" 5) " == *" $now "* ]]; then state_word="earlier bundle ($(short "$now"))"
    else state_word="NEITHER ($(short "$now"))"; fi
    printf '  %-52s %s   kept: %s\n' "${dest#"$root"}" "$state_word" "$(short "$(sha "$dest$suffix")")"
  done <<< "$files"
  echo "  inbox $( [ -d "$inbox" ] && echo present || echo absent ), state $( [ -d "$state" ] && echo present || echo absent ), logins $( [ -f "$auth" ] && echo present || echo absent )"
  for u in usb16x16-web.service usb16x16-apply.path usb16x16-dante-rate.path usb16x16-dante.service; do
    printf '  %-28s %s\n' "$u" "$("$systemctl" is-active "$u" 2>/dev/null || true)"
  done
}

case "${1:-}" in
  status) [ -r "$here/access.sha256" ] || die 2 "no access.sha256 beside this script"; status; exit 0 ;;
  install|rollback) mode=$1 ;;
  *) echo "usage: $0 install|rollback|status" >&2; exit 2 ;;
esac
[ -n "$root" ] || [ "$(id -u)" -eq 0 ] || die 2 "run with sudo"

# The bundle is the one this script was written for.
[ "$(sha "$here/access.sha256")" = "$manifest_sha256" ] || die 5 "access.sha256 is not the list this script pins ($(short "$manifest_sha256")); stage the bundle again"
while read -r want path; do
  [ -n "$want" ] || continue
  [ "$(sha "$here/$path")" = "$want" ] || die 5 "$path in the bundle is not $(short "$want"); stage the bundle again"
done < "$here/access.sha256"

# The unit as the old chain left it: who the page runs as, and where its files are.
[ -r "$web_unit" ] || die 3 "$web_unit is not there: this is not a unit the old chain built"
web_user=$(unit_value 's/^User=//p' "$web_unit")
web_group=$(unit_value 's/^Group=//p' "$web_unit")
work=$(unit_value 's|.*--static \(/[^ ]*\)/web-ui.*|\1|p' "$web_unit")
[ -n "$web_user" ] && [ -n "$web_group" ] && [ -n "$work" ] || die 3 "could not read the page's user and directory from $web_unit"
[ -n "$root" ] && page=$root$work/web-ui || page=$work/web-ui
[ -d "$page" ] || die 3 "the page's directory $page is not there"
# The bundle's units carry the development unit's values; on any other unit they would be wrong.
[ "$(unit_value 's/^User=//p' "$here/units/usb16x16-web.service")" = "$web_user" ] &&
  [ "$(unit_value 's|.*--static \(/[^ ]*\)/web-ui.*|\1|p' "$here/units/usb16x16-web.service")" = "$work" ] ||
  die 3 "the bundle was made for another unit (its web unit names another user or directory)"

for unit in usb16x16-apply.service usb16x16-dante-rate.service; do
  case "$("$systemctl" is-active "$unit" 2>/dev/null || true)" in
    active|activating|deactivating|reloading) die 4 "$unit is running an operation; try again when it has finished" ;;
  esac
done
[ "$("$systemctl" is-active usb16x16-dante-candidate.service 2>/dev/null || true)" != active ] || die 4 "usb16x16-dante-candidate is running; stop it first"

stop_page()  { "$systemctl" stop usb16x16-web.service usb16x16-apply.path usb16x16-dante-rate.path 2>/dev/null || true; }
start_page() {
  "$systemctl" daemon-reload
  "$systemctl" start usb16x16-dante-rate.path usb16x16-apply.path
  "$systemctl" restart usb16x16-web.service
}

if [ "$mode" = rollback ]; then
  while IFS= read -r line; do
    dest=$(field "$line" 2); old=$(field "$line" 4)
    [ "$(sha "$dest$suffix")" = "$old" ] || die 5 "no verified ${dest#"$root"}$suffix ($(short "$old")); nothing changed"
  done <<< "$files"
  [ -d "$page$suffix" ] || die 5 "no kept page at $page$suffix; nothing changed"
  stop_page
  while IFS= read -r line; do
    dest=$(field "$line" 2); place "$dest$suffix" "$dest" "$(field "$line" 3)"
    [ "$(sha "$dest")" = "$(field "$line" 4)" ] || die 6 "${dest#"$root"} did not verify after the restore"
  done <<< "$files"
  # Restored and verified: the kept copies have done their work.
  while IFS= read -r line; do rm -f "$(field "$line" 2)$suffix"; done <<< "$files"
  rm -rf "$page.access-new"
  mv "$page" "$page.access-new"
  mv "$page$suffix" "$page"
  rm -rf "$page.access-new"
  rmdir "$inbox" 2>/dev/null || true     # only if nothing is waiting in it
  start_page
  say "rolled back: web 1.6.0, applier 1.8.0 and the old page. Left in place: $state, ${auth#"$root"} (the old login file is in force again)."
  status; exit 0
fi

# install
installed_new=0; installed_old=0; installed_earlier=0; count=0
while IFS= read -r line; do
  count=$((count + 1)); now=$(sha "$(field "$line" 2)")
  if [ "$now" = "$(new_of "$(field "$line" 1)")" ]; then installed_new=$((installed_new + 1))
  elif [ "$now" = "$(field "$line" 4)" ]; then installed_old=$((installed_old + 1))
  elif [[ " $(field "$line" 5) " == *" $now "* ]]; then installed_earlier=$((installed_earlier + 1)); fi
done <<< "$files"
page_current=1
( cd "$here/web-ui" && find . -type f ) | while read -r f; do cmp -s "$here/web-ui/$f" "$page/$f" || exit 1; done || page_current=0
if [ "$installed_new" = "$count" ] && [ "$page_current" = 1 ]; then say "already installed"; status; exit 0; fi
if [ "$installed_old" = "$count" ]; then
  update=0     # the unit as the old chain left it
elif [ "$installed_old" = 0 ] && [ $((installed_new + installed_earlier)) = "$count" ]; then
  update=1     # the unit already has an earlier bundle
else
  die 5 "the installed files are not all the ones this replaces (see: $0 status); nothing changed"
fi
if [ "$update" = 1 ]; then
  while IFS= read -r line; do
    kept=$(field "$line" 2)$suffix
    [ "$(sha "$kept")" = "$(field "$line" 4)" ] || die 5 "${kept#"$root"} is not the old chain's file; this unit was not updated by this installer; nothing changed"
  done <<< "$files"
  [ -d "$page$suffix" ] || die 5 "no kept page at $page$suffix; nothing changed"
  [ -s "$auth" ] || die 3 "no logins at ${auth#"$root"}"
else
  while IFS= read -r line; do
    kept=$(field "$line" 2)$suffix
    [ ! -e "$kept" ] || [ "$(sha "$kept")" = "$(field "$line" 4)" ] || die 5 "${kept#"$root"} exists with another hash; nothing changed"
  done <<< "$files"
  [ ! -e "$page$suffix" ] || die 5 "$page$suffix exists already; nothing changed"
  old_spool=$( [ -n "$root" ] && echo "$root$work/web-apply" || echo "$work/web-apply" )
  [ ! -e "$old_spool/request.json" ] || die 4 "a request is waiting in $old_spool; let it finish first"
  old_auth=$(unit_value 's/.*--auth-file \([^ ]*\).*/\1/p' "$web_unit")
  [ -n "$root" ] && old_auth=$root$old_auth
  [ -s "$old_auth" ] || [ -s "$auth" ] || die 3 "no logins found at $old_auth: the new service would refuse to start"
fi

stop_page
# 1. the directories and the login file
install -d -m 755 "$root/var/spool/usb-aoip" "$state" "$root/etc/usb-aoip"
install -d -m 1730 "$inbox"
owned root:root "$root/var/spool/usb-aoip" "$state" "$root/etc/usb-aoip"
owned root:"$web_group" "$inbox"
if [ ! -s "$auth" ]; then
  install -m 640 "${old_auth:?}" "$auth"
  owned root:"$web_group" "$auth"
fi
# 2. keep what is there. From the old chain's files: the copies `rollback` restores.
#    Always: a copy of this moment, which a failure below puts straight back.
undo=.access-undo
while IFS= read -r line; do
  dest=$(field "$line" 2)
  [ "$update" = 1 ] || [ -e "$dest$suffix" ] || cp -p "$dest" "$dest$suffix"
  cp -p "$dest" "$dest$undo"
done <<< "$files"
[ "$update" = 1 ] || cp -a "$page" "$page$suffix"
rm -rf "$page$undo"; cp -a "$page" "$page$undo"
drop_undo() { while IFS= read -r line; do rm -f "$(field "$line" 2)$undo"; done <<< "$files"; rm -rf "$page$undo"; }
# 3. the new files
fail() {   # put this moment back and say why
  while IFS= read -r line; do dest=$(field "$line" 2); place "$dest$undo" "$dest" "$(field "$line" 3)"; done <<< "$files"
  rm -rf "$page"; mv "$page$undo" "$page"
  if [ "$update" = 0 ]; then
    while IFS= read -r line; do rm -f "$(field "$line" 2)$suffix"; done <<< "$files"
    rm -rf "$page$suffix"
  fi
  drop_undo
  start_page || true
  die 7 "$1; what was installed before was put back"
}
while IFS= read -r line; do
  src=$here/$(field "$line" 1); dest=$(field "$line" 2)
  place "$src" "$dest" "$(field "$line" 3)"
  [ "$(sha "$dest")" = "$(new_of "$(field "$line" 1)")" ] || fail "${dest#"$root"} did not verify"
done <<< "$files"
mkdir -p "$page/compiler"
( cd "$here/web-ui" && find . -type f ) | while read -r f; do
  install -m 644 "$here/web-ui/$f" "$page/$f.new"
  owned "$web_user":"$web_group" "$page/$f.new"
  mv -f "$page/$f.new" "$page/$f"
done
python3 "$root/usr/local/bin/usb16x16-apply" --help >/dev/null 2>&1 || fail "the new applier does not run"
python3 "$root/usr/local/bin/usb16x16-web" --help >/dev/null 2>&1 || fail "the new web service does not run"
start_page || fail "the page's units did not start"
sleep "${USB_AOIP_TEST_SETTLE:-4}"
[ -n "$root" ] || [ "$("$systemctl" is-active usb16x16-web.service)" = active ] || fail "usb16x16-web is not active (journalctl -u usb16x16-web -n 30)"

drop_undo
say "installed: web $(short "$(new_of bin/usb16x16-web)"), applier $(short "$(new_of bin/usb16x16-apply)"), the page. The old chain's files are kept as *$suffix."
status
cat <<EOF
install-access: the audio service was not restarted. To accept this:
  1. Reload the page in the browser (a full reload: it must fetch the new modules) and sign in.
  2. On the page: the status pill reads CONNECTED; the meters move with audio; the log panel reads.
  3. One Apply to a preset and back to direct; one live edit and Commit.
  4. One rate move from the Mac and one from Dante Controller (the arbiter runs through the new applier).
     On the System tab, each action once: the support bundle, the page password, restart audio,
     restart clock service, reboot (they stop audio: not during a session).
     The monitor (once the endpoint writes its status): ls -l /run/usb-aoip-monitor
     /var/lib/usb-aoip-monitor (both 0755, the files 0644, the web user's), and
     curl .../api/monitor reads available.
  5. From the Mac: the noise probe at 32, then: dante/measure-candidate.sh soak 120 32
  Anything wrong: sudo ./install-access.sh rollback
EOF
