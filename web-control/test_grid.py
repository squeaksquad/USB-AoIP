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

    def test_unavailable_assignment(self):
        surface = Surface(self.data["effective"], self.data["topology"],
                          {"outputs": ["missing", "mains", None]})
        self.assertIsNone(surface.change((144, 36, 1)))
        self.assertEqual(surface.feedback()[71], 1)


class MidiTests(unittest.TestCase):
    def test_stream(self):
        parser = messages()
        next(parser)
        self.assertEqual(list(decode(parser, [176, 40])), [])
        self.assertEqual(list(decode(parser, [248, 96, 40, 95, 177, 40, 1, 144, 39, 1])),
                         [(176, 40, 96), (176, 40, 95), (177, 40, 1), (144, 39, 1)])

    def test_names(self):
        self.assertEqual(names(['A'], 8), bytes([176,80,8,176,81,65,176,81,0,176,80,24,176,81,65,176,81,0]))
