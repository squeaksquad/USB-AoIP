"""Unit tests for USB 32 x 32 (2026-12-11, applier and web 1.17.0): the host's
return selector and the Dante TX map at 32 entries. The device is 32 wide when
the owner's status says `usb 32`; a 32-entry map is then written as v=2 (for an
owner holding the v=2 header), a 16-entry one still as v=1. On a 16-wide device
a 32-entry map is refused. The web service reports `usb` and `high` / `direct`
under control.usbReturn / control.danteTx at 32 only.
Run from the repo root: python3 -m unittest web-control/test_usb32.py"""
import re
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_web as base                    # noqa: E402  (modules, so their TestCases are not collected twice)
import test_dante_apply as dante_tests     # noqa: E402
import test_monitor as monitor_tests       # noqa: E402

apply = dante_tests.apply_module
REPO = Path(__file__).resolve().parent.parent
IDENTITY = list(range(16))
WIDE = list(range(32))
RETURN_MARK = b"usb16x16 usb-return v1"
TX_MARK = b"usb16x16 dante-tx v1"


def return_status(wide=True, mapping="0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15",
                  high="16 17 18 19 20 21 22 23 24 25 26 27 28 29 30 31"):
    text = f"usb16x16 usb-return v1\nstate default\nmap {mapping}\ncapture 32\nclamped 0\nreason -\n"
    return text + (f"usb 32\nhigh {high}\n" if wide else "")


def tx_status(wide=True, mapping="0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15",
              direct="16 17 18 19 20 21 22 23 24 25 26 27 28 29 30 31"):
    text = f"usb16x16 dante-tx v1\nstate default\nmap {mapping}\nplayback 32\nclamped 0\nreason -\n"
    return text + (f"usb 32\ndirect {direct}\n" if wide else "")


class FormatTests(unittest.TestCase):
    def test_the_owner_headers_name_the_v2_files(self):
        """The two v=2 headers are literals in the owner (kHeaderV2), so in its binary."""
        self.assertIn('inline constexpr char kHeaderV2[] = "USB_RETURN v=2";',
                      (REPO / "dante/owner/usb_return.hpp").read_text())
        self.assertIn('inline constexpr char kHeaderV2[] = "DANTE_TX v=2";',
                      (REPO / "dante/owner/dante_tx.hpp").read_text())
        self.assertEqual((apply.USB_RETURN_V2_MARK, apply.DANTE_TX_V2_MARK), (b"USB_RETURN v=2", b"DANTE_TX v=2"))
        # The status lines the owner adds at 32, after the six a 16-channel reader knows.
        self.assertIn('text += "usb 32\\nhigh ";', (REPO / "dante/owner/usb_return.hpp").read_text())
        self.assertIn('text += "usb 32\\ndirect ";', (REPO / "dante/owner/dante_tx.hpp").read_text())

    def test_usb_return_v2_round_trip(self):
        mapping = [None, 31] + [5] * 14 + list(range(16))
        self.assertEqual(apply.check_usb_return_map(mapping, 32, 32), mapping, "duplicates allowed over 32")
        text = apply.render_usb_return(mapping)
        self.assertEqual(text, "USB_RETURN v=2\nmap - 31 " + " ".join(["5"] * 14) + " " +
                         " ".join(str(n) for n in range(16)) + "\n")
        self.assertEqual(apply.parse_usb_return(text), mapping)
        self.assertEqual(apply.render_usb_return(IDENTITY), "USB_RETURN v=1\nmap " + " ".join(map(str, IDENTITY)) + "\n",
                         "16 entries stay v=1, byte for byte")
        self.assertEqual(apply.check_usb_return_map(IDENTITY, 16, 32), IDENTITY, "16 entries on a 32-wide device")

    def test_usb_return_v2_refusals(self):
        with self.assertRaises(apply.Refused) as caught:
            apply.check_usb_return_map(WIDE, 32)
        self.assertIn("16 USB channels", str(caught.exception))
        for bad in (WIDE[:31], WIDE + [0], [32] + WIDE[1:], [True] + WIDE[1:], IDENTITY[:15]):
            with self.assertRaises(apply.Refused, msg=repr(bad)):
                apply.check_usb_return_map(bad, 32, 32)
        with self.assertRaises(apply.Refused):
            apply.check_usb_return_map([16] + WIDE[1:], 16, 32)

    def test_dante_tx_v2_round_trip(self):
        mapping = list(range(16)) + [None] * 15 + [31]
        self.assertEqual(apply.check_dante_tx_map(mapping, 32, 32), mapping)
        text = apply.render_dante_tx(mapping)
        self.assertEqual(text, "DANTE_TX v=2\nmap " + " ".join(str(n) for n in range(16)) + " " +
                         " ".join(["-"] * 15) + " 31\n")
        self.assertEqual(apply.parse_dante_tx(text), mapping)
        self.assertEqual(apply.render_dante_tx(IDENTITY), "DANTE_TX v=1\nmap " + " ".join(map(str, IDENTITY)) + "\n")
        self.assertIsNone(apply.parse_dante_tx("DANTE_TX v=2\nmap " + " ".join(["0"] + [str(n) for n in range(31)]) + "\n"),
                          "a duplicate across all 32 is invalid")

    def test_dante_tx_v2_refusals(self):
        with self.assertRaises(apply.Refused) as caught:
            apply.check_dante_tx_map(WIDE, 32)
        self.assertIn("16 USB channels", str(caught.exception))
        with self.assertRaises(apply.Refused) as caught:
            apply.check_dante_tx_map([0] + [None] * 15 + [0] + [None] * 15, 32, 32)
        self.assertIn("more than once", str(caught.exception), "unique across sources 1-32")
        for bad in (WIDE[:31], WIDE + [None], [32] + WIDE[1:]):
            with self.assertRaises(apply.Refused, msg=repr(bad)):
                apply.check_dante_tx_map(bad, 32, 32)

    def test_status_width(self):
        self.assertEqual(apply.status_usb_width(return_status(), RETURN_MARK), 32)
        self.assertEqual(apply.status_usb_width(return_status(wide=False), RETURN_MARK), 16)
        self.assertEqual(apply.status_usb_width(None, RETURN_MARK), 16)
        self.assertEqual(apply.status_usb_width(return_status(), TX_MARK), 16, "only the owner's own status counts")
        self.assertEqual(apply.status_usb_width(tx_status(), TX_MARK), 32)


class ApplierCase(dante_tests.DanteFixture):
    KIND = ""
    MARK = b""
    V2 = b""
    STATUS = ""
    STATE = ""

    def setUp(self):
        super().setUp()
        self.owner = Path(self.directory.name) / "owner"
        self.owner.write_bytes(b"owner\0" + self.MARK + b"\0" + self.V2 + b"\0")
        self.saved_owner = apply.DANTE_OWNER
        apply.DANTE_OWNER = self.owner
        self.path = self.env.state / self.KIND
        text = self.env.inferno.read_text()
        text = re.sub(r'RX_CHANNELS\s+"?\d+"?', 'RX_CHANNELS "32"', text)
        text = (re.sub(r'TX_CHANNELS\s+"?\d+"?', 'TX_CHANNELS "32"', text) if "TX_CHANNELS" in text
                else text.replace('RX_CHANNELS "32"', 'RX_CHANNELS "32"\n\tTX_CHANNELS "32"'))
        self.env.inferno.write_text(text)

    def tearDown(self):
        apply.DANTE_OWNER = self.saved_owner
        super().tearDown()

    def wide(self, on=True):
        status = return_status(on) if self.KIND == "usb-return" else tx_status(on)
        (self.env.run_dir / self.STATUS).write_text(status)


class UsbReturnApplierTests(ApplierCase):
    KIND, MARK, V2, STATUS = "usb-return", RETURN_MARK, b"USB_RETURN v=2", "usb-return.status"

    def test_32_entries_on_a_32_wide_device_write_v2(self):
        self.wide()
        mapping = list(range(16, 32)) + [None] * 8 + list(range(8))
        result = self.make().apply(self.request(kind="usb-return", map=mapping))
        self.assertEqual((result["state"], result["error"]), ("done", None))
        self.assertEqual(self.path.read_text(), apply.render_usb_return(mapping))
        self.assertTrue(self.path.read_text().startswith("USB_RETURN v=2\n"))
        self.assertEqual(result["usbReturn"], mapping)
        self.assertEqual(self.commands(), [])

    def test_16_entries_on_a_32_wide_device_write_v1(self):
        self.wide()
        result = self.make().apply(self.request(kind="usb-return", map=IDENTITY))
        self.assertEqual(result["state"], "done", result["error"])
        self.assertEqual(self.path.read_text(), "USB_RETURN v=1\nmap " + " ".join(map(str, IDENTITY)) + "\n")

    def test_32_entries_on_a_16_wide_device_are_refused(self):
        for status in (False, None):
            if status is False:
                self.wide(False)
            else:
                (self.env.run_dir / self.STATUS).unlink()
            result = self.make().apply(self.request(kind="usb-return", map=WIDE))
            self.assertEqual(result["state"], "refused")
            self.assertIn("16 USB channels", result["error"])
            self.assertFalse(self.path.exists())

    def test_an_owner_without_the_v2_header_is_refused(self):
        self.wide()
        self.owner.write_bytes(b"owner\0" + RETURN_MARK + b"\0")
        result = self.make().apply(self.request(kind="usb-return", map=WIDE))
        self.assertEqual(result["state"], "refused")
        self.assertIn("16-channel USB return files only", result["error"])
        self.assertFalse(self.path.exists())
        result = self.make().apply(self.request(kind="usb-return", map=IDENTITY))
        self.assertEqual(result["state"], "done", "16 entries still go to that owner")

    def test_a_linked_status_does_not_count(self):
        elsewhere = Path(self.directory.name) / "elsewhere"
        elsewhere.write_text(return_status())
        (self.env.run_dir / self.STATUS).symlink_to(elsewhere)
        result = self.make().apply(self.request(kind="usb-return", map=WIDE))
        self.assertEqual(result["state"], "refused")

    def test_check_and_a_profile_switch(self):
        self.wide()
        applier = self.make()
        self.assertIn("usb-return", applier.check_system(self.request(kind="usb-return", map=WIDE)))
        self.env.install("room", dante_tests.artifact())
        mapping = [None] * 16 + list(range(16))
        result = self.make().apply(self.request(profile="dante-room", expectedProfile="direct", usbReturn=mapping))
        self.assertEqual(result["state"], "done", result["error"])
        self.assertEqual(apply.parse_usb_return(self.path.read_text()), mapping)


class DanteTxApplierTests(ApplierCase):
    KIND, MARK, V2, STATUS = "dante-tx", TX_MARK, b"DANTE_TX v=2", "dante-tx.status"

    def test_32_entries_on_a_32_wide_device_write_v2(self):
        self.wide()
        mapping = [None] * 16 + list(range(16))
        result = self.make().apply(self.request(kind="dante-tx", map=mapping))
        self.assertEqual((result["state"], result["error"]), ("done", None))
        self.assertEqual(self.path.read_text(), "DANTE_TX v=2\nmap " + " ".join(["-"] * 16) + " " +
                         " ".join(map(str, range(16))) + "\n")
        self.assertEqual(result["danteTx"], mapping)

    def test_16_entries_on_a_32_wide_device_write_v1(self):
        self.wide()
        result = self.make().apply(self.request(kind="dante-tx", map=IDENTITY))
        self.assertEqual(result["state"], "done", result["error"])
        self.assertEqual(self.path.read_text(), "DANTE_TX v=1\nmap " + " ".join(map(str, IDENTITY)) + "\n")

    def test_duplicates_across_all_32_are_refused(self):
        self.wide()
        result = self.make().apply(self.request(kind="dante-tx", map=IDENTITY + [0] + [None] * 15))
        self.assertEqual(result["state"], "refused")
        self.assertIn("more than once", result["error"])

    def test_32_entries_on_a_16_wide_device_are_refused(self):
        self.wide(False)
        result = self.make().apply(self.request(kind="dante-tx", map=WIDE))
        self.assertEqual(result["state"], "refused")
        self.assertIn("16 USB channels", result["error"])
        with self.assertRaises(apply.Refused):
            self.make().check_system(self.request(kind="dante-tx", map=WIDE))

    def test_an_owner_without_the_v2_header_is_refused(self):
        self.wide()
        self.owner.write_bytes(b"owner\0" + TX_MARK + b"\0")
        result = self.make().apply(self.request(kind="dante-tx", map=WIDE))
        self.assertEqual(result["state"], "refused")
        self.assertIn("16-source Dante TX files only", result["error"])


class WebCase(monitor_tests.MonitorServerCase):
    def setUp(self):
        super().setUp()
        self.wide(32)

    def wide(self, usb):
        snap = self.web.Handler.collector._snapshot
        extra = {"usb": 32} if usb == 32 else {}
        snap["control"]["usbReturn"] = {"available": True, "reason": "", "map": IDENTITY, "danteRx": 32,
                                        "status": None, "endpoint": "/api/apply/usb-return", **extra}
        snap["control"]["danteTx"] = {"available": True, "reason": "", "map": IDENTITY, "danteTx": 32,
                                      "status": None, "endpoint": "/api/apply/dante-tx", **extra}
        snap["device"] = {"name": "USB-AoIP", "danteRx": 32, "danteTx": 32}


class WebRouteTests(WebCase):
    def queued(self, route, mapping):
        """Posts one map; returns the request queued and clears the inbox (one at a time)."""
        status, answer = self.post({"map": mapping}, route=route)
        self.assertEqual(status, 202, answer)
        [request] = self.requests()
        for path in self.inbox.glob("*.request"):
            path.unlink()
        return request

    def test_32_entry_maps_are_queued(self):
        self.assertEqual(self.queued("/api/apply/usb-return", WIDE)["map"], WIDE)
        tx = IDENTITY + [None] * 16
        self.assertEqual(self.queued("/api/apply/dante-tx", tx)["map"], tx)

    def test_16_entry_maps_still_go(self):
        for route in ("/api/apply/usb-return", "/api/apply/dante-tx"):
            self.assertEqual(self.queued(route, IDENTITY)["map"], IDENTITY)

    def test_bad_32_entry_maps_are_refused_here(self):
        for route, body in (("/api/apply/usb-return", {"map": WIDE[:31]}), ("/api/apply/usb-return", {"map": [32] + WIDE[1:]}),
                            ("/api/apply/dante-tx", {"map": IDENTITY + [0] + [None] * 15}),
                            ("/api/apply/dante-tx", {"map": WIDE + [None]})):
            status, answer = self.post(body, route=route)
            self.assertEqual(status, 400, (route, body, answer))
        self.wide(16)
        for route in ("/api/apply/usb-return", "/api/apply/dante-tx"):
            status, answer = self.post({"map": WIDE}, route=route)
            self.assertEqual(status, 400, answer)
            self.assertIn("16 USB channels", answer["error"])
        self.assertEqual(self.requests(), [])

    def test_a_preset_carries_32_entries(self):
        body = {"name": "Room", "artifact": dante_tests.artifact().decode("ascii"), "expectedProfile": "direct",
                "usbReturn": WIDE, "danteTx": IDENTITY + [None] * 16}
        status, answer = self.post(body, route="/api/apply/preset")
        self.assertEqual(status, 202, answer)
        [request] = self.requests()
        self.assertEqual((len(request["usbReturn"]), len(request["danteTx"])), (32, 32))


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
        self.web.DANTE_TX_FILE = self.root / "dante-tx"
        self.web.INFERNO_CONF = self.root / "inferno.conf"
        self.web.INFERNO_CONF.write_text('pcm.inferno {\n\tNAME "Studio"\n\tRX_CHANNELS "32"\n\tTX_CHANNELS "32"\n}\n')
        self.web.DANTE_OWNER = self.root / "owner"
        self.web.DANTE_OWNER.write_bytes(b"x" + RETURN_MARK + TX_MARK)
        self.web._owner_mark.clear()

    def tearDown(self):
        self.tmp.cleanup()

    def collect(self):
        self.web._stack["name"] = "dante"
        self.web.detect_stack = lambda: "dante"
        return self.web.Collector(self.root, self.root).collect_slow()["control"]

    def test_16_wide_adds_nothing(self):
        (self.web.DANTE_RUN_DIR / "usb-return.status").write_text(return_status(False))
        (self.web.DANTE_RUN_DIR / "dante-tx.status").write_text(tx_status(False))
        control = self.collect()
        self.assertEqual(set(control["usbReturn"]), {"available", "reason", "map", "danteRx", "status", "endpoint"})
        self.assertEqual(set(control["danteTx"]), {"available", "reason", "map", "danteTx", "status", "endpoint"})
        self.assertEqual(set(control["usbReturn"]["status"]), {"state", "map", "capture", "clamped", "reason"})
        self.assertEqual(set(control["danteTx"]["status"]), {"state", "map", "playback", "clamped", "reason"})

    def test_32_wide_without_a_file_is_the_identity(self):
        (self.web.DANTE_RUN_DIR / "usb-return.status").write_text(return_status())
        (self.web.DANTE_RUN_DIR / "dante-tx.status").write_text(tx_status())
        control = self.collect()
        ret, tx = control["usbReturn"], control["danteTx"]
        self.assertEqual((ret["usb"], ret["map"], ret["high"]), (32, IDENTITY, list(range(16, 32))))
        self.assertEqual((tx["usb"], tx["map"], tx["direct"]), (32, IDENTITY, list(range(16, 32))))
        self.assertEqual((ret["status"]["usb"], ret["status"]["high"]), (32, list(range(16, 32))))
        self.assertEqual((tx["status"]["usb"], tx["status"]["direct"]), (32, list(range(16, 32))))

    def test_32_wide_reads_v2_and_v1_files(self):
        (self.web.DANTE_RUN_DIR / "usb-return.status").write_text(return_status(high=" ".join(["-"] * 16)))
        (self.web.DANTE_RUN_DIR / "dante-tx.status").write_text(tx_status(direct=" ".join(["-"] * 15) + " 31"))
        self.web.USB_RETURN_FILE.write_text(apply.render_usb_return([None] * 16 + list(range(16))))
        self.web.DANTE_TX_FILE.write_text(apply.render_dante_tx(list(range(16)) + [None] * 15 + [31]))
        control = self.collect()
        self.assertEqual((control["usbReturn"]["map"], control["usbReturn"]["high"]), ([None] * 16, IDENTITY))
        self.assertEqual((control["danteTx"]["map"], control["danteTx"]["direct"]), (IDENTITY, [None] * 15 + [31]))
        self.assertEqual(control["usbReturn"]["status"]["high"], [None] * 16)
        self.assertEqual(control["danteTx"]["status"]["direct"], [None] * 15 + [31])
        self.web.USB_RETURN_FILE.write_text(apply.render_usb_return(IDENTITY))
        self.web.DANTE_TX_FILE.write_text(apply.render_dante_tx(IDENTITY))
        control = self.collect()
        self.assertEqual(control["usbReturn"]["high"], [None] * 16, "a v=1 file leaves USB 17-32 silent")
        self.assertEqual(control["danteTx"]["direct"], [None] * 16, "a v=1 file leaves the direct sources unassigned")

    def test_the_two_readers_agree_on_v2_files(self):
        for mapping in (WIDE, [None] * 32, [5] * 16 + IDENTITY):
            text = apply.render_usb_return(mapping)
            self.assertEqual(self.web.parse_usb_return_map(text, sizes=(16, 32)), apply.parse_usb_return(text))
        for mapping in (WIDE, [None] * 32, IDENTITY[::-1] + [None] * 16):
            text = apply.render_dante_tx(mapping)
            self.assertEqual(self.web.parse_dante_tx_map(text, sizes=(16, 32)), apply.parse_dante_tx(text))


if __name__ == "__main__":
    unittest.main()
