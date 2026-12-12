#!/bin/zsh
# rate32.sh up RATE | down : move the Dante side to RATE, then run the 32-wide candidate owner on the hb gadget; down restores the service.
set -u
S=${0:A:h}; P=bdimaio@169.254.92.97; SSH=(ssh -o HostKeyAlias=audio-dev.local $P)
DS="$HOME/Development/Dante Switcher/.build/arm64-apple-macosx/debug/dante-sync"
waitcheck() { $SSH 'sleep 4; for i in $(seq 1 50); do grep -q "state=checking" /run/usb16x16-dante-startcheck/status || break; sleep 3; done; cat /run/usb16x16-dante-startcheck/status; systemctl is-active usb16x16-dante'; }
case $1 in
up)
  R=$2; extra=(); (( R > 48000 )) && extra=(--allow-band-up)
  if [ -z "${NOSYNC:-}" ]; then "$DS" sync --rate $R --interface en7 $extra 2>&1 | tail -3 || exit 1; waitcheck; fi
  $SSH "set -e; M=~/usb-16x16-work/owner-usb32-src/maps
    args=\$(/usr/local/libexec/usb16x16-dante/usb16x16-dante-start --print | tail -n +2 | awk '
      skip>0 {skip--; next}
      /^--(rate-request-file|meter-file|dsp-preset|dsp-live-file|dsp-live-status|ppm-file)\$/ {skip=1; next}
      /^--log-every\$/ {skip=1; next}
      /^--seconds\$/ {skip=1; next}
      {print}' | tr '\n' ' ')
    echo \"owner args: \$args\"
    sudo -n systemctl stop usb16x16-dante
    sudo -n /usr/local/sbin/setup-usb-aoip-32 start ${MODE:-hb} ${REQ:-4} | head -1
    echo \"\$args\" > /tmp/rate32.args" || exit 1
  "$S/setrate" "${DEV:-USB-AoIP 32}" $R || exit 1
  (( R == 88200 )) && sleep 11
  $SSH "M=~/usb-16x16-work/owner-usb32-src/maps; sudo -n /usr/local/sbin/usb16x16-dante-candidate start ~/usb-16x16-work/dante-mode/owner/${OWNERBIN:-usb16x16-dante-owner-usb32} --log-every 10 ${OWNERPRE:-} \$(cat /tmp/rate32.args) ${OWNERX:---usb-channels 32 --dante-tx-file \$M/tx-identity --usb-return-file \$M/ret-identity}; sleep 12; L=\$(ls -t /dev/shm/dante-owner-*.log | head -1); grep -E '^(START usb|USBOPEN|USBLINK)' \$L | tail -3 | cut -c1-420"
  ;;
down)
  $SSH 'L=$(ls -t /dev/shm/dante-owner-*.log | head -1); grep -E "^USBLINK" $L | tail -1 | cut -c1-260; grep -E "^OWNER" $L | tail -1 | cut -c1-260; sudo -n /usr/local/sbin/usb16x16-dante-candidate stop; sleep 2; sudo -n /usr/local/sbin/setup-usb-aoip-32 rollback | head -1; sudo -n systemctl start usb16x16-dante'
  waitcheck
  ;;
esac
