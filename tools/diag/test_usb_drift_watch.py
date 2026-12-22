#!/usr/bin/env python3
"""Tests for usb-drift-watch.py on the driver's own lines. No log, network or
audio access.

  python3 -I test_usb_drift_watch.py
"""
import importlib.util
import os
import tempfile
import unittest
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("usb_drift_watch", os.path.join(HERE, "usb-drift-watch.py"))
watch = importlib.util.module_from_spec(spec)
spec.loader.exec_module(watch)


def start(tag="1b41"):
    return f"-> [0x{tag}]:performStartIO startIO"


def made(tag, name="USB-AoIP", what="AUAInputTransferManager"):
    return f"    [0x{tag}]:logID {tag} created on root {name} for {what}"


def empty(total, tag="1be0"):
    return (f"   [0x{tag}]:AUAInputTransferManager_completeBlock block starting at frame 1328354905 "
            f"recieved 1 zero length transfers, zlpCount {total}")


def drift(ns, tag="1b41"):
    return f"   [0x{tag}]:AUAAudioDevice_updateTimeStamp ioDriftNS {ns} at sampleTime 372000"


class JudgeTests(unittest.TestCase):
    def setUp(self):
        self.judge = watch.Judge()

    def feed(self, *texts, now=0.0):
        return [r for t in texts for r in self.judge.feed(now, t)]

    def events(self, *texts, now=0.0):
        return [r["event"] for r in self.feed(*texts, now=now)]

    def test_bad_session_alerts_early_and_again(self):
        self.assertEqual(self.events(start(), made("1be0")), ["stream-open"])
        alerts = []
        for n in range(1, 51):
            for r in self.feed(empty(n), drift(20833 + n * 125000), now=n * 67.0):
                if r["event"] == "alert":
                    alerts.append((r["empties"], r["driftMs"]))
        self.assertEqual(alerts, [(16, 2.021), (32, 4.021), (48, 6.021)])

    def test_reopening_clears_it(self):
        self.feed(start(), made("1be0"), empty(20), drift(2520000))
        self.assertEqual(self.feed("-> [0x1b41]:performStopIO stopIO"),
                         [{"event": "stream-close", "driftMs": 2.52, "empties": 20}])
        self.assertFalse(self.judge.streaming)
        self.assertEqual(self.events(start(), made("1bf0")), ["stream-open"])
        self.assertEqual((self.judge.drift_ms, self.judge.empties), (0.0, 0))
        self.assertIn("alert", self.events(drift(2100000)))

    def test_burst_window(self):
        self.feed(start(), made("1be0"))
        self.assertEqual(self.events(empty(1), now=0), ["empty-packet"])
        self.assertEqual(self.events(empty(2), now=599), ["empty-packet"])
        self.assertEqual(self.events(empty(3), now=601), ["empty-packet"])
        self.assertEqual(self.events(empty(4), now=602), ["empty-packet", "burst"])

    def test_another_usb_device_is_ignored(self):
        self.feed(start(), made("1be0"))
        self.assertEqual(self.events(start("2a00"), made("2a01", "Fireface UC"), empty(9, "2a01"),
                                     drift(9000000, "2a00"), "-> [0x2a00]:performStopIO stopIO"), [])
        self.assertTrue(self.judge.streaming)
        self.assertEqual(self.judge.drift_ms, 0.0)

    def test_started_mid_stream(self):
        self.assertIsNone(self.judge.streaming)
        self.assertEqual(self.events(drift(5500042)), ["drift", "alert"])
        self.assertTrue(self.judge.streaming)
        self.assertEqual(self.judge.next_alert, 6.0)

    def test_jitter_is_not_recorded_and_negative_drift_alerts(self):
        self.feed(start(), made("1be0"), drift(20833))
        self.assertEqual(self.events(drift(20875)), [])
        self.assertEqual(self.events(drift(-2100000)), ["drift", "alert"])


class PlumbingTests(unittest.TestCase):
    def test_entry(self):
        line = '{"timestamp":"2026-12-21 23:14:22.204203-0500","eventMessage":"x"}'
        self.assertEqual(watch.entry(line), (1797912862.204203, "x"))
        for bad in ("Filtering the log data using ...", "{}", "[]", ""):
            self.assertIsNone(watch.entry(bad))

    def test_prune_takes_only_its_own_old_files(self):
        with tempfile.TemporaryDirectory() as d:
            recorder = watch.Recorder(Path(d))
            for name in ("drift-20260101.jsonl", "drift-notes.jsonl", "other.log"):
                Path(d, name).write_text("x")
                os.utime(Path(d, name), (0, 0))
            recorder.write({"event": "watch-start"})
            recorder.prune(watch.time.time())
            left = {p.name for p in Path(d).iterdir()}
            self.assertEqual(len(left), 3)
            self.assertNotIn("drift-20260101.jsonl", left)


if __name__ == "__main__":
    unittest.main()
