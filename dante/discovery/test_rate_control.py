"""No network. Each fresh scan is supplied by a simulated set of devices."""
import unittest
from unittest.mock import Mock
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import rate_control as rc

LEADER = "0200000000010000"
OTHER = "0200000000020000"
ENV = {"USB_AOIP_DANTE_MANAGED": LEADER + " " + OTHER, "USB_AOIP_DANTE_CLOCK": "dante"}


def snapshot(leader=48000, follower=48000, local=96000):
    return {"address": "192.0.2.1", "leader": LEADER, "devices": [
        {"id": "pi", "ip": "192.0.2.1", "rate": local, "local": True},
        {"id": OTHER, "ip": "192.0.2.3", "rate": follower, "local": False},
        {"id": LEADER, "ip": "192.0.2.2", "rate": leader, "local": False},
        {"id": "excluded", "ip": "192.0.2.4", "rate": 44100, "local": False}]}


class RateTests(unittest.TestCase):
    def setUp(self):
        self.config = rc.policy(ENV)
        self.request = dict(rate=96000, leader=LEADER, devices=[LEADER, OTHER])
        self.send = Mock()
        self.ready = Mock()

    def sync(self, *scans):
        return rc.synchronize(self.config, self.request, Mock(side_effect=scans), self.send, self.ready)

    def test_frame(self):
        packet = rc.rate_frame(bytes.fromhex("020000000001"), 0x1282, 44100)
        self.assertEqual(packet.hex(), "ffff0028128200000200000000010000417564696e617465073e008100000064000000010000ac44")
        for rate in [0, True, 44100.0, 192000]:
            with self.assertRaises(ValueError):
                rc.rate_frame(bytes(6), 1, rate)

    def test_closed_by_default(self):
        for env in [{}, {**ENV, "USB_AOIP_DANTE_CLOCK": "madi"}, {**ENV, "USB_AOIP_DANTE_MANAGED": ""}]:
            self.config = rc.policy({**env, "USB_AOIP_DANTE_FOLLOW_USB": "1"})
            self.assertFalse(self.config["follow"])
            with self.assertRaises(ValueError):
                self.sync()
        self.send.assert_not_called()

    def test_no_unconfirmed_or_stale_targets(self):
        for field, value in [("devices", [OTHER]), ("rate", 88200), ("leader", OTHER), ("address", "1.2.3.4")]:
            original = self.request
            self.request = {**original, field: value}
            with self.assertRaises(ValueError):
                self.sync(snapshot())
            self.request = original
        for bad in [snapshot(None), snapshot(follower=None), {**snapshot(), "leader": OTHER}]:
            with self.assertRaises(ValueError):
                self.sync(bad)
        self.send.assert_not_called()

    def test_sync_order_and_fresh_verification(self):
        result = self.sync(snapshot(), snapshot(), snapshot(96000), snapshot(96000, 96000))
        self.assertTrue(result["ok"])
        self.assertEqual([c.args for c in self.send.call_args_list],
                         [("192.0.2.1", "192.0.2.2", 96000), ("192.0.2.1", "192.0.2.3", 96000)])
        self.assertEqual([r["status"] for r in result["results"]], ["verified", "verified"])

    def test_no_redundant_sends(self):
        self.assertTrue(self.sync(snapshot(96000, 96000))["ok"])
        self.send.assert_not_called()

    def test_leader_timeout_stops_followers(self):
        result = self.sync(*[snapshot()] * 4)
        self.assertFalse(result["ok"])
        self.assertEqual([r["status"] for r in result["results"]], ["unverified", "skipped"])
        self.send.assert_called_once()

    def test_partial_failure(self):
        self.send.side_effect = [None, OSError("failed")]
        result = self.sync(snapshot(), snapshot(96000))
        self.assertFalse(result["ok"])
        self.assertEqual([r["status"] for r in result["results"]], ["verified", "send failed"])

    def test_lost_ptp_before_followers(self):
        self.ready.side_effect = [None, ValueError("clock lost")]
        self.assertFalse(self.sync(snapshot(), snapshot(96000))["ok"])
        self.send.assert_called_once()

    def test_changed_address(self):
        moved = snapshot(96000)
        moved["devices"][1]["ip"] = "192.0.2.5"
        self.assertFalse(self.sync(snapshot(), moved)["ok"])
        self.send.assert_called_once()

    def test_follow_receipt(self):
        change = {"source": "usb", "from": 48000, "to": 96000}
        receipt = {"kind": "rate", "state": "done", "rate": change}
        self.assertEqual(rc.usb_event(receipt), 96000)
        for patch in [{"state": "rolled-back"}, {"kind": "profile"}, {"rate": {**change, "source": "dante"}}]:
            self.assertIsNone(rc.usb_event({**receipt, **patch}))
