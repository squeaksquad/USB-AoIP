import json
import unittest
import socket
import threading

import test_monitor as monitor
from grid_monitor import Surface, decode, messages, names, session


class GridTests(monitor.MonitorServerCase):
    def setUp(self):
        super().setUp()
        self.write_status(monitor.v2_status())
        self.data = self.get()
        self.surface = Surface(self.data["effective"], self.data["topology"], {})

    def test_settings(self):
        body = {"enabled": True, "sources": ["usb", None, None, None], "outputs": []}
        self.web.Handler.open_monitor = True
        self.assertEqual(self.post(body, auth=False, route="/api/grid")[0], 401)
        self.assertEqual(self.post(body, route="/api/grid")[0], 200)
        self.assertEqual(json.loads(self.call("GET", "/api/grid")[2]), {"ok": True, **body})
        body["sources"][1] = "usb"
        self.assertEqual(self.post(body, route="/api/grid")[0], 400)

    def test_keys(self):
        for event in [(144, 32, 1), (144, 36, 1), (144, 39, 1), (177, 40, 0), (177, 40, 1)]:
            patch = self.surface.change(event)
            self.assertTrue(patch)
            self.assertEqual(self.post(patch)[0], 200)
        self.assertIsNone(self.surface.change((144, 39, 0)))
        self.assertNotIn("phones", self.surface.outputs)

    def test_keys_in_sum_mode(self):
        # When sum mode is on, pressing a source key toggles that source in/out without turning sum off.
        eff = dict(self.data["effective"],
                   sets={**self.data["effective"]["sets"],
                         "mains": {**self.data["effective"]["sets"]["mains"], "sum": True}},
                   sel={"mains": {"usb": 0.0}})
        summed = Surface(eff, self.data["topology"], {})
        # Key 2 (stage) is not selected -> adds it via select, leaving sum untouched.
        add_patch = summed.change((144, 33, 1))
        self.assertEqual(add_patch, {"set": "mains", "select": {"stage": True}})
        self.assertEqual(self.post(add_patch)[0], 200)
        # Key 1 (usb) is already selected -> removes it via select.
        rem_patch = summed.change((144, 32, 1))
        self.assertEqual(rem_patch, {"set": "mains", "select": {"usb": False}})
        self.assertEqual(self.post(rem_patch)[0], 200)

    def test_toggle_sum(self):
        on_patch = self.surface.toggle_sum()
        self.assertEqual(on_patch, {"set": "mains", "sum": True})
        self.assertEqual(self.post(on_patch)[0], 200)

        eff_on = dict(self.data["effective"],
                      sets={**self.data["effective"]["sets"],
                            "mains": {**self.data["effective"]["sets"]["mains"], "sum": True}})
        off_patch = Surface(eff_on, self.data["topology"], {}).toggle_sum()
        self.assertEqual(off_patch, {"set": "mains", "sum": False})
        self.assertEqual(self.post(off_patch)[0], 200)

        # v1 status without 'sum' key must not produce a sum patch.
        v1_row = {k: v for k, v in self.data["effective"]["sets"]["mains"].items() if k != "sum"}
        v1_eff = dict(self.data["effective"], sets={**self.data["effective"]["sets"], "mains": v1_row})
        self.assertIsNone(Surface(v1_eff, self.data["topology"], {}).toggle_sum())

    def test_floor(self):
        self.surface.row['levelDb'] = -96
        values = self.surface.feedback()
        self.assertEqual((values[73], values[75], values[82], values[72]), (96, 0, 1, 0))
        for cc in [0, 1, 2, 3]:
            self.assertEqual(self.surface.change((176, 40, cc))['levelDb'], max(-96, cc - 97))
        self.surface.row['levelDb'] = -48
        self.assertEqual(self.surface.feedback()[72], 64)

    def test_gain(self):
        self.surface.row['levelDb'] = -49
        values = self.surface.feedback()
        self.assertEqual((values[73], values[75], values[82]), (49, 0, 48))
        self.assertIsNone(self.surface.change((176, 40, 97)))
        self.assertEqual(self.surface.change((176, 40, 49)), {'set': 'mains', 'levelDb': -48})
        self.surface.row['levelDb'] = 0
        self.assertEqual(self.surface.change((176, 40, 98))['levelDb'], 0)

    def test_midi_session(self):
        # A full-duplex socket stands in for the raw MIDI device.
        stop = threading.Event()
        changes = []

        def apply(patch):
            changes.append(patch)
            stop.set()

        host, device = socket.socketpair()
        with host, device:
            device.settimeout(2)
            thread = threading.Thread(target=session, args=(host.fileno(), stop, lambda: self.surface, apply))
            thread.start()
            try:
                self.assertIn(bytes([176, 82, self.surface.feedback()[82]]), device.recv(4096))
                device.sendall(bytes([144, 39, 1, 144, 39, 0]))
                self.assertTrue(stop.wait(2))
                self.assertEqual(changes, [{"set": "mains", "dim": not self.surface.row["dim"]}])
            finally:
                stop.set()
                thread.join(2)

    def test_dim_hold_toggles_sum(self):
        # Holding Dim toggles sum on/off without toggling dim; releasing after the hold
        # (even across a label change to "SUM") must not toggle dim, and a subsequent tap still dims.
        stop = threading.Event()
        changed = threading.Event()
        changes = []
        state = {"sum": False, "dim": False}

        def make_surface():
            eff = dict(self.data["effective"],
                       sets={**self.data["effective"]["sets"],
                             "mains": {**self.data["effective"]["sets"]["mains"],
                                       "sum": state["sum"], "dim": state["dim"]}})
            return Surface(eff, self.data["topology"], {})

        def apply(patch):
            changes.append(patch)
            if "sum" in patch:
                state["sum"] = patch["sum"]
            if "dim" in patch:
                state["dim"] = patch["dim"]
            changed.set()

        host, device = socket.socketpair()
        with host, device:
            device.settimeout(2)
            thread = threading.Thread(
                target=session,
                args=(host.fileno(), stop, make_surface, apply),
                kwargs={"dim_hold": 0.15},
            )
            thread.start()
            try:
                self.assertIn(bytes([176, 82, make_surface().feedback()[82]]), device.recv(4096))

                # 1. Hold Dim -> toggles sum ON while held; release does not toggle dim.
                device.sendall(bytes([144, 39, 1]))
                self.assertTrue(changed.wait(1))
                self.assertEqual(changes, [{"set": "mains", "sum": True}])
                changed.clear()
                device.sendall(bytes([144, 39, 0]))
                self.assertFalse(changed.wait(0.2))

                # 2. Hold Dim again -> toggles sum OFF; Note Off (128) release clears hold cleanly.
                device.sendall(bytes([144, 39, 1]))
                self.assertTrue(changed.wait(1))
                self.assertEqual(changes[-1], {"set": "mains", "sum": False})
                changed.clear()
                device.sendall(bytes([128, 39, 0]))
                self.assertFalse(changed.wait(0.2))

                # 3. Quick tap of Dim -> toggles dim on release.
                device.sendall(bytes([144, 39, 1, 144, 39, 0]))
                self.assertTrue(changed.wait(1))
                self.assertEqual(changes[-1], {"set": "mains", "dim": True})
            finally:
                stop.set()
                thread.join(2)

    def test_unavailable_assignment(self):
        surface = Surface(self.data["effective"], self.data["topology"],
                          {"outputs": ["missing", "mains", None]})
        self.assertIsNone(surface.change((144, 36, 1)))
        self.assertEqual(surface.feedback()[71], 1)

    def test_summed_and_unassigned_sources(self):
        # Single source on key 1 -> CC 70 = 0, CC 83 = 0b0001, slot 4 empty; CC 70 precedes CC 83.
        fb = self.surface.feedback()
        self.assertEqual((fb[70], fb[83]), (0, 0b0001))
        keys = list(fb)
        self.assertLess(keys.index(70), keys.index(83))
        self.assertEqual(self.surface.labels[0][4], "")

        # Summed sources -> CC 70 = 4 (slot 4), CC 83 = 0b0011, concise "SUM" label.
        eff = dict(self.data["effective"], sel={"mains": {"stage": 0.0, "usb": 0.0}})
        summed = Surface(eff, self.data["topology"], {})
        sfb = summed.feedback()
        self.assertEqual((sfb[70], sfb[83]), (4, 0b0011))
        self.assertEqual(summed.labels[0][4], "SUM")

        # Sum mode active even with 1 source selected -> CC 70 = 4 ("SUM"), CC 83 = 0b0001.
        eff_sum1 = dict(self.data["effective"],
                        sets={**self.data["effective"]["sets"],
                              "mains": {**self.data["effective"]["sets"]["mains"], "sum": True}},
                        sel={"mains": {"usb": 0.0}})
        sum1 = Surface(eff_sum1, self.data["topology"], {})
        fb1 = sum1.feedback()
        self.assertEqual((fb1[70], fb1[83]), (4, 0b0001))
        self.assertEqual(sum1.labels[0][4], "SUM")

        # Four summed sources -> CC 70 = 4 ("SUM"), all 4 LEDs lit.
        topo = dict(self.data["topology"], sources=[
            {"id": f"s{i}", "label": f"Source{i}", "offer": ["mains"]} for i in range(4)
        ])
        eff4 = dict(self.data["effective"], sel={"mains": {f"s{i}": 0.0 for i in range(4)}})
        sum4 = Surface(eff4, topo, {})
        fb4 = sum4.feedback()
        self.assertEqual((fb4[70], fb4[83]), (4, 0b1111))
        self.assertEqual(sum4.labels[0][4], "SUM")

        # Single source not mapped to any of the 4 keys -> CC 70 = 4, CC 83 = 0, with its label.
        unmapped = Surface(self.data["effective"], self.data["topology"],
                           {"sources": ["stage", None, None, None]})
        ufb = unmapped.feedback()
        self.assertEqual((ufb[70], ufb[83]), (4, 0))
        self.assertEqual(unmapped.labels[0][4], "Computer")

        # Silent (no source selected) -> CC 70 = 127 ("--"), CC 83 = 0.
        silent = Surface(dict(self.data["effective"], sel={"mains": {}}), self.data["topology"], {})
        zfb = silent.feedback()
        self.assertEqual((zfb[70], zfb[83]), (127, 0))
        self.assertEqual(silent.labels[0][4], "")

    def test_session_resends_cc83_when_cc70_changes(self):
        # Going from key 1 alone (70=0, 83=1) to key 1 + unmapped source (70=4, 83=1)
        # must resend CC 83 after CC 70 so the VSN1R doesn't clear sm=0 for up to 1s.
        cfg = {"sources": ["usb", None, None, None]}
        s1 = Surface(self.data["effective"], self.data["topology"], cfg)
        s2 = Surface(dict(self.data["effective"], sel={"mains": {"usb": 0.0, "stage": 0.0}}),
                     self.data["topology"], cfg)
        snaps = iter([s1, s2])
        stop = threading.Event()
        sent = bytearray()

        def snapshot():
            try:
                return next(snaps)
            except StopIteration:
                stop.set()
                return s2

        host, device = socket.socketpair()
        with host, device:
            device.settimeout(2)
            thread = threading.Thread(target=session, args=(host.fileno(), stop, snapshot, lambda _: None))
            thread.start()
            try:
                while thread.is_alive():
                    try:
                        chunk = device.recv(4096)
                        if not chunk:
                            break
                        sent.extend(chunk)
                    except socket.timeout:
                        break
            finally:
                stop.set()
                thread.join(2)
        self.assertIn(bytes([176, 70, 4, 176, 83, 1]), sent)


class MidiTests(unittest.TestCase):
    def test_stream(self):
        parser = messages()
        next(parser)
        self.assertEqual(list(decode(parser, [176, 40])), [])
        self.assertEqual(list(decode(parser, [248, 96, 40, 95, 177, 40, 1, 144, 39, 1])),
                         [(176, 40, 96), (176, 40, 95), (177, 40, 1), (144, 39, 1)])

    def test_names(self):
        self.assertEqual(names(['A'], 8), bytes([176,80,8,176,81,65,176,81,0,176,80,24,176,81,65,176,81,0]))
