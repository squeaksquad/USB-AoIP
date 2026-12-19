"""Tests for decoder.py on real packets. Run: python3 -m unittest dante/discovery/test_decoder.py

Fixtures (hardware identifiers replaced with examples):
  - PULSE_HEARTBEAT and the PULSE_CLOCK_* prefixes are Dante Switcher's
    DantePacketsTests.swift fixtures (studio network, 2026-10-16).
  - DVS_* , PULSE_MDNS and INFERNO_MDNS are packets from Dante Switcher's
    captures/dvs-rate-change.pcap. The DVS packets were scrubbed before they
    were copied here: the Mac's MAC is 02:00:00:00:aa:01 (device ID
    020000fffe00aa01) and its host name Example-DVS-Host1, the same length as
    the originals, so every offset and length is unchanged.
"""

import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from decoder import decode  # noqa: E402

DVS_ID = "020000fffe00aa01"

PULSE_HEARTBEAT = bytes.fromhex(
    "fffe00b86cfa0000020000fffe00aa03417564696e6174650008000110000000001c80010004001060c6"
    "0000fffec70f000000000000000000000000002480000004000460c600000010000000010010000663c4"
    "00074edf0000000000000000001c80020004001060c60000000200000002000000180000fefeacac0020"
    "80030004001460c6000000020000001800000000ac440000001000000000001c80040004001060c60000"
    "00020000001400000000000000000000")

DVS_HEARTBEAT = bytes.fromhex(
    "fffe0090c6800000020000fffe00aa01417564696e6174650008000110000000003880030004002c0055"
    "000000080000001800000000bb800000002e0000002e0000002d0000002d000000000000000000000000"
    "00000000003880020004002c00550000001000000010000000180000"
    "c1c1c1c1c1c1c1c1c1c1c1c1c1c1c1c1c1c1c1c1c1c1c1c1c1c1c1c1c1c1ffff")

_CLOCK_HEADER = "ffff00f0178c000002000000aa020000417564696e617465"
PULSE_CLOCK_MISMATCHED = bytes.fromhex(
    _CLOCK_HEADER + "073100200000000000020006000101790000000002000000aa02000002000000aa02000002000000aa02"
    "0000000100340006000002b4000000030d400000000200000000000000000000000000000000000000020060000c"
    "0000000c00a80020")
PULSE_CLOCK_MATCHED = bytes.fromhex(
    _CLOCK_HEADER + "07310020000000000002000600010129000006df02000000aa02000002000000aa02000002000000aa02"
    "0000000100340006000002b4000000030d400000000200000000000000000000000000000000000000030060000c"
    "0000000c00a80020")

DVS_CLOCK = bytes.fromhex(
    "ffff00e007090000020000fffe00aa01417564696e617465073c00200000000000030003000000ffffffdf2c0200"
    "0000aa01000002000000aa02000002000000aa02000000010034000900000234000000000000000000060000000000"
    "00000000000000000000000000000000600c000000000c00780040000100000068100000000001010201000000000d"
    "000900070001000700b80010020000fffe00aa01020000fffe00aa02020000fffe00aa020000000000000003000100"
    "01000000000101000000000000000000000000000000410000010000000000000000000000")

DVS_RATE_48K = bytes.fromhex(
    "ffff004807030000020000fffe00aa01417564696e617465073c008000000000001800060000bb800000000000000000"
    "0000ac440000bb8000015888000177000002b1100002ee00")
DVS_RATE_44K1 = bytes.fromhex(
    "ffff004807040000020000fffe00aa01417564696e617465073c008000000000001800060000ac440000000000020000"
    "0000ac440000bb8000015888000177000002b1100002ee00")

DVS_ENCODING = bytes.fromhex(
    "ffff003c070f0000020000fffe00aa01417564696e617465073c008200000000001800030000001800000000000200"
    "00000000100000001800000020")

DVS_NETWORK = bytes.fromhex(
    "ffff0060070a0000020000fffe00aa01417564696e617465073c00110000000000010000000003e8000102000000aa01"
    "a9fe1a34ffff0000010101010000000000180030" + "00" * 28)

DVS_PRODUCT = bytes.fromhex(
    "ffff017007080000020000fffe00aa01417564696e617465073c00c000000000417564696e6174654476734d61634f73"
    "00000000000000000405000200000000000000000000000300000000417564696e61746520507479204c7464" + "00" * 112
    + "44616e7465205669727475616c20536f756e6463617264" + "00" * 105
    + "04050002342e352e322e33" + "00" * 25)

PULSE_MDNS = bytes.fromhex(
    "0000840000000002000000050d5f6e6574617564696f2d617263045f756470056c6f63616c00000c0001000011940011"
    "0e46462d50554c53452d31362d4458c00c0d5f6e6574617564696f2d636d63c01a000c00010000119400110e46462d50"
    "554c53452d31362d4458c041c030002180010000007800170000000011580e50756c736531362d303061613032c01fc0"
    "30001080010000119400840f617263705f766572733d322e382e390e617263705f6d696e3d302e322e340f726f757465"
    "725f766572733d342e3318726f757465725f696e666f3d417564696e6174652044434d0b6d663d466572726f66697317"
    "6d6f64656c3d5f3030303030303030303030303030303317726f757465725f64656275673d4275696c64203a383030c0"
    "5b00218001000000780008000000002260c07ec05b001080010000119400891369643d30323030303030306161303230"
    "3030300970726f636573733d300f636d63705f766572733d312e322e300e636d63705f6d696e3d312e302e3011736572"
    "7665725f766572733d342e302e34136368616e6e656c733d307836303030303137660b6d663d466572726f666973176d"
    "6f64656c3d5f303030303030303030303030303030330000c07e00018001000000780004a9fef8bd")

INFERNO_MDNS = bytes.fromhex(
    "0000840000000003000000010d5f6e6574617564696f2d636d63045f756470056c6f63616c00000c0001000000780014"
    "115553422d31367831362d496e6665726e6fc00cc0300021000100000078001f000000002260117573622d3136783136"
    "2d696e6665726e6f056c6f63616c00c0300010800100000078008d1369643d3535353334323331333637383331333609"
    "70726f636573733d300f636d63705f766572733d312e322e300e636d63705f6d696e3d312e302e3011736572766572"
    "5f766572733d342e302e32136368616e6e656c733d307836303030303034640f6d663d496e6665726e6f2d416f495017"
    "6d6f64656c3d5f303030303030303030303030303030620000115553422d31367831362d496e6665726e6fc01f000180"
    "01000000780004a9fe5c61")

DVS_CHAN_MDNS = bytes.fromhex(
    "000084000000000c00000002143038404578616d706c652d4456532d486f7374310e5f6e6574617564696f2d636861"
    "6e045f756470056c6f63616c000010800100001194007109747874766572733d320c64626370313d30783132303004"
    "69643d380b646263703d3078313030340a726174653d343431303005656e3d32340770636d3d33206506656e633d32"
    "34126c6174656e63795f6e733d34303030303030096670703d33322c3332076e6368616e3d3803617432c021000c00"
    "01000011940002c00c114578616d706c652d4456532d486f7374310d5f6e6574617564696f2d617263c03000218001"
    "00001194001a000000001158114578616d706c652d4456532d486f737431c035114578616d706c652d4456532d486f"
    "7374310d5f6e6574617564696f2d646263c03000218001000011940008000000001167c0f7143031404578616d706c"
    "652d4456532d486f737431c02100218001000011940008000000001167c0f7143032404578616d706c652d4456532d"
    "486f737431c02100218001000011940008000000001167c0f7143033404578616d706c652d4456532d486f737431c0"
    "2100218001000011940008000000001167c0f7143034404578616d706c652d4456532d486f737431c021002180010000"
    "11940008000000001167c0f7143035404578616d706c652d4456532d486f737431c02100218001000011940008000000"
    "001167c0f7143036404578616d706c652d4456532d486f737431c02100218001000011940008000000001167c0f71430"
    "37404578616d706c652d4456532d486f737431c02100218001000011940008000000001167c0f7c00c00218001000011"
    "940008000000001167c0f7c0f700018001000011940004a9fe1a34c0f7001c8001000011940010fe8000000000000010"
    "00000000000001")

MDNS_QUERY = bytes.fromhex(
    "0000000000010000000000000d5f6e6574617564696f2d636d63045f756470056c6f63616c00000c8001")

# A settings frame (Dante Controller's 44.1 kHz set to the Pulse, from the
# Swift tests): a command to port 8700, never a passive packet.
SET_RATE = bytes.fromhex(
    "ffff00281282000002000000aa010000417564696e617465073e008100000064000000010000ac44")


class HeartbeatTests(unittest.TestCase):
    def test_pulse_heartbeat_matches_swift(self):
        self.assertEqual(decode(8708, PULSE_HEARTBEAT),
                         {"kind": "heartbeat", "id": "020000fffe00aa03",
                          "rate": 44100, "encoding": 24})

    def test_dvs_heartbeat(self):
        self.assertEqual(decode(8708, DVS_HEARTBEAT),
                         {"kind": "heartbeat", "id": DVS_ID, "rate": 48000, "encoding": 24})

    def test_rejects_settings_frame_and_bad_length(self):
        self.assertIsNone(decode(8708, SET_RATE))
        self.assertIsNone(decode(8708, DVS_HEARTBEAT[:-4]))
        self.assertIsNone(decode(8708, DVS_HEARTBEAT + b"\0\0\0\0"))

    def test_heartbeat_without_rate_record_keeps_id(self):
        packet = bytearray(DVS_HEARTBEAT[:32])
        packet[2:4] = (32).to_bytes(2, "big")
        self.assertEqual(decode(8708, bytes(packet)), {"kind": "heartbeat", "id": DVS_ID})


class InfoTests(unittest.TestCase):
    def test_pulse_clock_status_locked_and_mismatched(self):
        matched = decode(8702, PULSE_CLOCK_MATCHED)
        mismatched = decode(8702, PULSE_CLOCK_MISMATCHED)
        self.assertEqual(matched, {"kind": "info", "id": "02000000aa020000", "opcode": 0x20,
                                   "stratum": 41, "word_clock_state": 3, "locked": True})
        self.assertEqual(mismatched["stratum"], 121)
        self.assertIs(mismatched["locked"], False)

    def test_clock_status_of_other_revision_gives_no_lock(self):
        self.assertEqual(decode(8702, DVS_CLOCK), {"kind": "info", "id": DVS_ID, "opcode": 0x20})

    def test_rate_status(self):
        rates = [44100, 48000, 88200, 96000, 176400, 192000]
        self.assertEqual(decode(8702, DVS_RATE_48K),
                         {"kind": "info", "id": DVS_ID, "opcode": 0x80, "rate": 48000, "rates": rates})
        self.assertEqual(decode(8702, DVS_RATE_44K1)["rate"], 44100)

    def test_encoding_status(self):
        self.assertEqual(decode(8702, DVS_ENCODING),
                         {"kind": "info", "id": DVS_ID, "opcode": 0x82,
                          "encoding": 24, "encodings": [16, 24, 32]})

    def test_network_info(self):
        self.assertEqual(decode(8702, DVS_NETWORK),
                         {"kind": "info", "id": DVS_ID, "opcode": 0x11, "link_mbps": 1000,
                          "mac": "02:00:00:00:aa:01", "ip": "169.254.26.52"})

    def test_product_info(self):
        self.assertEqual(len(DVS_PRODUCT), 0x170)
        self.assertEqual(decode(8702, DVS_PRODUCT),
                         {"kind": "info", "id": DVS_ID, "opcode": 0xC0, "board": "DvsMacOs",
                          "manufacturer": "Audinate Pty Ltd", "model": "Dante Virtual Soundcard"})

    def test_rejects_heartbeat_and_garbage(self):
        self.assertIsNone(decode(8702, DVS_HEARTBEAT))
        self.assertIsNone(decode(8702, b""))
        self.assertIsNone(decode(8702, DVS_RATE_48K + b"\0"))  # longer than its length field

    def test_truncated_packets_never_raise(self):
        for packet in (DVS_RATE_48K, DVS_ENCODING, DVS_NETWORK, DVS_PRODUCT, PULSE_CLOCK_MATCHED,
                       DVS_HEARTBEAT):
            for cut in range(len(packet)):
                for port in (8702, 8708):
                    result = decode(port, packet[:cut])
                    self.assertTrue(result is None or isinstance(result, dict))


class MdnsTests(unittest.TestCase):
    def test_pulse_cmc_and_arc(self):
        # "Ferrofis" is what the Pulse sends: its TXT item is the 11 bytes "mf=Ferrofis".
        self.assertEqual(decode(5353, PULSE_MDNS),
                         {"kind": "mdns", "name": "FF-PULSE-16-DX", "services": ["arc", "cmc"],
                          "id": "02000000aa020000", "model": "_0000000000000003",
                          "manufacturer": "Ferrofis", "ip": "169.254.248.189"})

    def test_inferno_cmc(self):
        self.assertEqual(decode(5353, INFERNO_MDNS),
                         {"kind": "mdns", "name": "USB-16x16-Inferno", "services": ["cmc"],
                          "id": "5553423136783136", "model": "_000000000000000b",
                          "manufacturer": "Inferno-AoIP", "ip": "169.254.92.97"})

    def test_dvs_channel_rate(self):
        self.assertEqual(decode(5353, DVS_CHAN_MDNS),
                         {"kind": "mdns", "name": "Example-DVS-Host1",
                          "services": ["arc", "chan", "dbc"], "rate": 44100, "encoding": 24,
                          "ip": "169.254.26.52"})

    def test_goodbye(self):
        # Every record of this packet has TTL 120 (class 0x0001 or 0x8001 before it); zero them all.
        packet = INFERNO_MDNS
        for cls in (b"\x00\x01", b"\x80\x01"):
            packet = packet.replace(cls + b"\x00\x00\x00\x78", cls + b"\x00\x00\x00\x00")
        self.assertIs(decode(5353, packet)["goodbye"], True)
        self.assertNotIn("goodbye", decode(5353, INFERNO_MDNS))

    def test_queries_and_other_services_are_ignored(self):
        self.assertIsNone(decode(5353, MDNS_QUERY))
        services_only = bytes.fromhex(
            "000084000000000100000000095f7365727669636573075f646e732d7364045f756470056c6f63616c00"
            "000c00010000119400100d5f6e6574617564696f2d617263c01e")
        self.assertIsNone(decode(5353, services_only))

    def test_pointer_loop_and_truncation(self):
        loop = bytes.fromhex("000084000000000100000000c00c")
        self.assertIsNone(decode(5353, loop))
        for cut in range(len(PULSE_MDNS)):
            result = decode(5353, PULSE_MDNS[:cut])
            self.assertTrue(result is None or isinstance(result, dict))


class PortTests(unittest.TestCase):
    def test_other_ports_decode_nothing(self):
        for port in (8700, 38700, 8800, 4440, 0):
            self.assertIsNone(decode(port, SET_RATE))
            self.assertIsNone(decode(port, DVS_HEARTBEAT))


if __name__ == "__main__":
    unittest.main()
