"""One bounded Linux Dante inventory. Read-only, including a single leader clock query."""
import argparse
import fcntl
import json
import ipaddress
import secrets
from pathlib import Path
import runpy
import selectors
import socket
import struct
import time

GROUPS = {8708: "224.0.0.233", 8702: "224.0.0.231", 5353: "224.0.0.251"}
IP_MULTICAST_ALL = getattr(socket, "IP_MULTICAST_ALL", 49)  # Linux
MAX_DEVICES = 256


def interface_address(interface):
    socket.if_nametoindex(interface)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        request = struct.pack("256s", interface.encode())
        return socket.inet_ntoa(fcntl.ioctl(sock, 0x8915, request)[20:24])  # SIOCGIFADDR


def listener(port, address):
    group = GROUPS[port]
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        sock.setsockopt(socket.IPPROTO_IP, IP_MULTICAST_ALL, 0)
        sock.bind((group, port))
        membership = socket.inet_aton(group) + socket.inet_aton(address)
        sock.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP, membership)
        sock.setblocking(False)
        return sock
    except BaseException:
        sock.close()
        raise


class Inventory:
    def __init__(self):
        self.rows = {}
        self.names = {}
        self.clocks = {}

    def add_names(self, ip, answers):
        for name, ident in answers:
            key = (ip, ident)
            if key in self.names or len(self.names) < MAX_DEVICES:
                names = self.names.setdefault(key, set())
                if len(names) < 2:  # two distinct names already mean ambiguous
                    names.add(name)

    def observe(self, ip, port, record):
        if not record:
            return
        key = (ip, record["id"])
        if port == 8702:
            if record.get("opcode") == 0x20 and "word_clock_state" in record:
                if key in self.clocks or len(self.clocks) < MAX_DEVICES:
                    self.clocks[key] = record
            return
        if key not in self.rows and len(self.rows) >= MAX_DEVICES:
            return
        row = self.rows.setdefault(key, {"ip": ip, "id": record["id"], "rate": None, "heartbeats": 0})
        row["heartbeats"] += 1
        if record.get("rate"):
            row["rate"] = record["rate"]

    def results(self, address):
        devices = []
        for (ip, ident), row in sorted(self.rows.items()):
            single = sum(addr == ip for addr, _ in self.rows) == 1
            matches = self.names.get((ip, ident), set())
            via = "id"
            if not matches and single and not any(addr == ip and uid for addr, uid in self.names):
                matches = self.names.get((ip, None), set())
                via = "address"
            name = next(iter(matches)) if len(matches) == 1 else None
            devices.append(dict(row, local=ip == address, name=name, nameMatch=via if name else None,
                                clock=self.clocks.get((ip, ident))))
        rates = {d["rate"] for d in devices if d["rate"]}
        agreement = "mixed" if len(rates) > 1 else "unknown"
        if len(devices) >= 2 and len(rates) == 1 and all(d["rate"] for d in devices):
            agreement = "agree"
        return {"address": address, "rateAgreement": agreement, "devices": devices}


def clock_query(mac, sequence):
    """Dante Switcher clock status, opcode 0x0021 with all change masks zero."""
    if len(mac) != 6:
        raise ValueError("Expected a six-byte interface address")
    return struct.pack("!HHH2x6s2x8sHHI60x", 0xffff, 92, sequence, mac,
                       b"Audinate", 0x073a, 0x0021, 100)


def query_leader(interface, address, inventory, leader):
    """Only a unique, directly connected hardware leader heard in this scan."""
    matches = [ip for ip, ident in inventory.rows if ident == leader]
    if len(matches) != 1 or matches[0] == address:
        return "no-match"
    ip = matches[0]
    target = ipaddress.IPv4Address(ip)
    if target.is_multicast or target.is_loopback or target.is_unspecified or target.is_reserved:
        return "no-match"
    try:
        mac = bytes.fromhex((Path("/sys/class/net") / interface / "address").read_text().strip().replace(":", ""))
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sender:
            sender.bind((address, 0))
            sender.settimeout(0.2)
            sender.sendto(clock_query(mac, secrets.randbelow(65535) + 1),
                          socket.MSG_DONTROUTE, (ip, 8700))
        inventory.clocks.pop((ip, leader), None)
        return "sent"
    except (OSError, ValueError):
        return "failed"


def discover(interface, seconds, passive, web=None):
    if __package__:
        from .decoder import decode
    else:
        from decoder import decode
    address = interface_address(interface)
    inventory = Inventory()
    if web is None:
        source = Path(__file__).resolve().parents[2] / "web-control/usb16x16-web"
        web = runpy.run_path(str(source if source.is_file() else "/usr/local/bin/usb16x16-web"))
    leader = None
    query = "passive" if passive else "no-leader"
    with selectors.DefaultSelector() as selector:
        try:
            for port in GROUPS:
                sock = listener(port, address)
                selector.register(sock, selectors.EVENT_READ, port)
            end = time.monotonic() + seconds
            if not passive:
                for ip, answers in web["_mdns_ask"](GROUPS[5353], address, multicast=True):
                    inventory.add_names(ip, answers)
            # Leave time for the multicast reply, even on an otherwise quiet LAN.
            ask_at = None if passive else end - min(1.5, seconds / 2)
            while (left := end - time.monotonic()) > 0:
                if ask_at is not None:
                    delay = ask_at - time.monotonic()
                    if delay <= 0:
                        ask_at = None
                        port = web["read_port_state"](web["CLOCK_STATE_FILE"])
                        if port and port[0] == "Slave" and len(port[1]) >= 16:
                            leader = port[1][:16]
                            query = query_leader(interface, address, inventory, leader)
                        continue
                    left = min(left, delay)
                for key, _ in selector.select(left):
                    try:
                        data, (ip, _) = key.fileobj.recvfrom(16384)
                    except BlockingIOError:
                        continue
                    if key.data == 5353:
                        inventory.add_names(ip, web["parse_mdns_netaudio_names"](data))
                    else:
                        inventory.observe(ip, key.data, decode(key.data, data))
        finally:
            for key in selector.get_map().values():
                key.fileobj.close()
    return dict(inventory.results(address), leader=leader, clockQuery=query)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--interface", default="eth0")
    parser.add_argument("--seconds", type=int, choices=range(2, 31), metavar="2..30", default=6)
    parser.add_argument("--passive", action="store_true", help="listen only, skipping mDNS and clock queries")
    args = parser.parse_args()
    try:
        print(json.dumps(discover(args.interface, args.seconds, args.passive), indent=2))
    except OSError as exc:
        parser.error(str(exc))
