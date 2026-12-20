"""Opt-in hardware Dante rate sync. The Pi's own endpoint is the rate authority."""
import ipaddress
import re
import secrets
import socket
import struct
import time
from pathlib import Path

RATES = (44100, 48000, 88200, 96000)
ID = re.compile(r"[0-9a-f]{16}")
VERIFY_SCANS = 5      # about 20 s of 4 s heartbeat windows, Dante Switcher's timeout
SETTLE_SECONDS = 6.0  # PTP may leave Slave briefly while the leader changes band
SETTLE_STEP = 0.5


class NotSettled(ValueError):
    """ready(): a transient PTP state worth waiting out, not a hard refusal."""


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


def synchronize(config, body, scan, send, ready, sleep=None,
                settle=SETTLE_SECONDS, step=SETTLE_STEP, scans=VERIFY_SCANS):
    """No retries of writes. Verify by fresh heartbeats, including after a partial failure."""
    validate_request(config, body)
    sleep = sleep or time.sleep
    rate, leader, ids = body["rate"], body["leader"], body["devices"]
    first = scan()
    targets = check_scan(first, body)
    source = first["address"]
    results = {key: {"id": key, "status": "unchanged" if row["rate"] == rate else "pending",
                     "rate": row["rate"]} for key, row in targets.items()}

    def settled():
        # Only NotSettled is waited out; any other refusal stands at once.
        tries = max(1, int(settle / step) + 1) if step > 0 else 1
        for attempt in range(tries):
            try:
                return ready()
            except NotSettled as error:
                if attempt == tries - 1:
                    raise NotSettled(f"{error} (not settled after {settle:g} s)") from None
                sleep(step)

    def observe(fresh):
        """One fresh scan. Raises only on a hard change; returns the transient
        reason the group is not yet confirmed, or "" once it is."""
        if fresh.get("address") != source:
            raise ValueError("Pi address changed during sync")
        rows = fresh.get("devices") or []
        local = [d for d in rows if d.get("local")]
        if len(local) > 1 or (local and local[0].get("ip") != source):
            raise ValueError("Pi address changed during sync")
        if local and local[0].get("rate") != rate:
            raise ValueError("The Pi rate changed during sync")
        waiting = "" if local else "Pi heartbeat missing"
        if fresh.get("leader") != leader:
            waiting = waiting or "PTP leader not matched yet"
        for key in ids:
            matches = [d for d in rows if d.get("id") == key]
            if not matches:
                waiting = waiting or f"{key} heartbeat missing"
                continue
            if len(matches) != 1 or matches[0].get("local"):
                raise ValueError(f"{key} is duplicated or local")
            row = matches[0]
            if row.get("ip") != targets[key]["ip"]:
                raise ValueError("Device address changed during sync")
            if row.get("rate") not in RATES:
                waiting = waiting or f"{key} rate missing"
                continue
            item = results[key]
            item["rate"] = row["rate"]
            if item["status"] == "sent" and row["rate"] == rate:
                item["status"] = "verified"
            elif item["status"] in ("verified", "unchanged") and row["rate"] != rate:
                raise ValueError(f"{key} moved away from the target rate")
        return waiting

    def verify(keys):
        # The scanner opens new sockets after the write. A previous heartbeat
        # cannot acknowledge a new rate. A missed heartbeat window or a brief
        # leader flap while devices switch is waited out; a changed address,
        # a changed Pi rate or a confirmed device moving away stops at once.
        last = "no scan"
        for _ in range(scans):
            last = observe(scan())
            if not last and all(results[k]["status"] in ("verified", "unchanged") for k in keys):
                return
            last = last or "target rate not reported yet"
        raise ValueError(f"Rate not confirmed by heartbeat ({last})")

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
                settled()
                try:
                    send(source, targets[key]["ip"], rate)
                except (OSError, ValueError):
                    results[key]["status"] = "send failed"
                    raise
                results[key]["status"] = "sent"
                sent = True
            if sent:
                verify(group)
        settled()
        return {"ok": True, "results": list(results.values())}
    except (OSError, ValueError) as error:
        for item in results.values():
            if item["status"] == "pending":
                item["status"] = "skipped"
            elif item["status"] == "sent":
                item.update(status="unverified", rate=None)
        return {"ok": False, "error": str(error), "results": list(results.values())}


def usb_event(receipt):
    """Only a completed USB- or page-origin change, never a rollback or Dante echo.
    A page change (the operator's switcher on the web UI) moves the endpoint and
    asks the Mac to follow; the managed Dante devices follow it the same way."""
    change = receipt.get("rate") or {}
    if (receipt.get("state") == "done" and receipt.get("kind") == "rate"
            and change.get("source") in ("usb", "page") and change.get("to") in RATES
            and change.get("from") != change["to"]):
        return change["to"]
    return None
