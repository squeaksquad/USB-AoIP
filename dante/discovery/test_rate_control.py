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
        self.sleep = Mock()
        return rc.synchronize(self.config, self.request, Mock(side_effect=scans), self.send, self.ready,
                              sleep=self.sleep)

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
        result = self.sync(*[snapshot()] * (1 + rc.VERIFY_SCANS))
        self.assertFalse(result["ok"])
        self.assertIn("Rate not confirmed by heartbeat", result["error"])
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

    def test_transient_misses_during_verify(self):
        missing = snapshot(96000)
        missing["devices"] = [d for d in missing["devices"] if d["id"] != LEADER]
        no_rate = snapshot(None)
        flap = {**snapshot(96000), "leader": OTHER}
        result = self.sync(snapshot(), missing, no_rate, flap, snapshot(96000),
                           missing, snapshot(96000, 96000))
        self.assertTrue(result["ok"], result)
        self.assertEqual([r["status"] for r in result["results"]], ["verified", "verified"])
        self.assertEqual(self.send.call_count, 2)

    def test_transient_until_timeout_reports_reason(self):
        flap = {**snapshot(96000), "leader": OTHER}
        result = self.sync(snapshot(), *[flap] * rc.VERIFY_SCANS)
        self.assertFalse(result["ok"])
        self.assertIn("PTP leader not matched", result["error"])
        # The leader's own heartbeat reached the rate; followers are never sent.
        self.assertEqual([r["status"] for r in result["results"]], ["verified", "skipped"])
        self.send.assert_called_once()

    def test_hard_failures_during_verify_are_immediate(self):
        def pi(rate=96000, ip="192.0.2.1"):
            s = snapshot()
            s["devices"][0].update(rate=rate, ip=ip)
            return s
        moved_pi = {**snapshot(), "address": "192.0.2.9"}
        for bad, text in [(moved_pi, "Pi address"), (pi(ip="192.0.2.9"), "Pi address"),
                          (pi(48000), "Pi rate changed")]:
            self.send.reset_mock()
            result = self.sync(snapshot(), bad)
            self.assertFalse(result["ok"])
            self.assertIn(text, result["error"])
            self.send.assert_called_once()
        # A verified leader that falls back while followers are checked.
        result = self.sync(snapshot(), snapshot(96000), snapshot(48000, 96000))
        self.assertFalse(result["ok"])
        self.assertIn("moved away", result["error"])

    def test_send_value_error_is_send_failed(self):
        self.send.side_effect = ValueError("Audio interface address changed")
        result = self.sync(snapshot())
        self.assertFalse(result["ok"])
        self.assertEqual([r["status"] for r in result["results"]], ["send failed", "skipped"])

    def test_ptp_settle_waits_out_brief_flap(self):
        self.ready.side_effect = [None, rc.NotSettled("not following"), rc.NotSettled("not following"),
                                  None, None]
        result = self.sync(snapshot(), snapshot(96000), snapshot(96000, 96000))
        self.assertTrue(result["ok"], result)
        self.assertEqual(self.sleep.call_count, 2)
        self.assertEqual(self.send.call_count, 2)

    def test_ptp_settle_gives_up(self):
        self.ready.side_effect = [None] + [rc.NotSettled("The Pi is not following the configured PTP leader")] * 100
        result = self.sync(snapshot(), snapshot(96000))
        self.assertFalse(result["ok"])
        self.assertIn("not following the configured PTP leader", result["error"])
        self.assertIn("not settled after 6 s", result["error"])
        self.send.assert_called_once()
        self.assertEqual(self.sleep.call_count, int(rc.SETTLE_SECONDS / rc.SETTLE_STEP))

    def test_follow_receipt(self):
        change = {"source": "usb", "from": 48000, "to": 96000}
        receipt = {"kind": "rate", "state": "done", "rate": change}
        self.assertEqual(rc.usb_event(receipt), 96000)
        for patch in [{"state": "rolled-back"}, {"kind": "profile"}, {"rate": {**change, "source": "dante"}}]:
            self.assertIsNone(rc.usb_event({**receipt, **patch}))

    def test_follow_page_receipt(self):
        change = {"source": "page", "from": 48000, "to": 88200}
        receipt = {"kind": "rate", "state": "done", "rate": change}
        self.assertEqual(rc.usb_event(receipt), 88200)
        for patch in [{"state": "rolled-back"}, {"state": "refused"}, {"state": "failed"}, {"kind": "profile"},
                      {"rate": {**change, "to": 48000}}, {"rate": {**change, "to": 32000}},
                      {"rate": {**change, "source": "elsewhere"}}, {"rate": {**change, "source": None}}, {"rate": None}]:
            self.assertIsNone(rc.usb_event({**receipt, **patch}), patch)
