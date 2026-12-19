import unittest
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from discover import Inventory


class InventoryTests(unittest.TestCase):
    def setUp(self):
        self.net = Inventory()

    def beat(self, ip="a", ident="one", rate=48000):
        self.net.observe(ip, 8708, {"id": ident, "rate": rate})

    def rows(self):
        return self.net.results("a")["devices"]

    def test_merge(self):
        self.net.add_names("a", [("Pulse", "one")])
        self.beat()
        self.beat(rate=None)
        self.net.observe("a", 8702, {"id": "one", "opcode": 32, "word_clock_state": 3, "locked": True})
        row, = self.rows()
        self.assertEqual((row["name"], row["heartbeats"], row["rate"]), ("Pulse", 2, 48000))
        self.assertTrue(row["local"])
        self.assertTrue(row["clock"]["locked"])

    def test_clock_identity_and_unrelated_info(self):
        self.beat()
        clock = {"id": "two", "opcode": 32, "word_clock_state": 3, "locked": True}
        self.net.observe("a", 8702, clock)
        self.net.observe("a", 8702, {"id": "one", "opcode": 128, "rate": 96000})
        self.assertIsNone(self.rows()[0]["clock"])
        self.beat("a", "two")
        self.net.observe("a", 8702, {"id": "two", "opcode": 17})
        self.assertEqual(self.rows()[1]["clock"], clock)

    def test_address_only(self):
        self.net.add_names("a", [("D2USB", None)])
        self.beat()
        self.assertEqual(self.rows()[0]["nameMatch"], "address")
        self.beat("a", "two")
        self.assertTrue(all(d["name"] is None for d in self.rows()))

    def test_conflicting_names(self):
        self.beat()
        self.net.add_names("a", [("wrong", "two"), ("uncertain", None)])
        self.assertIsNone(self.rows()[0]["name"])
        self.net.add_names("a", [("x", "one"), ("y", "one")])
        self.assertIsNone(self.rows()[0]["name"])

    def test_agreement(self):
        def state():
            return self.net.results("a")["rateAgreement"]
        self.assertEqual(state(), "unknown")
        self.beat()
        self.assertEqual(state(), "unknown")
        self.beat("b", "two", None)
        self.assertEqual(state(), "unknown")
        self.beat("b", "two")
        self.assertEqual(state(), "agree")
        self.beat("b", "two", 96000)
        self.assertEqual(state(), "mixed")


class ScanTests(unittest.TestCase):
    def test_passive_and_normal(self):
        from unittest.mock import Mock, patch
        import discover
        import socket
        import sys

        for passive in (True, False):
            with self.subTest(passive=passive):
                ask = Mock(return_value=[])
                sockets = []

                def open_socket(port, address):
                    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                    sock.bind(("127.0.0.1", 0))
                    sockets.append(sock)
                    return sock

                with patch.dict(sys.modules, {"decoder": Mock()}), \
                        patch.object(discover, "interface_address", return_value="127.0.0.1"), \
                        patch.object(discover, "listener", side_effect=open_socket), \
                        patch.object(discover.runpy, "run_path", return_value={"_mdns_ask": ask}), \
                        patch.object(discover.time, "monotonic", side_effect=[0, 7]):
                    result = discover.discover("test", 6, passive)
                self.assertEqual(result["devices"], [])
                self.assertEqual(len(sockets), 3)
                self.assertTrue(all(sock.fileno() == -1 for sock in sockets))
                if passive:
                    ask.assert_not_called()
                else:
                    ask.assert_called_once_with("224.0.0.251", "127.0.0.1", multicast=True)


class ClockTests(unittest.TestCase):
    def test_clock_bytes(self):
        from discover import clock_query
        self.assertEqual(clock_query(bytes.fromhex('02000000aa01'), 10),
                         bytes.fromhex('ffff005c000a000002000000aa010000417564696e617465073a002100000064') + bytes(60))

    def test_only_unique_remote_leader(self):
        import discover
        from unittest.mock import patch
        net = Inventory()
        with patch.object(discover.socket, 'socket') as sock, patch.object(discover.Path, 'read_text', return_value='02:00:00:00:aa:01'):
            def query():
                return discover.query_leader('eth0', '169.254.1.1', net, 'leader')
            self.assertEqual(query(), 'no-match')
            net.observe('169.254.1.1', 8708, {'id': 'local'})
            net.observe('169.254.1.2', 8708, {'id': 'leader'})
            net.clocks['169.254.1.2', 'leader'] = {'locked': False}
            self.assertEqual(query(), 'sent')
            self.assertFalse(net.clocks)
            net.observe('169.254.1.3', 8708, {'id': 'leader'})
            self.assertEqual(query(), 'no-match')
            send = sock.return_value.__enter__.return_value.sendto
            send.assert_called_once()
            self.assertEqual(send.call_args.args[-1], ('169.254.1.2', 8700))
