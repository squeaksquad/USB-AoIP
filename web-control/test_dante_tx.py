"""Unit tests for the Dante TX channel map: the applier's dante-tx kind,
its danteTx on a preset or profile switch (and rollback when a switch fails);
the web service's POST /api/apply/dante-tx, control.danteTx and device.danteTx
in health, and that an open-monitor visitor cannot reach the route.
Run from the repo root: python3 -m unittest web-control/test_dante_tx.py"""
import json
import re
import stat
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_web as base                    # noqa: E402  (modules, so their TestCases are not collected twice)
import test_dante_apply as dante_tests     # noqa: E402
import test_monitor as monitor_tests       # noqa: E402
import test_apply as apply_tests           # noqa: E402

apply = dante_tests.apply_module
REPO = Path(__file__).resolve().parent.parent
IDENTITY = list(range(16))
MARK = b"usb16x16 dante-tx v1"


def status_text(state="applied", mapping="0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15", playback=32, clamped=0, reason="-"):
    return (f"usb16x16 dante-tx v1\nstate {state}\nmap {mapping}\nplayback {playback}\n"
            f"clamped {clamped}\nreason {reason}\n")


class FormatTests(unittest.TestCase):
    def test_map_check_and_render(self):
        self.assertEqual(apply.check_dante_tx_map(IDENTITY, 16), IDENTITY)
        mapping = [31, None, 16, 17] + list(range(4, 16))
        self.assertEqual(apply.check_dante_tx_map(mapping, 32), mapping)
        text = apply.render_dante_tx(mapping)
        self.assertEqual(text, "DANTE_TX v=1\nmap 31 - 16 17 4 5 6 7 8 9 10 11 12 13 14 15\n")
        self.assertEqual(apply.parse_dante_tx(text), mapping)
        for bad in (None, [], IDENTITY[:15], IDENTITY + [0], [16] + IDENTITY[1:], [-1] + IDENTITY[1:],
                    [True] + IDENTITY[1:], ["0"] + IDENTITY[1:], [0.0] + IDENTITY[1:],
                    [1, 1] + list(range(2, 16))):
            with self.assertRaises(apply.Refused, msg=repr(bad)):
                apply.check_dante_tx_map(bad, 16)
        with self.assertRaises(apply.Refused):
            apply.check_dante_tx_map([32] + IDENTITY[1:], 32)
        self.assertIsNone(apply.parse_dante_tx("DANTE_TX v=1\nmap 1 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15\n"),
                          "duplicate transmit targets are invalid")

    def test_the_file_is_what_the_owner_parses(self):
        """The owner's parser (dante_tx.hpp) takes `DANTE_TX v=1` (or v=2) then one `map` of 16 (or 32)."""
        header = (REPO / "dante/owner/dante_tx.hpp").read_text()
        self.assertIn('inline constexpr char kHeaderV1[] = "DANTE_TX v=1";', header)
        self.assertIn("line == kHeaderV1", header)
        self.assertIn('inline constexpr char kMark[] = "usb16x16 dante-tx v1";', header)
        self.assertEqual(apply.DANTE_TX_LOADER_MARK, MARK)


class ApplierTests(dante_tests.DanteFixture):
    def setUp(self):
        super().setUp()
        self.owner = Path(self.directory.name) / "owner"
        self.owner.write_bytes(b"owner\0" + MARK + b"\0")
        self.saved_owner = apply.DANTE_OWNER
        apply.DANTE_OWNER = self.owner
        self.path = self.env.state / "dante-tx"

    def tearDown(self):
        apply.DANTE_OWNER = self.saved_owner
        super().tearDown()

    def set_tx(self, width):
        text = self.env.inferno.read_text()
        if "TX_CHANNELS" in text:
            text = re.sub(r'TX_CHANNELS\s+"?\d+"?', f'TX_CHANNELS "{width}"', text)
        else:
            text = text.replace('RX_CHANNELS "16"', f'RX_CHANNELS "16"\n\tTX_CHANNELS "{width}"')
        self.env.inferno.write_text(text)

    def test_dante_tx_writes_the_file_and_restarts_nothing(self):
        self.set_tx(32)
        mapping = list(range(16, 32))
        applier = self.make()
        result = applier.apply(self.request(kind="dante-tx", map=mapping))
        self.assertEqual((result["state"], result["error"]), ("done", None))
        self.assertEqual(self.path.read_text(), "DANTE_TX v=1\nmap 16 17 18 19 20 21 22 23 24 25 26 27 28 29 30 31\n")
        self.assertEqual(stat.S_IMODE(self.path.stat().st_mode), 0o644)
        self.assertEqual(result["danteTx"], mapping)
        self.assertEqual(self.commands(), [], "nothing restarted")
        self.assertEqual([s["name"] for s in result["steps"]], ["validating", "writing"])
        self.assertIn("17 18", result["steps"][0]["detail"], "the receipt says the channels 1-based")

    def test_dante_tx_refuses_beyond_the_transmit_side_and_duplicates(self):
        result = self.make().apply(self.request(kind="dante-tx", map=[16] + IDENTITY[1:]))
        self.assertEqual(result["state"], "refused")
        self.assertIn("0-15", result["error"])
        dup = self.make().apply(self.request(kind="dante-tx", map=[1, 1] + list(range(2, 16))))
        self.assertEqual(dup["state"], "refused")
        self.assertIn("more than once", dup["error"])
        self.assertFalse(self.path.exists())

    def test_dante_tx_needs_an_owner_with_the_map(self):
        self.owner.write_bytes(b"an older owner")
        result = self.make().apply(self.request(kind="dante-tx", map=IDENTITY))
        self.assertEqual(result["state"], "refused")
        self.assertIn("no Dante TX map", result["error"])
        self.assertFalse(self.path.exists())

    def test_the_aes67_stack_refuses_it(self):
        with tempfile.TemporaryDirectory() as tmp:
            env = apply_tests.Env(tmp)
            applier = apply_tests.make(env, apply_tests.FakeRunner(env))
            result = applier.apply({"id": "0123456789", "kind": "dante-tx", "map": IDENTITY, "requestedAt": time.time()})
            self.assertEqual(result["state"], "refused")
            self.assertIn("no Dante transmit side", result["error"])

    def test_a_drain_goes_on_after_it(self):
        applier = self.make()
        for mapping in (IDENTITY, [None] * 16):
            request = self.request(kind="dante-tx", map=mapping)
            (self.env.inbox / f"{request['id']}.request").write_text(json.dumps(request))
        handled = applier.drain()
        self.assertEqual([r["state"] for r in handled], ["done", "done"])
        self.assertEqual(self.path.read_text(), "DANTE_TX v=1\nmap - - - - - - - - - - - - - - - -\n")

    def test_check_says_what_it_would_do(self):
        applier = self.make()
        self.assertIn("dante-tx", applier.check_system(self.request(kind="dante-tx", map=IDENTITY)))
        with self.assertRaises(apply.Refused):
            applier.check_system(self.request(kind="dante-tx", map=[99] * 16))
        with self.assertRaises(apply.Refused):
            applier.check_system(self.request(kind="dante-tx", map=[0, 0] + list(range(2, 16))))

    def test_a_profile_switch_carries_it_and_rolls_back_on_failure(self):
        self.set_tx(32)
        self.env.install("room", dante_tests.artifact())
        mapping = [None] + IDENTITY[1:]
        result = self.make().apply(self.request(profile="dante-room", expectedProfile="direct", danteTx=mapping))
        self.assertEqual(result["state"], "done", result["error"])
        self.assertEqual(apply.parse_dante_tx(self.path.read_text()), mapping)
        before = self.path.read_bytes()
        result = self.make().apply(self.request(profile="direct", expectedProfile="dante-room", danteTx=IDENTITY))
        self.assertEqual(result["state"], "done", result["error"])
        self.assertEqual(self.path.read_bytes(), before, "direct switch leaves dante-tx alone")
        # Now fail the switch back to dante-room and confirm dante-tx is restored to `before`.
        nxt = [20] + IDENTITY[1:]
        with mock.patch.object(dante_tests.apply_module.DanteApplier, "switch_to", side_effect=["boom", None]):
            failed = self.make().apply(self.request(profile="dante-room", expectedProfile="direct", danteTx=nxt))
        self.assertEqual(failed["state"], "rolled-back")
        self.assertEqual(self.path.read_bytes(), before, "failed switch restores previous dante-tx")

    def test_a_bad_dante_tx_refuses_the_switch_before_anything(self):
        self.env.install("room", dante_tests.artifact())
        result = self.make().apply(self.request(profile="dante-room", expectedProfile="direct", danteTx=[40] * 16))
        self.assertEqual(result["state"], "refused")
        self.assertEqual(self.commands(), [])
        self.assertEqual(self.env.live(), "direct")
        self.assertFalse(self.path.exists())


class WebCase(monitor_tests.MonitorServerCase):
    def setUp(self):
        super().setUp()
        self.set_tx(True)

    def set_tx(self, available, tx=32, reason=""):
        snap = self.web.Handler.collector._snapshot
        snap["control"]["danteTx"] = {"available": available, "reason": reason, "map": IDENTITY, "danteTx": tx,
                                      "status": None, "endpoint": "/api/apply/dante-tx"}
        snap["device"] = {"name": "USB-AoIP", "danteRx": 16, "danteTx": tx}


class WebRouteTests(WebCase):
    def test_a_map_is_queued(self):
        mapping = [31, None] + list(range(2, 16))
        status, answer = self.post({"map": mapping}, route="/api/apply/dante-tx")
        self.assertEqual(status, 202, answer)
        self.assertEqual(answer["kind"], "dante-tx")
        [request] = self.requests()
        self.assertEqual((request["kind"], request["map"]), ("dante-tx", mapping))
        self.assertIsNone(request["expectedProfile"])

    def test_bad_maps_are_refused_here(self):
        for body in ({}, {"map": IDENTITY[:15]}, {"map": [32] + IDENTITY[1:]}, {"map": [True] + IDENTITY[1:]},
                     {"map": [1, 1] + list(range(2, 16))}, {"map": IDENTITY, "other": 1}, {"map": "0 1 2"}):
            status, answer = self.post(body, route="/api/apply/dante-tx")
            self.assertEqual(status, 400, (body, answer))
        self.set_tx(True, tx=16)
        status, _ = self.post({"map": [16] + IDENTITY[1:]}, route="/api/apply/dante-tx")
        self.assertEqual(status, 400, "beyond a 16-wide transmit side")
        self.assertEqual(self.requests(), [])

    def test_preset_carries_dante_tx_and_checks_bounds(self):
        artifact = dante_tests.artifact().decode("ascii")
        mapping = [31] + list(range(1, 16))
        body = {"name": "Room", "artifact": artifact, "expectedProfile": "direct", "danteTx": mapping}
        bad = {**body, "danteTx": [1, 1] + list(range(2, 16))}
        status, _ = self.post(bad, route="/api/apply/preset")
        self.assertEqual(status, 400)
        status, answer = self.post(body, route="/api/apply/preset")
        self.assertEqual(status, 202, answer)
        [req] = self.requests()
        self.assertEqual(req["danteTx"], mapping)

    def test_refused_without_an_engine_or_on_aes67(self):
        self.set_tx(False, reason="The installed audio engine has no Dante TX map")
        status, answer = self.post({"map": IDENTITY}, route="/api/apply/dante-tx")
        self.assertEqual(status, 409)
        self.assertIn("no Dante TX map", answer["error"])
        self.web._stack["name"] = "aes67"
        self.set_tx(True)
        status, _ = self.post({"map": IDENTITY}, route="/api/apply/dante-tx")
        self.assertEqual(status, 409)
        self.assertEqual(self.requests(), [])

    def test_the_route_is_gated(self):
        status, _ = self.post({"map": IDENTITY}, route="/api/apply/dante-tx", headers={"Content-Type": "application/json"})
        self.assertEqual(status, 403, "no X-USB-AoIP header")
        status, _ = self.post({"map": IDENTITY}, route="/api/apply/dante-tx", auth=False)
        self.assertEqual(status, 401, "not signed in")
        self.assertEqual(self.requests(), [])

    def test_open_monitor_cannot_reach_it(self):
        self.web.Handler.open_monitor = True
        try:
            status, _ = self.post({"map": IDENTITY}, route="/api/apply/dante-tx", auth=False)
            self.assertEqual(status, 401)
            self.assertEqual(self.requests(), [])
        finally:
            self.web.Handler.open_monitor = False


class WebHealthTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.web = base.load(base.make_spool(self.root), self.root / "aes67.conf")
        self.web.run = monitor_tests.MonitorHealthTests.systemctl("active")
        self.web.MONITOR_STATUS = self.root / "monitor.status"
        self.web.DANTE_RUN_DIR = self.root / "run"
        self.web.DANTE_RUN_DIR.mkdir()
        self.web.DANTE_TX_FILE = self.root / "dante-tx"
        self.web.INFERNO_CONF = self.root / "inferno.conf"
        self.web.INFERNO_CONF.write_text('pcm.inferno {\n\tNAME "Studio"\n\tRX_CHANNELS "16"\n\tTX_CHANNELS "32"\n}\n')
        self.web.DANTE_OWNER = self.root / "owner"
        self.web.DANTE_OWNER.write_bytes(b"older owner")
        self.web._owner_mark.clear()

    def tearDown(self):
        self.tmp.cleanup()

    def collect(self, stack="dante"):
        self.web._stack["name"] = stack
        self.web.detect_stack = lambda: stack
        return self.web.Collector(self.root, self.root).collect_slow()

    def test_device_widths_and_the_control(self):
        slow = self.collect()
        self.assertEqual(slow["device"]["danteRx"], 16)
        self.assertEqual(slow["device"]["danteTx"], 32)
        control = slow["control"]["danteTx"]
        self.assertEqual((control["available"], control["map"], control["danteTx"], control["endpoint"]),
                         (False, IDENTITY, 32, "/api/apply/dante-tx"))
        self.assertIn("no Dante TX map", control["reason"])
        self.web.DANTE_OWNER.write_bytes(b"x" + MARK)
        self.web._owner_mark.clear()
        control = self.collect()["control"]["danteTx"]
        self.assertTrue(control["available"], control)
        self.assertIsNone(control["status"])

    def test_the_file_and_the_status_are_read(self):
        (self.web.DANTE_RUN_DIR / "dante-tx.status").write_text(status_text("clamped", "- 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15",
                                                                             playback=16, clamped=1))
        self.web.DANTE_TX_FILE.write_text("DANTE_TX v=1\nmap 20 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15\n")
        control = self.collect()["control"]["danteTx"]
        self.assertTrue(control["available"], "a status from the owner says it knows the Dante TX map")
        self.assertEqual(control["map"], [20] + IDENTITY[1:])
        self.assertEqual(control["status"], {"state": "clamped", "map": [None] + IDENTITY[1:], "playback": 16,
                                             "clamped": 1, "reason": ""})

    def test_a_foreign_status_is_ignored(self):
        (self.web.DANTE_RUN_DIR / "dante-tx.status").write_text("something else\nstate applied\n")
        self.assertIsNone(self.collect()["control"]["danteTx"]["status"])
        self.assertIsNone(self.web.parse_dante_tx_status(status_text("unknown")))

    def test_aes67(self):
        control = self.collect("aes67")["control"]["danteTx"]
        self.assertFalse(control["available"])
        self.assertEqual(control["map"], IDENTITY)


if __name__ == "__main__":
    unittest.main()
