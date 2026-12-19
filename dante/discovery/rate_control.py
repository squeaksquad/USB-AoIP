"""Opt-in hardware Dante rate sync. The Pi's own endpoint is the rate authority."""
import ipaddress
import re
import secrets
import socket
import struct
from pathlib import Path

RATES = (44100, 48000, 88200, 96000)
ID = re.compile(r"[0-9a-f]{16}")


def policy(env):
    # Nothing in the HTTP request can arm the sender or choose its destinations.
    devices = env.get("USB_AOIP_DANTE_MANAGED", "").lower().split()
    valid = (1 <= len(devices) <= 64 and len(set(devices)) == len(devices)
             and all(ID.fullmatch(key) for key in devices))
    reason = ""
    if env.get("USB_AOIP_DANTE_CLOCK") != "dante":
        reason = "Preview only. Keep rate control off while the leader uses MADI or another external clock."
    elif not valid:
        reason = "Configure unique hardware IDs, starting with the PTP leader."
    return {"enabled": not reason, "reason": reason, "managed": devices if valid else [],
            "follow": not reason and env.get("USB_AOIP_DANTE_FOLLOW_USB") == "1"}


def rate_frame(mac, sequence, rate):
    """Dante Switcher hardware sample-rate record, verified against its capture."""
    if len(mac) != 6 or type(rate) is not int or rate not in RATES:
        raise ValueError("Invalid controller address or rate")
    return struct.pack("!HHH2x6s2x8sHHIII", 0xffff, 40, sequence, mac,
                       b"Audinate", 0x073e, 0x0081, 100, 1, rate)


def send_rate(interface, source, destination, rate):
    from .discover import interface_address
    if interface_address(interface) != source:
        raise ValueError("Audio interface address changed")
    mac = bytes.fromhex((Path("/sys/class/net") / interface / "address").read_text().strip().replace(":", ""))
    packet = rate_frame(mac, secrets.randbelow(65535) + 1, rate)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sender:
        sender.bind((source, 0))
        sender.settimeout(0.25)
        if sender.sendto(packet, socket.MSG_DONTROUTE, (destination, 8700)) != len(packet):
            raise OSError("Short rate write")


def validate_request(config, body):
    if not config["enabled"]:
        raise ValueError(config["reason"])
    if (not isinstance(body, dict) or set(body) != {"rate", "leader", "devices"}
            or type(body["rate"]) is not int or body["rate"] not in RATES
            or body["devices"] != config["managed"] or body["leader"] != config["managed"][0]):
        raise ValueError("Rate or device selection is invalid. Scan again.")


def check_scan(scan, body):
    """Resolve the entire confirmed set before sending even the first packet."""
    if scan.get("leader") != body["leader"]:
        raise ValueError("The configured PTP leader is not active")
    rows = scan["devices"]
    local = [d for d in rows if d["local"]]
    if len(local) != 1 or local[0]["ip"] != scan["address"] or local[0]["rate"] != body["rate"]:
        raise ValueError("The Pi rate is missing or changed. Scan again.")
    targets = {}
    for key in body["devices"]:
        matches = [d for d in rows if d["id"] == key]
        if len(matches) != 1 or matches[0]["local"]:
            raise ValueError(f"{key} is missing, duplicated or local")
        row = matches[0]
        ip = ipaddress.IPv4Address(row["ip"])
        if (ip.is_multicast or ip.is_loopback or ip.is_unspecified or ip.is_reserved
                or sum(d["ip"] == row["ip"] for d in rows) != 1):
            raise ValueError(f"Invalid or shared address for {key}")
        if row["rate"] not in RATES:
            raise ValueError(f"Missing or unsupported rate for {key}")
        targets[key] = row
    return targets


def synchronize(config, body, scan, send, ready):
    """No retries of writes. Verify by fresh heartbeats, including after a partial failure."""
    validate_request(config, body)
    rate, leader, ids = body["rate"], body["leader"], body["devices"]
    first = scan()
    targets = check_scan(first, body)
    source = first["address"]
    results = {key: {"id": key, "status": "unchanged" if row["rate"] == rate else "pending",
                     "rate": row["rate"]} for key, row in targets.items()}

    def verify(keys):
        # The scanner opens new sockets after the write. A previous heartbeat
        # cannot acknowledge a new rate. Stop on a changed leader or USB rate.
        for _ in range(3):
            fresh = scan()
            rows = check_scan(fresh, body)
            if fresh["address"] != source or any(rows[k]["ip"] != targets[k]["ip"] for k in ids):
                raise ValueError("Device address changed during sync")
            for key, row in rows.items():
                item = results[key]
                item["rate"] = row["rate"]
                if item["status"] == "sent" and row["rate"] == rate:
                    item["status"] = "verified"
                elif item["status"] in ("verified", "unchanged") and row["rate"] != rate:
                    raise ValueError(f"{key} moved away from the target rate")
            if all(rows[k]["rate"] == rate for k in keys):
                return
        raise ValueError("Rate not confirmed by heartbeat")

    try:
        # In Dante-clock mode external word-clock validity is not PTP lock.
        # Require the Pi to be following the configured leader at each stage.
        for group in ([leader], ids[1:]):
            sent = False
            for key in group:
                if results[key]["status"] != "pending":
                    continue
                if results[key]["rate"] == rate:
                    results[key]["status"] = "unchanged"
                    continue
                ready()
                try:
                    send(source, targets[key]["ip"], rate)
                except OSError:
                    results[key]["status"] = "send failed"
                    raise
                results[key]["status"] = "sent"
                sent = True
            if sent:
                verify(group)
        ready()
        return {"ok": True, "results": list(results.values())}
    except (OSError, ValueError) as error:
        for item in results.values():
            if item["status"] == "pending":
                item["status"] = "skipped"
            elif item["status"] == "sent":
                item.update(status="unverified", rate=None)
        return {"ok": False, "error": str(error), "results": list(results.values())}


def usb_event(receipt):
    """Only a completed USB-origin change, never a rollback or Dante echo."""
    change = receipt.get("rate") or {}
    if (receipt.get("state") == "done" and receipt.get("kind") == "rate"
            and change.get("source") == "usb" and change.get("to") in RATES
            and change.get("from") != change["to"]):
        return change["to"]
    return None
