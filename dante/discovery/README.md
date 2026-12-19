# Read-only Dante discovery

Run on the Linux endpoint as an ordinary user, with Python 3.10+ and the
USB-AoIP web backend present in the checkout or installed on the Pi.
The web process need not be running. From this directory:

    python3 discover.py --interface eth0 --seconds 6
    python3 discover.py --interface eth0 --seconds 6 --passive
    python3 -m unittest discover

The first command sends one link-local mDNS PTR question for
_netaudio-cmc._udp.local using the existing web backend helper. It also asks the current hardware PTP leader for clock status once
when its first eight identity bytes uniquely match a remote heartbeat ID.
The second skips both requests. Both join multicast groups on the specified IPv4 interface and
exit after the observation window. Neither changes any settings. No
service, capabilities, changes to the audio engine or Mac helper are needed.

Each row requires a heartbeat on 224.0.0.233:8708. The last reported rate
is in Hz. A heartbeat without a rate retains the previous reading within
this window only. The inventory includes the Pi if its own heartbeat loops
back. An empty result does not establish that the network is empty.

Names come from mDNS replies, including multicast replies on 224.0.0.251:5353.
An address-only match is a display hint when the reply lacks an ID and the
address is unambiguous. Never use a label or address alone to target a device.
The inventory is capped at 256 identities. Rate agreement describes the
observed rows only. It does not prove clock synchronization, subscription
health or audible output.

The clock query uses hardware port 8700, opcode 0x0021 and zero change masks.
Only clock reports from the matching address and device ID on
224.0.0.231:8702 can supply that row's lock state. Only the Pulse 16 DX
revision 0x0731 has a verified external word-clock field. A missing record is unknown. External word-clock validity is distinct
from PTP leader election and the Pi's own PTP lock in the web clock panel.
