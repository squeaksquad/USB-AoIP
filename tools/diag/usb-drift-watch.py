#!/usr/bin/env python3
"""usb-drift-watch: warn before the Mac's USB driver drifts far enough to put
gaps in USB-AoIP playback, and record what both machines were doing.

2026-12-21: 50 empty (zero-length) packets from the Pi in 56 minutes each moved
usbaudiod's ioDriftNS by one 125 us microframe; as it passed about 5.4 ms, one
256-frame buffer, every buffer of the Mac's output had a silent gap. Reopening
the stream (a Pro Tools buffer size change) cleared it. Why the packets came is
not known: this tool collects the evidence for the next time.

  usb-drift-watch.py install      copy it to ~/Library/Application Support and
                                  run it at login (a LaunchAgent, no sudo)
  usb-drift-watch.py uninstall    stop and remove both; the logs stay
  usb-drift-watch.py status       is it running, and the newest records
  usb-drift-watch.py run          watch in the foreground
  usb-drift-watch.py replay START [END]   judge the stored log ("2026-12-21
                                  21:00:00"); prints, records and sends nothing
  usb-drift-watch.py test-notification

It only reads: the unified log, `ps`, and over SSH /proc and the owner's journal
on the Pi. It opens no audio device and changes nothing on either machine. The
Pi is read once per stream (two minutes in, for comparison), when empty packets
bunch up, and at an alert; never more than once in ten minutes, except that an
alert always gets its reading. Records are one JSON object a line in
~/Library/Logs/USB-AoIP/drift-YYYYMMDD.jsonl, kept 30 days. Process names are
recorded, never their arguments.
"""
import json
import os
import plistlib
import queue
import re
import shutil
import subprocess
import sys
import threading
import time
from collections import deque
from datetime import datetime
from pathlib import Path

LABEL = "com.bryandimaio.usb-drift-watch"
LOGS = Path.home() / "Library/Logs/USB-AoIP"
INSTALLED = Path.home() / "Library/Application Support/USB-AoIP/usb-drift-watch.py"
PLIST = Path.home() / f"Library/LaunchAgents/{LABEL}.plist"
KEEP_DAYS = 30
PI = "bdimaio@169.254.92.97"

ALERT_MS = 2.0            # below one 128-frame buffer (2.67 ms) and one of 256 (5.33 ms)
ALERT_STEP_MS = 2.0       # and again each time it has grown this much more
BURST, BURST_S = 3, 600   # this many empty packets in this long is worth a look at the Pi
PI_EVERY_S = 600
BASELINE_S = 120
SAMPLE_S = 60

PREDICATE = ('process == "usbaudiod" AND (eventMessage CONTAINS "zero length transfers"'
             ' OR eventMessage CONTAINS "ioDriftNS" OR eventMessage CONTAINS "created on root"'
             ' OR eventMessage CONTAINS "performStartIO startIO"'
             ' OR eventMessage CONTAINS "performStopIO stopIO")')

TAG = r"\[0x([0-9a-f]+)\]:"
START = re.compile(TAG + r"performStartIO startIO")
STOP = re.compile(TAG + r"performStopIO stopIO")
MADE = re.compile(r"logID ([0-9a-f]+) created on root (.+) for \S+$")
EMPTY = re.compile(TAG + r"AUAInputTransferManager_completeBlock .*rec\w+ (\d+) zero length transfers, zlpCount (\d+)")
DRIFT = re.compile(TAG + r"AUAAudioDevice_updateTimeStamp ioDriftNS (-?\d+)")


class Judge:
    """What the driver's lines mean. feed() returns the records one line makes;
    no clock, no I/O, so a stored log and a live one are judged alike.

    The driver tags lines with object ids. The ids a stream makes are named
    after their device; the device's own id is learned from the names that
    follow its start. An id never named is taken to be ours (the watcher
    started mid-stream)."""

    def __init__(self, device="USB-AoIP"):
        self.device = device
        self.names = {}
        self.starting = None
        self.streaming = None     # None: not known yet
        self.since = None
        self.reset()

    def reset(self):
        self.drift_ms = 0.0
        self.empties = 0
        self.next_alert = ALERT_MS
        self.recent = deque()

    def ours(self, tag):
        return self.names.get(tag, self.device) == self.device

    def begin(self, now):
        self.streaming, self.since = True, now
        self.reset()

    def feed(self, now, text):
        if m := START.search(text):
            self.starting = m[1]
            self.names.pop(m[1], None)
            return []
        if m := MADE.search(text):
            self.names[m[1]] = m[2]
            if self.starting is None:
                return []
            self.names[self.starting], self.starting = m[2], None
            if m[2] != self.device:
                return []
            self.begin(now)
            return [{"event": "stream-open"}]
        if m := STOP.search(text):
            if not self.ours(m[1]) or self.streaming is False:
                return []
            self.streaming = False
            return [{"event": "stream-close", "driftMs": self.drift_ms, "empties": self.empties}]
        if m := EMPTY.search(text):
            if not self.ours(m[1]):
                return []
            if not self.streaming:
                self.begin(now)
            self.empties = int(m[3])
            self.recent.append(now)
            while now - self.recent[0] > BURST_S:
                self.recent.popleft()
            out = [{"event": "empty-packet", "count": int(m[2]), "empties": self.empties, "driftMs": self.drift_ms}]
            if len(self.recent) >= BURST:
                out.append({"event": "burst", "inLast10Min": len(self.recent), "empties": self.empties})
            return out
        if m := DRIFT.search(text):
            if not self.ours(m[1]):
                return []
            if not self.streaming:
                self.begin(now)
            before, self.drift_ms = self.drift_ms, round(int(m[2]) / 1e6, 3)
            out = []
            if abs(self.drift_ms - before) >= 0.01:   # a sample is 0.021 ms; the rest is jitter
                out.append({"event": "drift", "driftMs": self.drift_ms, "empties": self.empties})
            if abs(self.drift_ms) >= self.next_alert:
                while self.next_alert <= abs(self.drift_ms):
                    self.next_alert += ALERT_STEP_MS
                out.append({"event": "alert", "driftMs": self.drift_ms, "empties": self.empties})
            return out
        return []


def entry(line):
    """(epoch seconds, message) of one `log --style ndjson` line, or None."""
    try:
        d = json.loads(line)
        return datetime.strptime(d["timestamp"], "%Y-%m-%d %H:%M:%S.%f%z").timestamp(), d["eventMessage"]
    except (ValueError, KeyError, TypeError):
        return None


class Recorder:
    def __init__(self, directory=LOGS):
        self.directory = directory
        self.lock = threading.Lock()
        directory.mkdir(parents=True, exist_ok=True)

    def write(self, record, now=None):
        stamp = datetime.fromtimestamp(now or time.time()).astimezone()
        row = {"time": stamp.isoformat(timespec="milliseconds"), **record}
        with self.lock, open(self.directory / f"drift-{stamp:%Y%m%d}.jsonl", "a") as f:
            f.write(json.dumps(row) + "\n")

    def prune(self, now):
        for path in self.directory.glob("drift-*.jsonl"):
            if re.fullmatch(r"drift-\d{8}\.jsonl", path.name) and now - path.stat().st_mtime > KEEP_DAYS * 86400:
                path.unlink()


def output(command, timeout, **kw):
    try:
        r = subprocess.run(command, capture_output=True, text=True, timeout=timeout, **kw)
        return r.stdout if r.returncode == 0 else f"failed ({r.returncode}): {r.stderr.strip()[:300]}"
    except (OSError, subprocess.SubprocessError) as error:
        return f"failed: {error}"


def mac_sample(top=10):
    rows = output(["/bin/ps", "-Aceo", "pcpu,comm", "-r"], 10).splitlines()[1:top + 1]
    return {"load": [round(x, 2) for x in os.getloadavg()], "top": [r.strip() for r in rows]}


PI_SCRIPT = r"""
date '+%F %T.%N %z'; uptime
echo '== interrupts, before'; cat /proc/interrupts; grep '^cpu' /proc/stat; cat /proc/softirqs
sleep 5
echo '== interrupts, 5 s later'; cat /proc/interrupts; grep '^cpu' /proc/stat; cat /proc/softirqs
echo '== threads'; ps -eLo psr,rtprio,pcpu,comm --sort=-pcpu | head -20
echo '== temperature'; cat /sys/class/thermal/thermal_zone0/temp; vcgencmd get_throttled 2>/dev/null
echo '== owner'; journalctl -u usb16x16-dante -n 12 --no-pager -o short-iso | cut -c1-900
echo '== services, 15 min'; journalctl -u usb16x16-web -u usb16x16-statime -u usb16x16-apply --since -15min --no-pager -o short-iso | cut -c1-240 | tail -40
echo '== kernel, 15 min'; journalctl -k --since -15min --no-pager -o short-iso | tail -20
"""


def pi_sample():
    return output(["/usr/bin/ssh", "-o", "BatchMode=yes", "-o", "ConnectTimeout=8",
                   "-o", "HostKeyAlias=audio-dev.local", PI, "bash -s"], 40, input=PI_SCRIPT).splitlines()


def notify(title, text):
    script = "on run argv\ndisplay notification (item 2 of argv) with title (item 1 of argv) sound name \"Submarine\"\nend run"
    return output(["/usr/bin/osascript", "-e", script, title, text], 15)


def alert_text(record):
    return (f"Drift {abs(record['driftMs']):.1f} ms after {record['empties']} empty packets. "
            "Change the Pro Tools buffer size and back at a good moment to clear it.")


def read_lines(lines):
    """`log stream` into the queue, started again if it ends."""
    while True:
        process = subprocess.Popen(["/usr/bin/log", "stream", "--level", "info", "--style", "ndjson",
                                    "--predicate", PREDICATE],
                                   stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, bufsize=1)
        for line in process.stdout:
            lines.put(line)
        process.wait()
        lines.put(None)
        time.sleep(10)


def run():
    judge, recorder, lines = Judge(), Recorder(), queue.Queue()
    recorder.prune(time.time())
    recorder.write({"event": "watch-start", "alertMs": ALERT_MS})
    threading.Thread(target=read_lines, args=(lines,), daemon=True).start()
    next_sample = 0.0
    last_pi = 0.0
    baseline_due = None

    def look_at_pi(why):
        nonlocal last_pi
        last_pi = time.time()
        threading.Thread(target=lambda: recorder.write({"event": "pi", "why": why, "lines": pi_sample()}),
                         daemon=True).start()

    while True:
        try:
            line = lines.get(timeout=5)
        except queue.Empty:
            line = ""
        now = time.time()
        if line is None:
            recorder.write({"event": "log-stream-ended"})
        elif line and (e := entry(line)):
            for record in judge.feed(*e):
                recorder.write(record, e[0])
                kind = record["event"]
                if kind == "stream-open":
                    baseline_due = now + BASELINE_S
                    recorder.prune(now)
                elif kind == "stream-close":
                    baseline_due = None
                elif kind == "empty-packet":
                    next_sample = 0.0
                elif kind == "burst" and now - last_pi >= PI_EVERY_S:
                    look_at_pi("burst")
                elif kind == "alert":
                    look_at_pi("alert")
                    failed = notify("USB-AoIP: audio gaps may be coming", alert_text(record))
                    if failed.strip():
                        recorder.write({"event": "notification-failed", "error": failed.strip()})
        if judge.streaming and now >= next_sample:
            next_sample = now + SAMPLE_S
            recorder.write({"event": "mac", "driftMs": judge.drift_ms, **mac_sample()})
        if judge.streaming and baseline_due and now >= baseline_due:
            baseline_due = None
            if now - last_pi >= PI_EVERY_S:
                look_at_pi("baseline")


def replay(start, end=None):
    judge = Judge()
    command = ["/usr/bin/log", "show", "--info", "--style", "ndjson", "--start", start, "--predicate", PREDICATE]
    if end:
        command += ["--end", end]
    with subprocess.Popen(command, stdout=subprocess.PIPE, text=True) as process:
        for line in process.stdout:
            if e := entry(line):
                for record in judge.feed(*e):
                    if record["event"] not in ("drift", "empty-packet"):
                        print(datetime.fromtimestamp(e[0]).strftime("%H:%M:%S"), json.dumps(record))
    return process.returncode


def domain():
    return f"gui/{os.getuid()}"


def loaded():
    return subprocess.run(["/bin/launchctl", "print", f"{domain()}/{LABEL}"], capture_output=True).returncode == 0


def stop_agent():
    subprocess.run(["/bin/launchctl", "bootout", f"{domain()}/{LABEL}"], capture_output=True)
    for _ in range(50):
        if not loaded():
            return
        time.sleep(0.1)


def install():
    INSTALLED.parent.mkdir(parents=True, exist_ok=True)
    LOGS.mkdir(parents=True, exist_ok=True)
    PLIST.parent.mkdir(parents=True, exist_ok=True)
    if Path(__file__).resolve() != INSTALLED.resolve():
        shutil.copyfile(__file__, INSTALLED)
    INSTALLED.chmod(0o755)
    PLIST.write_bytes(plistlib.dumps({
        "Label": LABEL, "ProgramArguments": ["/usr/bin/python3", "-I", str(INSTALLED), "run"],
        "RunAtLoad": True, "KeepAlive": True, "ThrottleInterval": 30, "ProcessType": "Background",
        "StandardOutPath": "/dev/null", "StandardErrorPath": str(LOGS / "watch-errors.log")}))
    stop_agent()
    subprocess.run(["/bin/launchctl", "bootstrap", domain(), str(PLIST)], check=True)
    print(f"installed and running; records in {LOGS}")


def uninstall():
    stop_agent()
    for path in (PLIST, INSTALLED):
        path.unlink(missing_ok=True)
    print(f"removed; records kept in {LOGS}")


def status():
    print("running" if loaded() else "not running")
    files = sorted(LOGS.glob("drift-*.jsonl"))
    for line in files[-1].read_text().splitlines()[-8:] if files else []:
        print(line[:240])


def main(argv):
    commands = {"install": install, "uninstall": uninstall, "status": status, "run": run,
                "test-notification": lambda: print(notify("USB-AoIP drift monitor", "Test: warnings will look like this.").strip() or "sent")}
    if len(argv) in (2, 3) and argv[0] == "replay":
        return replay(*argv[1:])
    if len(argv) != 1 or argv[0] not in commands:
        print(__doc__)
        return 2
    commands[argv[0]]()
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
