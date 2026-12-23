#!/usr/bin/env python3
"""Tests for usb-empty-read.py and usb-empty-trace.sh on made-up trace text and
a stand-in tracefs. No Pi, root or audio access.

  python3 -I test_usb_empty_read.py
"""
import importlib.util
import os
import subprocess
import tempfile
import unittest
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("usb_empty_read", os.path.join(HERE, "usb-empty-read.py"))
read = importlib.util.module_from_spec(spec)
spec.loader.exec_module(read)


def line(t, event, detail, task="<idle>-0"):
    return f"{task:>23} [000] d.h1. {t:.6f}: {event}: {detail}"


def usb(t, event, status=0, req="aa", ep="ep1in", length=576):
    return line(t, event, f"{ep}: req {req} length {0 if status else length}/{length} sgs 0/0 stream 0 zsI status {status} --> 0")


def packet(t, refill=10e-6, **kw):
    return [line(t - 3e-6, "irq_handler_entry", "irq=34 name=1000480000.usb"),
            usb(t, "usb_gadget_giveback_request", **kw), usb(t + refill, "usb_ep_queue", -115, **kw),
            line(t + refill + 2e-6, "irq_handler_exit", "irq=34 ret=handled")]


def steady(n=600, start=100.0):
    return [l for i in range(n) for l in packet(start + i * 125e-6)], start + n * 125e-6


class ReadTests(unittest.TestCase):
    def test_late_completion_is_measured(self):
        lines, t = steady()
        lines += [line(t - 20e-6, "irq_handler_entry", "irq=108 name=eth0"),
                  line(t + 85e-6, "irq_handler_exit", "irq=108 ret=handled")]
        lines += packet(t + 90e-6)
        lines.append(usb(t + 250e-6, "usb_gadget_giveback_request", -61))
        c = read.capture(read.events("\n".join(lines)))
        self.assertTrue(c["found"])
        self.assertAlmostEqual(c["late"] * 1e6, 90, delta=2)
        self.assertLess(c["late_max"] * 1e6, 2)
        self.assertAlmostEqual(c["gap"] * 1e6, 160, delta=2)
        self.assertEqual(c["longest"][0][2], "irq eth0")

    def test_slow_refill_is_measured(self):
        lines, t = steady()
        lines += packet(t, refill=110e-6)
        lines.append(usb(t + 250e-6, "usb_gadget_giveback_request", -61))
        c = read.capture(read.events("\n".join(lines)))
        self.assertAlmostEqual(c["late"] * 1e6, 0, delta=2)
        self.assertAlmostEqual(c["refill"] * 1e6, 110, delta=2)
        self.assertAlmostEqual(c["refill_median"] * 1e6, 10, delta=2)

    def test_open_is_skipped(self):
        lines, t = steady(20)
        lines.append(usb(t, "usb_gadget_giveback_request", -61))
        self.assertIsNone(read.capture(read.events("\n".join(lines))))

    def test_other_endpoints_and_errors_do_not_count(self):
        text = "\n".join([usb(1, "usb_gadget_giveback_request", -61, ep="ep1out"),
                          usb(2, "usb_gadget_giveback_request", -61, ep="ep2in", length=4),
                          usb(3, "usb_gadget_giveback_request", -108),
                          usb(4, "usb_gadget_giveback_request", -61)])
        self.assertEqual(read.missed(read.events(text)), [4.0])

    def test_match(self):
        pairs, mac, pi = read.match([10.0, 50.0, 90.0], [10.3, 70.0, 90.1])
        self.assertEqual((len(pairs), mac, pi), (2, [70.0], [50.0]))

    def test_clock_offset(self):
        offset, moved = read.epoch_offset("start mono=100.0 epoch=1100.0\nend mono=200.0 epoch=1200.5\n")
        self.assertEqual((offset, moved), (1000.0, 0.5))


class ScriptTests(unittest.TestCase):
    def run_script(self, *args):
        with tempfile.TemporaryDirectory() as d:
            (Path(d) / "instances").mkdir()
            env = {**os.environ, "USB_EMPTY_TRACEFS": d, "USB_EMPTY_OUT": d + "/out", "USB_EMPTY_STOP": d + "/stop"}
            return subprocess.run(["bash", os.path.join(HERE, "usb-empty-trace.sh"), *args],
                                  capture_output=True, text=True, env=env)

    def test_bad_arguments_are_refused(self):
        for args in ([], ["light"], ["light", "5"], ["light", "7201"], ["full", "60", "21"], ["full", "x"], ["check", "1"]):
            self.assertEqual(self.run_script(*args).returncode, 2, args)

    def test_syntax(self):
        self.assertEqual(subprocess.run(["bash", "-n", os.path.join(HERE, "usb-empty-trace.sh")]).returncode, 0)


if __name__ == "__main__":
    unittest.main()
