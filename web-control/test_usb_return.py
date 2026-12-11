"""Unit tests for the host's return selector (Milestone D2): the applier's
usb-return kind, its usbReturn on a preset or profile switch and the refusal of
an artifact wider than the Dante receive side; the web service's
POST /api/apply/usb-return, control.usbReturn and device.danteRx in health,
and that an open-monitor visitor cannot reach the route.
Run from the repo root: python3 -m unittest web-control/test_usb_return.py"""
import json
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

CHANGE = base.CHANGE
apply = dante_tests.apply_module
REPO = Path(__file__).resolve().parent.parent
IDENTITY = list(range(16))
MARK = b"usb16x16 usb-return v1"


def status_text(state="applied", mapping="0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15", capture=32, clamped=0, reason="-"):
    return (f"usb16x16 usb-return v1\nstate {state}\nmap {mapping}\ncapture {capture}\n"
            f"clamped {clamped}\nreason {reason}\n")


class FormatTests(unittest.TestCase):
    def test_inferno_widths(self):
        self.assertEqual(apply.inferno_widths(None), (16, 16))
        self.assertEqual(apply.inferno_widths('\tRX_CHANNELS "32"\n\tTX_CHANNELS "16"\n'), (32, 16))
        self.assertEqual(apply.inferno_widths('RX_CHANNELS 8\nTX_CHANNELS "32"\n'), (8, 32))
        self.assertEqual(apply.inferno_widths('RX_CHANNELS "33"\n'), (16, 16), "out of range is ignored")
        self.assertEqual(apply.inferno_widths('# RX_CHANNELS "32"\n'), (16, 16), "a comment is not a key")
        installed = (REPO / "dante/config/asound-inferno-owner-usb-aoip-rate882.conf").read_text()
        self.assertEqual(apply.inferno_widths(installed), (16, 16))

    def test_map_check_and_render(self):
        self.assertEqual(apply.check_usb_return_map(IDENTITY, 16), IDENTITY)
        mapping = [31, None, 16, 16] + list(range(4, 16))
        self.assertEqual(apply.check_usb_return_map(mapping, 32), mapping, "duplicates and silence are allowed")
        text = apply.render_usb_return(mapping)
        self.assertEqual(text, "USB_RETURN v=1\nmap 31 - 16 16 4 5 6 7 8 9 10 11 12 13 14 15\n")
        self.assertEqual(apply.parse_usb_return(text), mapping)
        for bad in (None, [], IDENTITY[:15], IDENTITY + [0], [16] + IDENTITY[1:], [-1] + IDENTITY[1:],
                    [True] + IDENTITY[1:], ["0"] + IDENTITY[1:], [0.0] + IDENTITY[1:]):
            with self.assertRaises(apply.Refused, msg=repr(bad)):
                apply.check_usb_return_map(bad, 16)
        with self.assertRaises(apply.Refused):
            apply.check_usb_return_map([32] + IDENTITY[1:], 32)

    def test_the_file_is_what_the_owner_parses(self):
        """The owner's parser (usb_return.hpp) takes `USB_RETURN v=1` (or v=2) then one `map` of 16 (or 32)."""
        header = (REPO / "dante/owner/usb_return.hpp").read_text()
        self.assertIn('inline constexpr char kHeaderV1[] = "USB_RETURN v=1";', header)
        self.assertIn("line == kHeaderV1", header)
        self.assertIn('inline constexpr char kMark[] = "usb16x16 usb-return v1";', header)
        self.assertEqual(apply.USB_RETURN_LOADER_MARK, MARK)


class ApplierTests(dante_tests.DanteFixture):
    def setUp(self):
        super().setUp()
        self.owner = Path(self.directory.name) / "owner"
        self.owner.write_bytes(b"owner\0" + MARK + b"\0")
        self.saved_owner = apply.DANTE_OWNER
        apply.DANTE_OWNER = self.owner
        self.path = self.env.state / "usb-return"

    def tearDown(self):
        apply.DANTE_OWNER = self.saved_owner
        super().tearDown()

    def set_rx(self, width):
        text = self.env.inferno.read_text().replace('RX_CHANNELS "16"', f'RX_CHANNELS "{width}"')
        self.env.inferno.write_text(text)

    def test_usb_return_writes_the_file_and_restarts_nothing(self):
        self.set_rx(32)
        mapping = list(range(16, 32))
        applier = self.make()
        result = applier.apply(self.request(kind="usb-return", map=mapping))
        self.assertEqual((result["state"], result["error"]), ("done", None))
        self.assertEqual(self.path.read_text(), "USB_RETURN v=1\nmap 16 17 18 19 20 21 22 23 24 25 26 27 28 29 30 31\n")
        self.assertEqual(stat.S_IMODE(self.path.stat().st_mode), 0o644)
        self.assertEqual(result["usbReturn"], mapping)
        self.assertEqual(self.commands(), [], "nothing restarted")
        self.assertEqual([s["name"] for s in result["steps"]], ["validating", "writing"])
        self.assertIn("17 18", result["steps"][0]["detail"], "the receipt says the channels 1-based")

    def test_usb_return_is_refused_beyond_the_receive_side(self):
        result = self.make().apply(self.request(kind="usb-return", map=[16] + IDENTITY[1:]))
        self.assertEqual(result["state"], "refused")
        self.assertIn("0-15", result["error"])
        self.assertFalse(self.path.exists())

    def test_usb_return_needs_an_owner_with_the_selector(self):
        self.owner.write_bytes(b"an older owner")
        result = self.make().apply(self.request(kind="usb-return", map=IDENTITY))
        self.assertEqual(result["state"], "refused")
        self.assertIn("no USB return selector", result["error"])
        self.assertFalse(self.path.exists())

    def test_the_aes67_stack_refuses_it(self):
        with tempfile.TemporaryDirectory() as tmp:
            env = apply_tests.Env(tmp)
            applier = apply_tests.make(env, apply_tests.FakeRunner(env))
            result = applier.apply({"id": "0123456789", "kind": "usb-return", "map": IDENTITY, "requestedAt": time.time()})
            self.assertEqual(result["state"], "refused")
            self.assertIn("no Dante receive side", result["error"])

    def test_a_drain_goes_on_after_it(self):
        applier = self.make()
        for n, mapping in enumerate((IDENTITY, [None] * 16)):
            request = self.request(kind="usb-return", map=mapping)
            (self.env.inbox / f"{request['id']}.request").write_text(json.dumps(request))
        handled = applier.drain()
        self.assertEqual([r["state"] for r in handled], ["done", "done"])
        self.assertEqual(self.path.read_text(), "USB_RETURN v=1\nmap - - - - - - - - - - - - - - - -\n")

    def test_check_says_what_it_would_do(self):
        applier = self.make()
        self.assertIn("usb-return", applier.check_system(self.request(kind="usb-return", map=IDENTITY)))
        with self.assertRaises(apply.Refused):
            applier.check_system(self.request(kind="usb-return", map=[99] * 16))

    def test_a_profile_switch_carries_it_and_direct_leaves_it(self):
        self.env.install("room", dante_tests.artifact())
        mapping = [None] + IDENTITY[1:]
        result = self.make().apply(self.request(profile="dante-room", expectedProfile="direct", usbReturn=mapping))
        self.assertEqual(result["state"], "done", result["error"])
        self.assertEqual(apply.parse_usb_return(self.path.read_text()), mapping)
        before = self.path.read_bytes()
        result = self.make().apply(self.request(profile="direct", expectedProfile="dante-room", usbReturn=IDENTITY))
        self.assertEqual(result["state"], "done", result["error"])
        self.assertEqual(self.path.read_bytes(), before, "direct leaves the USB return alone")

    def test_a_bad_usb_return_refuses_the_switch_before_anything(self):
        self.env.install("room", dante_tests.artifact())
        result = self.make().apply(self.request(profile="dante-room", expectedProfile="direct", usbReturn=[40] * 16))
        self.assertEqual(result["state"], "refused")
        self.assertEqual(self.commands(), [])
        self.assertEqual(self.env.live(), "direct")
        self.assertFalse(self.path.exists())

    def test_an_artifact_wider_than_the_receive_side_is_refused(self):
        vector = (REPO / "dsp-compiler/fixtures/pinned-sources-vector.dsp").read_text()
        self.assertEqual(apply.parse_artifact(vector)["inputsNet"], 16)
        wide = vector.replace("inputs usb 16 net 16 ext 0", "inputs usb 16 net 32 ext 0")
        self.assertEqual(apply.parse_artifact(wide)["inputsNet"], 32)
        applier = self.make()
        stats = apply.parse_artifact(wide)
        with mock.patch.object(apply, "binary_knows_monitor", lambda path: True), \
                mock.patch.object(apply, "binary_knows_sources", lambda path: True):
            with self.assertRaises(apply.Refused) as caught:
                applier.check_monitor_engine(stats)
            self.assertIn("reads 32 Dante inputs and this device receives 16", str(caught.exception))
            self.set_rx(32)
            applier.check_monitor_engine(stats)   # fits now


class WebCase(monitor_tests.MonitorServerCase):
    def setUp(self):
        super().setUp()
        self.set_return(True)

    def set_return(self, available, rx=32, reason=""):
        snap = self.web.Handler.collector._snapshot
        snap["control"]["usbReturn"] = {"available": available, "reason": reason, "map": IDENTITY, "danteRx": rx,
                                        "status": None, "endpoint": "/api/apply/usb-return"}
        snap["device"] = {"name": "USB-AoIP", "danteRx": rx, "danteTx": 16}


class WebRouteTests(WebCase):
    def test_a_map_is_queued(self):
        mapping = [31, None] + list(range(2, 16))
        status, answer = self.post({"map": mapping}, route="/api/apply/usb-return")
        self.assertEqual(status, 202, answer)
        self.assertEqual(answer["kind"], "usb-return")
        [request] = self.requests()
        self.assertEqual((request["kind"], request["map"]), ("usb-return", mapping))
        self.assertIsNone(request["expectedProfile"])

    def test_bad_maps_are_refused_here(self):
        for body in ({}, {"map": IDENTITY[:15]}, {"map": [32] + IDENTITY[1:]}, {"map": [True] + IDENTITY[1:]},
                     {"map": IDENTITY, "other": 1}, {"map": "0 1 2"}):
            status, answer = self.post(body, route="/api/apply/usb-return")
            self.assertEqual(status, 400, (body, answer))
        self.set_return(True, rx=16)
        status, _ = self.post({"map": [16] + IDENTITY[1:]}, route="/api/apply/usb-return")
        self.assertEqual(status, 400, "beyond a 16-wide receive side")
        self.assertEqual(self.requests(), [])

    def test_refused_without_an_engine_or_on_aes67(self):
        self.set_return(False, reason="The installed audio engine has no USB return selector")
        status, answer = self.post({"map": IDENTITY}, route="/api/apply/usb-return")
        self.assertEqual(status, 409)
        self.assertIn("no USB return selector", answer["error"])
        self.web._stack["name"] = "aes67"
        self.set_return(True)
        status, _ = self.post({"map": IDENTITY}, route="/api/apply/usb-return")
        self.assertEqual(status, 409)
        self.assertEqual(self.requests(), [])

    def test_the_route_is_gated(self):
        status, _ = self.post({"map": IDENTITY}, route="/api/apply/usb-return", headers={"Content-Type": "application/json"})
        self.assertEqual(status, 403, "no X-USB-AoIP header")
        status, _ = self.post({"map": IDENTITY}, route="/api/apply/usb-return", auth=False)
        self.assertEqual(status, 401, "not signed in")
        self.assertEqual(self.requests(), [])

    def test_open_monitor_cannot_reach_it(self):
        self.web.Handler.open_monitor = True
        try:
            status, _ = self.post({"map": IDENTITY}, route="/api/apply/usb-return", auth=False)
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
        self.web.USB_RETURN_FILE = self.root / "usb-return"
        self.web.INFERNO_CONF = self.root / "inferno.conf"
        self.web.INFERNO_CONF.write_text('pcm.inferno {\n\tNAME "Studio"\n\tRX_CHANNELS "32"\n\tTX_CHANNELS "16"\n}\n')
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
        self.assertEqual(slow["device"]["danteRx"], 32)
        self.assertEqual(slow["device"]["danteTx"], 16)
        control = slow["control"]["usbReturn"]
        self.assertEqual((control["available"], control["map"], control["danteRx"], control["endpoint"]),
                         (False, IDENTITY, 32, "/api/apply/usb-return"))
        self.assertIn("no USB return selector", control["reason"])
        self.web.DANTE_OWNER.write_bytes(b"x" + MARK)
        self.web._owner_mark.clear()
        control = self.collect()["control"]["usbReturn"]
        self.assertTrue(control["available"], control)
        self.assertIsNone(control["status"])

    def test_the_file_and_the_status_are_read(self):
        (self.web.DANTE_RUN_DIR / "usb-return.status").write_text(status_text("clamped", "- 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15",
                                                                              capture=16, clamped=1))
        self.web.USB_RETURN_FILE.write_text("USB_RETURN v=1\nmap 20 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15\n")
        control = self.collect()["control"]["usbReturn"]
        self.assertTrue(control["available"], "a status from the owner says it knows the selector")
        self.assertEqual(control["map"], [20] + IDENTITY[1:])
        self.assertEqual(control["status"], {"state": "clamped", "map": [None] + IDENTITY[1:], "capture": 16,
                                             "clamped": 1, "reason": ""})

    def test_a_foreign_status_is_ignored(self):
        (self.web.DANTE_RUN_DIR / "usb-return.status").write_text("something else\nstate applied\n")
        self.assertIsNone(self.collect()["control"]["usbReturn"]["status"])
        self.assertIsNone(self.web.parse_usb_return_status(status_text("unknown")))

    def test_the_two_readers_of_the_inferno_widths_agree(self):
        dante_apply = dante_tests.apply_module
        for text in (None, 'RX_CHANNELS "32"\n', 'RX_CHANNELS 8\nTX_CHANNELS "32"\n', 'RX_CHANNELS "40"\n'):
            self.assertEqual(self.web.inferno_widths(text), dante_apply.inferno_widths(text), text)

    def test_aes67(self):
        control = self.collect("aes67")["control"]["usbReturn"]
        self.assertFalse(control["available"])
        self.assertEqual(control["map"], IDENTITY)


if __name__ == "__main__":
    unittest.main()
