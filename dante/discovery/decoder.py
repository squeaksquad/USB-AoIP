"""Offline decoder for the passive multicast packets of Dante discovery.

decode(port, data) takes one UDP payload and the destination port it was
received on, and returns the fields it can read as a dict, or None when the
payload is not one of the packets below or does not parse. It sends nothing,
opens nothing and keeps no state; collecting the packets is someone else's job.

Ports and groups (all received, none sent to):

  224.0.0.233:8708  heartbeat (start code 0xfffe), about once a second.
  224.0.0.231:8702  device information ("conmon", start code 0xffff).
  224.0.0.251:5353  mDNS responses for the _netaudio-* services.

Both Dante packet kinds share Inferno's multicast header (inferno_aoip
protocol/mcast.rs): start code u16, total length u16, sequence u16, process
u16, device ID [8] (the `id` key, as 16 lowercase hex digits), vendor [8]
("Audinate"), opcode [8], content. Integers are big-endian.

Evidence, so a later reader can tell what is read from what:
  - Dante Switcher, Sources/DanteSyncCore/DantePackets.swift: the heartbeat's
    0x8003 rate and the 0x0020 clock status (revision 0x0731, Pulse 16 DX:
    stratum at record + 15, word-clock state at record + 83, 3 valid, 2
    invalid), with the fixtures in DantePacketsTests.swift.
  - Dante Switcher, DanteNetwork.swift: names, IDs and models from mDNS
    `_netaudio-cmc._udp` (TXT `id`, lowercased; `model`).
  - Inferno (dante/upstream/inferno, info_mcast_server.rs and
    mdns_server.rs) and dante/patches/0004: the layouts of 0x0011, 0x0080,
    0x0082 and 0x00c0, the heartbeat's encoding field, and the `_netaudio-chan`
    TXT keys `rate` and `enc`.
  - Real packets from Dante Switcher's captures/dvs-rate-change.pcap (DVS,
    the Pulse 16 DX and Inferno), used as the fixtures in test_decoder.py.

Only Python's standard library is used.
"""

import struct

HEARTBEAT_PORT = 8708
HEARTBEAT_GROUP = "224.0.0.233"
INFO_PORT = 8702
INFO_GROUP = "224.0.0.231"
MDNS_PORT = 5353
MDNS_GROUP = "224.0.0.251"

HEADER = 32
RECORD = 24  # the info record (revision u16, opcode u16, ...) starts here

OP_NETWORK = 0x0011
OP_CLOCK = 0x0020
OP_RATE = 0x0080
OP_ENCODING = 0x0082
OP_PRODUCT = 0x00C0

_SERVICES = ("cmc", "arc", "dbc", "chan")


def decode(port, data):
    """Decode one passive Dante multicast payload received on `port`."""
    data = bytes(data)
    try:
        if port == HEARTBEAT_PORT:
            return _heartbeat(data)
        if port == INFO_PORT:
            return _info(data)
        if port == MDNS_PORT:
            return _mdns(data)
    except (IndexError, struct.error, UnicodeDecodeError, ValueError):
        return None
    return None


def _u16(data, at):
    return struct.unpack_from(">H", data, at)[0]


def _u32(data, at):
    return struct.unpack_from(">I", data, at)[0]


def _cstr(data, start, limit=64):
    """A NUL-terminated string at `start`; None when empty or out of range."""
    if start >= len(data):
        return None
    raw = data[start:start + limit].split(b"\0", 1)[0]
    text = raw.decode("utf-8", "replace").strip()
    return text or None


# Heartbeat, 224.0.0.233:8708 ------------------------------------------------

def _heartbeat(data):
    # As DantePackets.parseHeartbeat: the length field must equal the payload.
    if len(data) < HEADER or data[:2] != b"\xff\xfe" or _u16(data, 2) != len(data):
        return None
    out = {"kind": "heartbeat", "id": data[8:16].hex()}
    offset = HEADER
    while offset + 4 <= len(data):
        length = _u16(data, offset)
        if length < 4 or length % 4 or offset + length > len(data):
            return None
        if _u16(data, offset + 2) == 0x8003 and length >= 8:
            # [len][0x8003][sub len][content len][sub bytes][payload]; payload:
            # flows u16, 0, encoding u16, 0, rate u32, then per-flow latencies.
            payload = offset + 8 + _u16(data, offset + 4)
            if payload + 12 <= offset + length:
                out["encoding"] = _u16(data, payload + 4)
                out["rate"] = _u32(data, payload + 8)
        offset += length
    return out


# Device information, 224.0.0.231:8702 ----------------------------------------

def _info(data):
    if len(data) < HEADER or data[:2] != b"\xff\xff":
        return None
    # The length field is checked as an upper bound: Dante Switcher's clock
    # status fixtures are the leading bytes of longer packets.
    if _u16(data, 2) < len(data) or data[16:24] != b"Audinate" or data[RECORD] != 0x07:
        return None
    opcode = _u16(data, RECORD + 2)
    out = {"kind": "info", "id": data[8:16].hex(), "opcode": opcode}
    content = HEADER
    if opcode == OP_RATE or opcode == OP_ENCODING:
        # 0x0018, count u16, current u32, two words, then count values.
        if _u16(data, content) == 0x0018:
            count = _u16(data, content + 2)
            current = _u32(data, content + 4)
            values = [_u32(data, content + 16 + 4 * i) for i in range(min(count, (len(data) - content - 16) // 4))]
            if opcode == OP_RATE:
                out["rate"] = current
                out["rates"] = values
            else:
                out["encoding"] = current
                out["encodings"] = values
    elif opcode == OP_CLOCK:
        # Only the Pulse 16 DX's revision is evidenced; others carry the id alone.
        if _u16(data, RECORD) == 0x0731 and len(data) >= RECORD + 84:
            state = data[RECORD + 83]
            out["stratum"] = data[RECORD + 15]
            out["word_clock_state"] = state
            if state in (2, 3):
                out["locked"] = state == 3
    elif opcode == OP_NETWORK:
        # 0x0001, 0, 0, link speed u16 (Mb/s), 1, MAC [6], IPv4, netmask, gateway.
        if len(data) >= content + 24:
            out["link_mbps"] = _u16(data, content + 6)
            out["mac"] = ":".join("%02x" % b for b in data[content + 10:content + 16])
            out["ip"] = ".".join(str(b) for b in data[content + 16:content + 20])
    elif opcode == OP_PRODUCT:
        # Strings at fixed content offsets: board name at 8, manufacturer at
        # 0x2c, model name at 0xac.
        for key, at, limit in (("board", 8, 8), ("manufacturer", 0x2C, 64),
                               ("model", 0xAC, 64)):
            text = _cstr(data, content + at, limit)
            if text is not None:
                out[key] = text
    return out


# mDNS, 224.0.0.251:5353 ------------------------------------------------------

def _name(data, at):
    """Read a DNS name; returns (labels, offset after the name in place)."""
    labels = []
    end = None
    jumps = 0
    while True:
        length = data[at]
        if length & 0xC0 == 0xC0:
            if end is None:
                end = at + 2
            jumps += 1
            if jumps > 32:
                raise ValueError("name pointer loop")
            at = ((length & 0x3F) << 8) | data[at + 1]
            continue
        if length & 0xC0:
            raise ValueError("bad label")
        if length == 0:
            return labels, (end if end is not None else at + 1)
        label = data[at + 1:at + 1 + length]
        if len(label) != length:
            raise ValueError("short label")
        labels.append(label.decode("utf-8", "replace"))
        at += 1 + length


def _txt(rdata):
    out = {}
    at = 0
    while at < len(rdata):
        length = rdata[at]
        item = rdata[at + 1:at + 1 + length].decode("utf-8", "replace")
        at += 1 + length
        if "=" in item:
            key, value = item.split("=", 1)
            out.setdefault(key.lower(), value)
    return out


def _service(labels):
    """(instance, service) for <instance>._netaudio-<svc>._udp.local."""
    if (len(labels) >= 4 and labels[-1].lower() == "local"
            and labels[-2].lower() == "_udp"
            and labels[-3].lower().startswith("_netaudio-")):
        service = labels[-3].lower()[len("_netaudio-"):]
        if service in _SERVICES and len(labels) == 4:
            return labels[0], service
    return None


def _device(instance, service):
    # Channel instances are "<channel>@<device>"; the rest are the device.
    if service == "chan":
        return instance.split("@", 1)[1] if "@" in instance else None
    return instance


def _mdns(data):
    if len(data) < 12:
        return None
    flags = _u16(data, 2)
    if not flags & 0x8000:
        return None  # a query, not a response
    counts = struct.unpack_from(">4H", data, 4)
    at = 12
    for _ in range(counts[0]):
        _, at = _name(data, at)
        at += 4
    records = []
    for _ in range(counts[1] + counts[2] + counts[3]):
        labels, at = _name(data, at)
        rtype, _, ttl, rdlength = struct.unpack_from(">HHIH", data, at)
        at += 10
        rdata_at = at
        at += rdlength
        if at > len(data):
            raise ValueError("short record")
        records.append((labels, rtype, ttl, rdata_at, rdlength))

    devices = {}
    order = []
    hosts = {}
    for labels, rtype, ttl, rdata_at, rdlength in records:
        if rtype == 1 and rdlength == 4:
            hosts[".".join(labels).lower()] = ".".join(
                str(b) for b in data[rdata_at:rdata_at + 4])
            continue
        if rtype == 12:  # PTR: <service> -> <instance>.<service>
            target, _ = _name(data, rdata_at)
            found = _service(target)
        else:
            found = _service(labels)
        if not found:
            continue
        instance, service = found
        name = _device(instance, service)
        if not name:
            continue
        if name not in devices:
            devices[name] = {"services": set(), "ttls": [], "txt": {}, "target": None}
            order.append(name)
        entry = devices[name]
        entry["services"].add(service)
        entry["ttls"].append(ttl)
        if rtype == 16:
            entry["txt"].setdefault(service, _txt(data[rdata_at:rdata_at + rdlength]))
        elif rtype == 33 and entry["target"] is None:
            target, _ = _name(data, rdata_at + 6)
            entry["target"] = ".".join(target).lower()

    if not order:
        return None
    name = order[0]
    entry = devices[name]
    txt = entry["txt"]
    out = {"kind": "mdns", "name": name, "services": sorted(entry["services"])}
    cmc = txt.get("cmc", {})
    if cmc.get("id"):
        out["id"] = cmc["id"].lower()
    for key, source in (("model", "model"), ("manufacturer", "mf")):
        for service in ("cmc", "arc"):
            value = txt.get(service, {}).get(source)
            if value:
                out[key] = value
                break
    chan = txt.get("chan", {})
    for key, source in (("rate", "rate"), ("encoding", "enc")):
        if chan.get(source, "").isdigit():
            out[key] = int(chan[source])
    if entry["target"] and entry["target"] in hosts:
        out["ip"] = hosts[entry["target"]]
    if entry["ttls"] and all(ttl == 0 for ttl in entry["ttls"]):
        out["goodbye"] = True
    return out
