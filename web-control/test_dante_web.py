"""Unit tests for usb16x16-web on the Dante stack: what it reads (owner.conf,
installed presets, the owner's journal lines, its meter and live files) and
how the snapshot is shaped for the page.
Run: python3 -m unittest web-control/test_dante_web.py"""
import importlib.machinery
import importlib.util
import os
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

HERE = Path(__file__).resolve().parent

ARTIFACT = ("usb16x16-dsp 1\npreset Room A\nrate 48000\nchannels 16\ninternal 16\nmaxdelay 480\nexpand 16\n"
            + "".join(f"{c} {c} 1\n" for c in range(16)) + "branch 0\nassign 16\n"
            + "".join(f"{c} {c} 1\n" for c in range(16)) + "output 16\n"
            + "".join(f"{c} 0 1 0\n" for c in range(16)) + "end\n")

JOURNAL = """1791757664.000100 audio-dev usb16x16-dante[76423]: DSP t=1260.1 dsp_us_max=91.4 dsp_us_mean=79.5 dsp_calls=60012 dsp_resets=1 dsp_live_gen=2 dsp_live_applied=2 dsp_live_refused=0
1791757724.006241 audio-dev usb16x16-dante[76423]: OWNER t=1320.1 wakes=60024 gap_us_max=1018 tx_depth=78..81 rx_avail_max=49 tx_frames=2881159 rx_frames=2881159 tx_resyncs=0 tx_lost=0 rx_resyncs=0 rx_lost=0 cleared=1 offset_mismatches=0 net_errors=0
1791757724.006241 audio-dev usb16x16-dante[76423]: USB t=1320.1 usb=open tx=flow rx=flow tx_mean=128.0 rx_mean=144.0 rx_depth=95..109 pitch_c=1000015 pitch_p=1000015 tx_i=-14.54 rx_i=14.52 usb_tx=1 usb_rx=1 tx_links=1 tx_reprimes=0 rx_primes=1 rx_overflow=0 rx_idle_discards=0 capture_faults=0 playback_faults=0 detaches=0 pitch_write_errors=0 servo_rejected=0 out_peak=0,0 back_peak=0,0
1791757724.006241 audio-dev usb16x16-dante[76423]: METER t=1320.1 meter_us_max=7.6 meter_us_mean=4.4 meter_calls=120048
1791757725.000000 audio-dev usb16x16-dante[76423]: [2026-10-11T13:00:52Z WARN  inferno_aoip] something
"""


# One Ferrofish Pulse 16 DX's reply to a unicast PTR question for
# _netaudio-cmc._udp.local, as received on the development unit's eth0 on
# 2026-12-10: the question, the PTR, and SRV, TXT and A records.
FERROFISH_REPLY = bytes.fromhex(
    "1234840000010001000000030d5f6e6574617564696f2d636d63045f756470056c6f63616c00000c8001c00c000c00010000000a0011"
    "0e46462d50554c53452d31362d4458c00cc036002100010000000a00170000000022600e50756c736531362d316432376463c01fc036"
    "001000010000000a00891369643d303031646331316432376463303030300970726f636573733d300f636d63705f766572733d312e32"
    "2e300e636d63705f6d696e3d312e302e30117365727665725f766572733d342e302e34136368616e6e656c733d307836303030303137"
    "660b6d663d466572726f666973176d6f64656c3d5f303030303030303030303030303030330000c059000100010000000a0004a9fef8bd")
# The same reply as another device would give it, and as a device that sends no TXT would.
OTHER_REPLY = FERROFISH_REPLY.replace(b"FF-PULSE-16-DX", b"SOMEONE-ELSE-0").replace(b"id=001dc11d27dc0000", b"id=00aabbccddee0000")
NAME_ONLY_REPLY = (bytes.fromhex("123484000000000100000000") + b"\x0d_netaudio-cmc\x04_udp\x05local\x00"
                   + bytes.fromhex("000c00010000000a000a") + b"\x07Old Box\xc0\x0c")
ARP_TABLE = """IP address       HW type     Flags       HW address            Mask     Device
192.168.1.1      0x1         0x2         f8:d0:0e:01:c2:93     *        wlan0
192.168.1.9      0x1         0x2         aa:bb:cc:00:00:01     *        wlan0
169.254.130.58   0x1         0x2         68:5b:35:a3:9e:c1     *        eth0
169.254.97.136   0x1         0x2         68:5b:35:a3:9e:c1     *        eth0
169.254.1.9      0x1         0x2         AA:BB:CC:00:00:01     *        eth0
169.254.1.10     0x1         0x0         aa:bb:cc:00:00:02     *        eth0
169.254.1.11     0x1         0x0         00:00:00:00:00:00     *        eth0
169.254.248.189  0x1         0x2         00:1d:c1:1d:27:dc     *        eth0
"""

ENV_KEYS = ("USB16X16_APPLY_INBOX", "USB16X16_APPLY_STATE", "USB16X16_DANTE_CONF", "USB16X16_DANTE_RUN_DIR",
            "USB16X16_DSP_DIR", "USB16X16_STACK", "USB16X16_INFERNO_CONF", "USB16X16_STARTCHECK_STATUS",
            "USB16X16_STATIME_CONF", "USB16X16_CLOCK_STATE_FILE")


def load(root):
    os.environ["USB16X16_APPLY_INBOX"] = str(root / "inbox")
    os.environ["USB16X16_APPLY_STATE"] = str(root / "state")
    os.environ["USB16X16_DANTE_CONF"] = str(root / "owner.conf")
    os.environ["USB16X16_DANTE_RUN_DIR"] = str(root / "run")
    os.environ["USB16X16_DSP_DIR"] = str(root / "dsp")
    os.environ["USB16X16_STACK"] = "dante"
    os.environ["USB16X16_INFERNO_CONF"] = str(root / "asound-inferno-owner.conf")
    os.environ["USB16X16_STARTCHECK_STATUS"] = str(root / "startcheck-status")
    os.environ["USB16X16_STATIME_CONF"] = str(root / "statime.toml")
    os.environ["USB16X16_CLOCK_STATE_FILE"] = str(root / "port-state")
    loader = importlib.machinery.SourceFileLoader("usb16x16_web_dante", str(HERE / "usb16x16-web"))
    spec = importlib.util.spec_from_loader("usb16x16_web_dante", loader)
    module = importlib.util.module_from_spec(spec)
    loader.exec_module(module)
    return module


class DanteWebTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        for name in ("inbox", "state", "run", "dsp"):
            (self.root / name).mkdir()
        (self.root / "owner.conf").write_text("# as installed\nMETERS=1\n")
        self.web = load(self.root)

    def tearDown(self):
        for key in ENV_KEYS:
            os.environ.pop(key, None)
        self.tmp.cleanup()

    def conf(self):
        return self.web.parse_owner_conf((self.root / "owner.conf").read_text())

    def test_stack_is_dante_and_words_follow(self):
        self.assertEqual(self.web.stack(), "dante")
        self.assertEqual(self.web.preset_prefix(), "dante-")
        self.assertEqual(self.web.words()["service"], "Dante service")
        self.assertNotIn("AES67", " ".join(self.web.words().values()))

    def test_direct_is_the_only_profile_as_installed(self):
        selected, rows = self.web.dante_profiles(self.conf())
        self.assertEqual(selected, "direct")
        self.assertEqual([r["name"] for r in rows], ["direct"])
        self.assertTrue(rows[0]["accepted"])
        self.assertFalse(rows[0]["user"])

    def test_installed_presets_are_user_rows_and_other_files_are_not(self):
        (self.root / "dsp" / "dante-room-a.dsp").write_text(ARTIFACT)
        (self.root / "dsp" / "user-room-a.dsp").write_text(ARTIFACT)      # an AES67 profile's
        (self.root / "dsp" / "loaded.dsp").write_text(ARTIFACT)
        (self.root / "dsp" / "dante-Bad Name.dsp").write_text(ARTIFACT)
        selected, rows = self.web.dante_profiles(self.conf())
        self.assertEqual([r["name"] for r in rows], ["direct", "dante-room-a"])
        row = rows[1]
        self.assertTrue(row["user"])
        self.assertFalse(row["accepted"])
        self.assertEqual(row["description"], "user preset: Room A")
        self.assertTrue(row["dspLive"], "an installed preset starts with live following on")
        self.assertIsNone(row["dspSha256"], "only the running preset has a pin to show")
        self.assertEqual(len(row["dspShape"]), 64)

    def test_the_running_preset_carries_the_configuration(self):
        path = self.root / "dsp" / "dante-room-a.dsp"
        path.write_text(ARTIFACT)
        (self.root / "owner.conf").write_text(f"METERS=1\nDSP_PRESET={path}\nDSP_SHA256={'a' * 64}\nDSP_LIVE=1\n")
        selected, rows = self.web.dante_profiles(self.conf())
        self.assertEqual(selected, "dante-room-a")
        self.assertEqual(rows[1]["dspSha256"], "a" * 64)
        self.assertTrue(rows[1]["dspLive"])
        (self.root / "owner.conf").write_text(f"METERS=1\nDSP_PRESET={path}\nDSP_SHA256={'a' * 64}\nDSP_LIVE=0\n")
        self.assertFalse(self.web.dante_profiles(self.conf())[1][1]["dspLive"])

    def test_rates_off_48k_name_the_running_file_and_list_each_presets_rates(self):
        """SAMPLE_RATE_DESIGN.md, steps 4 and 4d."""
        base = self.root / "dsp" / "dante-room-a.dsp"
        base.write_text(ARTIFACT)
        at96 = self.root / "dsp" / "dante-room-a@96000.dsp"
        at96.write_text(ARTIFACT.replace("rate 48000", "rate 96000").replace("maxdelay 480", "maxdelay 960"))
        selected, rows = self.web.dante_profiles(self.conf())
        self.assertEqual([r["name"] for r in rows], ["direct", "dante-room-a"], "the @rate file is not a preset of its own")
        self.assertEqual(rows[1]["rates"], [48000, 96000])
        (self.root / "owner.conf").write_text(f"METERS=1\nRATE=96000\nDSP_PRESET={at96}\nDSP_SHA256={'b' * 64}\nDSP_LIVE=1\n")
        selected, rows = self.web.dante_profiles(self.conf())
        self.assertEqual(selected, "dante-room-a", "the profile is the preset, whatever rate it runs at")
        self.assertEqual(rows[1]["dspShape"], self.web.installed_shape(str(at96)), "the running shape is the running file's")
        self.assertNotEqual(rows[1]["dspShape"], self.web.installed_shape(str(base)))

    def test_owner_lines(self):
        owner = self.web.parse_owner_lines(JOURNAL, now=1791757734.0)
        self.assertTrue(owner["present"])
        self.assertEqual(owner["ageSeconds"], 10.0)
        self.assertEqual(owner["loopGapUsMax"], 1018)
        self.assertEqual(owner["txDepth"], "78..81")
        self.assertEqual((owner["usb"], owner["usbOut"], owner["usbBack"]), ("open", "flow", "flow"))
        self.assertEqual((owner["txMean"], owner["rxMean"]), (128, 144))
        self.assertEqual((owner["ppmOut"], owner["ppmBack"]), (-14.54, 14.52))
        self.assertEqual((owner["captureFaults"], owner["playbackFaults"], owner["detaches"]), (0, 0, 0))
        self.assertEqual(owner["meterUsMax"], 7.6)
        self.assertIsNone(owner["dspUsMax"], "a DSP line from an earlier minute says nothing about now")
        self.assertEqual(self.web.parse_owner_lines("")["present"], False)
        self.assertEqual(self.web.parse_owner_lines("1.0 host x[1]: USB t=1 usb=open\n")["present"], False)

    def test_a_dsp_line_of_the_same_minute_is_reported(self):
        text = JOURNAL.replace("1791757664.000100", "1791757724.006241")
        owner = self.web.parse_owner_lines(text, now=1791757734.0)
        self.assertEqual((owner["dspUsMax"], owner["dspUsMean"], owner["dspLiveGen"]), (91.4, 79.5, 2))

    def test_meters_come_from_the_owners_file(self):
        self.assertIn("Dante endpoint", self.web.read_meters()["reason"])
        peaks = ",".join(["-20.0"] * 16)
        tap = lambda stage: f"TAP stage={stage} seq=3 frames=2400 position=7200 peak_dbfs={peaks} rms_dbfs={peaks} clip={','.join(['0'] * 16)}\n"
        (self.root / "run" / "meters.txt").write_text(
            "METERS v=1 t_us=1 window_frames=2400 writes=3\n" + tap("usb-capture") + tap("dante-playback") + tap("dante-capture"))
        meters = self.web.read_meters()
        self.assertTrue(meters["available"])
        self.assertEqual(meters["source"], "owner-tap")
        self.assertEqual(sorted(meters["taps"]), ["dante-capture", "dante-playback", "usb-capture"])
        self.assertIn("Dante out", meters["taps"]["dante-playback"]["where"])
        stale = self.web.read_meters(now=time.time() + 5)
        self.assertFalse(stale["available"])
        self.assertIn("no audio is moving", stale["reason"])

    def test_the_monitor_in_tap_is_passed_through_with_its_place(self):
        """The owner's fourth tap, written only with a monitor-section preset."""
        peaks = ",".join(["-20.0"] * 16)
        tap = lambda stage: f"TAP stage={stage} seq=3 frames=2400 position=7200 peak_dbfs={peaks} rms_dbfs={peaks} clip={','.join(['0'] * 16)}\n"
        (self.root / "run" / "meters.txt").write_text(
            "METERS v=1 t_us=1 window_frames=2400 writes=3\n" + tap("usb-capture") + tap("dante-playback")
            + tap("dante-capture") + tap("monitor-in"))
        meters = self.web.read_meters()
        self.assertEqual(sorted(meters["taps"]), ["dante-capture", "dante-playback", "monitor-in", "usb-capture"])
        self.assertIn("before the monitor", meters["taps"]["monitor-in"]["where"])
        self.assertEqual(meters["taps"]["monitor-in"]["peakDb"], [-20.0] * 16)

    def test_a_tap_whose_sequence_stands_still_is_silent_not_its_last_window(self):
        """Found on the Pi 2026-11-15: the owner rewrites the file with the host idle, the USB
        taps keep the last window they saw, and the page showed it as live levels."""
        self.web._tap_progress.clear()
        peaks = ",".join(["-20.0"] * 16)
        tap = lambda stage, seq: (f"TAP stage={stage} seq={seq} frames=2400 position=7200 peak_dbfs={peaks} "
                                  f"rms_dbfs={peaks} clip={','.join(['1'] * 16)}\n")
        path = self.root / "run" / "meters.txt"
        def write(usb_seq, dante_seq, n):
            path.write_text(f"METERS v=1 t_us={n} window_frames=2400 writes={n}\n" + tap("usb-capture", usb_seq)
                            + tap("dante-playback", usb_seq) + tap("dante-capture", dante_seq))
            os.utime(path, (self.t0 + n, self.t0 + n))   # a new version of the file, and fresh at that moment
        self.t0 = time.time()
        write(696, 100, 0)
        first = self.web.read_meters(now=self.t0)
        self.assertEqual(first["idleStages"], [], "a tap just seen is given the benefit of the doubt")
        self.assertEqual(first["taps"]["usb-capture"]["peakDb"][3], -20.0)
        # Two seconds on: the file is new again, the return tap has moved, the USB taps have not.
        write(696, 140, 2)
        later = self.web.read_meters(now=self.t0 + 2)
        self.assertTrue(later["available"])
        self.assertEqual(later["idleStages"], ["dante-playback", "usb-capture"])
        usb = later["taps"]["usb-capture"]
        self.assertTrue(usb["idle"])
        self.assertEqual((usb["peakDb"], usb["rmsDb"], usb["clipped"]), ([-144.0] * 16, [-144.0] * 16, [0] * 16))
        self.assertEqual(usb["sequence"], 696)
        self.assertNotIn("idle", later["taps"]["dante-capture"])
        self.assertEqual(later["taps"]["dante-capture"]["peakDb"][0], -20.0)
        # Audio starts again: the sequence moves and the readings are back at once.
        write(697, 180, 4)
        again = self.web.read_meters(now=self.t0 + 4)
        self.assertEqual(again["idleStages"], [])
        self.assertEqual(again["taps"]["usb-capture"]["peakDb"][3], -20.0)
        # The cached file is not altered by the silencing: the same version read again is the same.
        self.assertEqual(self.web.read_meters(now=self.t0 + 4)["taps"]["usb-capture"]["peakDb"][3], -20.0)

    def test_live_status_comes_from_the_owners_directory(self):
        self.assertIn("no preset is running", self.web.read_live_status()["reason"])
        (self.root / "run" / "dsp-live.status").write_text(f'DSPLIVE gen=2 sha256={"b" * 64} state=applied reason="" t_us=5\n')
        status = self.web.read_live_status()
        self.assertEqual((status["gen"], status["sha256"], status["state"]), (2, "b" * 64, "applied"))

    def test_snapshot_shape(self):
        collector = self.web.Collector(self.root, self.root)
        collector._slow = {"services": {"gadget": {"state": "active"}, "dante": {"state": "active"}, "statime": {"state": "active"}},
                           "profile": {"selected": "direct", "profiles": []}}
        collector._fast = collector.collect_fast()
        collector._daemon = {"owner": self.web.parse_owner_lines(JOURNAL)}
        collector._dsp = collector.collect_dsp()
        snapshot = collector.build()
        self.assertEqual(snapshot["stack"], "dante")
        self.assertTrue(snapshot["mode"]["running"])
        self.assertEqual(snapshot["mode"]["actual"], "direct")
        self.assertEqual(snapshot["mode"]["detail"], "USB ↔ Dante endpoint, direct")
        self.assertTrue(snapshot["owner"]["present"])
        self.assertNotIn("bridge", snapshot)
        self.assertNotIn("ptp", snapshot)
        self.assertNotIn("AES67", snapshot["dsp"]["reason"])
        collector._slow["profile"]["selected"] = "dante-room-a"
        snapshot = collector.build()
        self.assertEqual(snapshot["mode"]["actual"], "dsp")
        self.assertIn("dante-room-a", snapshot["mode"]["detail"])
        collector._slow["services"]["dante"]["state"] = "failed"
        snapshot = collector.build()
        self.assertFalse(snapshot["mode"]["running"])
        self.assertIn("Dante service failed", snapshot["mode"]["detail"])

    def snapshot(self, slow=None):
        collector = self.web.Collector(self.root, self.root)
        collector._slow = slow if slow is not None else {
            "services": {"gadget": {"state": "active"}, "dante": {"state": "active"}, "statime": {"state": "active"}},
            "profile": {"selected": "direct", "profiles": []}}
        collector._fast = collector.collect_fast()
        collector._daemon = {"owner": {"present": False}}
        return collector.build()

    def test_sample_rate_is_the_endpoints(self):
        slow = {"services": {}, "profile": {"selected": "direct", "profiles": [], "rate": 96000}}
        self.assertEqual(self.snapshot(slow)["audio"]["sampleRate"], 96000)
        slow["profile"]["rate"] = 44100
        self.assertEqual(self.snapshot(slow)["audio"], {"sampleRate": 44100, "inputs": 16, "outputs": 16,
                                                        "offeredRates": []})
        slow["profile"]["rate"] = None   # owner.conf's RATE= garbled
        self.assertEqual(self.snapshot(slow)["audio"]["sampleRate"], 48000)
        self.assertEqual(self.snapshot({"services": {}})["audio"]["sampleRate"], 48000, "before the slow tier ran")

    def test_offered_rates_parse(self):
        offered = self.web.offered_rates
        self.assertEqual(offered('pcm.inferno {\n\tSAMPLE_RATE "48000"\n\tSUPPORTED_SAMPLE_RATES "96000,44100, 48000,88200"\n}\n'),
                         [44100, 48000, 88200, 96000])
        self.assertEqual(offered('\tSAMPLE_RATE "48000"\n'), [48000], "no list: the running rate alone")
        self.assertEqual(offered('\tSAMPLE_RATE "48000"\n\tSUPPORTED_SAMPLE_RATES "48000,32000,12345"\n'), [48000],
                         "only Dante rates")
        self.assertEqual(offered('# SUPPORTED_SAMPLE_RATES "96000"\n'), [])
        self.assertEqual(offered(None), [])
        self.assertEqual(offered(""), [])

    def test_health_offers_the_inferno_configs_rates(self):
        (self.root / "asound-inferno-owner.conf").write_text(
            'pcm.inferno {\n\ttype inferno\n\tSAMPLE_RATE "48000"\n\tSUPPORTED_SAMPLE_RATES "44100,48000,88200,96000"\n}\n')
        collector = self.web.Collector(self.root, self.root)
        self.web.run = lambda argv, timeout=4.0: "\n".join(["active"] * max(1, len(argv) - 2))
        collector._slow = collector.collect_slow()
        collector._fast = collector.collect_fast()
        collector._daemon = {"owner": {"present": False}}
        self.assertEqual(collector.build()["audio"]["offeredRates"], [44100, 48000, 88200, 96000])
        (self.root / "asound-inferno-owner.conf").unlink()
        collector._slow = collector.collect_slow()
        self.assertEqual(collector.build()["audio"]["offeredRates"], [])

    def test_device_name(self):
        text = ('# NAME "commented"\n</usr/share/alsa/alsa.conf>\npcm.inferno {\n\ttype inferno\n'
                '\tNAME "USB-AoIP Studio"\n\tDEVICE_ID "88a29e8b01e40000"\n}\n')
        self.assertEqual(self.web.parse_device_name(text), "USB-AoIP Studio")
        self.assertEqual(self.web.parse_device_name(None), "USB-AoIP")
        self.assertEqual(self.web.parse_device_name("pcm.inferno {\n}\n"), "USB-AoIP")
        self.assertEqual(self.web.parse_device_name('\tNAME ""\n'), "USB-AoIP")
        self.assertEqual(self.web.INFERNO_CONF, self.root / "asound-inferno-owner.conf")
        snapshot = self.snapshot()
        self.assertEqual(snapshot["device"], {"name": "USB-AoIP"}, "the default until the slow tier reads the file")
        slow = {"services": {}, "profile": {}, "device": {"name": "USB-AoIP Studio"}}
        self.assertEqual(self.snapshot(slow)["device"], {"name": "USB-AoIP Studio"})

    def test_start_check(self):
        parse = self.web.parse_startcheck
        self.assertEqual(parse("state=ok rate=6005 restarts=0 invocation=ab12 time=2026-11-01T12:00:00Z\n"),
                         {"state": "ok", "rate": 6005, "restarts": 0, "time": "2026-11-01T12:00:00Z"})
        self.assertEqual(parse("state=unknown rate= restarts=0 invocation= time=2026-11-01T12:00:00Z"),
                         {"state": "unknown", "rate": None, "restarts": 0, "time": "2026-11-01T12:00:00Z"})
        self.assertEqual(parse("state=gave-up rate=12 restarts=3 invocation=x time=yesterday")["time"], None)
        self.assertEqual(parse("state=restarting rate=12 restarts=x time=2026-11-01T12:00:00Z")["restarts"], None)
        nothing = {"state": "unknown", "rate": None, "restarts": None, "time": None}
        for garbled in (None, "", "garbage", "state=exploded rate=1", "state=ok\nstate=idle\n"):
            self.assertEqual(parse(garbled), nothing, repr(garbled))
        self.assertEqual(self.snapshot()["startCheck"], nothing, "no status file")
        (self.root / "startcheck-status").write_text("state=checking rate=6000 restarts=1 invocation=ab time=2026-11-01T12:00:00Z\n")
        self.assertEqual(self.snapshot()["startCheck"],
                         {"state": "checking", "rate": 6000, "restarts": 1, "time": "2026-11-01T12:00:00Z"})

    def test_clock(self):
        clock = self.web.clock_state
        for state in ("inactive", "failed", "activating"):
            self.assertEqual(clock(state, "warn")["state"], "no-leader", state)
        for state in (None, "unknown", ""):
            self.assertEqual(clock(state, "warn")["state"], "unknown", state)
        running = clock("active", "warn")
        self.assertEqual(running["state"], "unknown", "nothing Statime logs at warn shows lock")
        self.assertIn("warn", running["detail"])
        self.assertEqual(clock("active", "info")["state"], "unknown", "never a guessed lock")
        self.assertEqual(clock("active", None)["state"], "unknown")
        self.assertEqual(self.web.parse_statime_loglevel('# x\nloglevel = "warn"\nsdo-id = 0\n'), "warn")
        self.assertIsNone(self.web.parse_statime_loglevel(None))
        self.assertIsNone(self.web.parse_statime_loglevel("sdo-id = 0\n"))
        self.assertEqual(self.web.parse_statime_timestamps('interface = "eth0"\nhardware-clock = "none"\n'), ("eth0", "software"))
        self.assertEqual(self.web.parse_statime_timestamps('interface = "end0"\nhardware-clock = "auto"\n'), ("end0", "auto"))
        self.assertEqual(self.web.parse_statime_timestamps('interface = "eth0"\nhardware-clock = "required"\n'), ("eth0", "hardware"))
        self.assertEqual(self.web.parse_statime_timestamps(None), (None, None))
        snapshot = self.snapshot()
        self.assertEqual(set(snapshot["clock"]), {"state", "detail"})
        self.assertEqual(snapshot["clock"]["state"], "unknown")

    def test_clock_from_a_published_port_state(self):
        clock, read = self.web.clock_state, self.web.read_port_state
        self.assertEqual(clock("active", "warn", ("Slave", "001dc1fffe0a0b0c0001", 300.0)),
                         {"state": "locked", "detail": "following leader 001dc1fffe0a0b0c0001"})
        self.assertEqual(clock("active", "warn", ("Slave", "", 1.0))["state"], "locked")
        self.assertEqual(clock("active", "warn", ("Master", "", 5.0))["state"], "no-leader")
        self.assertEqual(clock("active", "warn", ("Listening", "", 2.0))["state"], "unknown", "only just started")
        self.assertEqual(clock("active", "warn", ("Listening", "", 60.0))["state"], "no-leader")
        self.assertEqual(clock("active", "warn", ("Passive", "", 60.0))["state"], "unknown")
        self.assertEqual(clock("active", "warn", ("Faulty", "", 60.0))["state"], "unknown")
        # A stopped follower follows nothing, whatever an old file says.
        self.assertEqual(clock("inactive", "warn", ("Slave", "ab", 5.0))["state"], "no-leader")
        self.assertEqual(clock(None, "warn", ("Slave", "ab", 5.0))["state"], "unknown")
        path = self.root / "port-state"
        self.assertIsNone(read(path), "no file: a stock Statime")
        path.write_text("state=Slave port=1 leader=001dc1fffe0a0b0c0001\n")
        state, leader, age = read(path)
        self.assertEqual((state, leader), ("Slave", "001dc1fffe0a0b0c0001"))
        self.assertLess(age, 30)
        for garbled in ("", "state=Locked port=1 leader=\n", "nonsense", "state=\n"):
            path.write_text(garbled)
            self.assertIsNone(read(path), repr(garbled))
        path.write_text("state=Slave port=1 leader=$(reboot)\n")
        self.assertEqual(read(path)[:2], ("Slave", ""), "a leader that is not hex is dropped, not shown")
        path.write_text("state=Master port=1 leader=\n")
        self.assertEqual(read(path)[:2], ("Master", ""))
        slow = {"services": {"statime": {"state": "failed"}}, "profile": {}}
        self.assertEqual(self.snapshot(slow)["clock"]["state"], "no-leader")

    # ---- the clock leader's name (mDNS)

    def test_mdns_reply_of_a_real_device_gives_its_name_and_id(self):
        parse = self.web.parse_mdns_netaudio_names
        self.assertEqual(parse(FERROFISH_REPLY), [("FF-PULSE-16-DX", "001dc11d27dc0000")])
        # Our own question (and any other host's) is not an answer.
        self.assertEqual(parse(self.web._mdns_query()), [])
        query = self.web._mdns_query()
        self.assertEqual(query[2:12], bytes.fromhex("00000001000000000000"))
        self.assertTrue(query.endswith(b"\x0d_netaudio-cmc\x04_udp\x05local\x00\x00\x0c\x80\x01"), "PTR, QU bit")

    def test_mdns_parser_survives_truncated_and_corrupt_packets(self):
        parse = self.web.parse_mdns_netaudio_names
        for cut in range(len(FERROFISH_REPLY)):
            self.assertIsInstance(parse(FERROFISH_REPLY[:cut]), list, cut)
        # Cut anywhere before the last record ends, the record counts no longer hold: nothing is believed.
        for cut in (0, 5, 12, 40, 60, 100, 200, len(FERROFISH_REPLY) - 1):
            self.assertEqual(parse(FERROFISH_REPLY[:cut]), [], cut)
        for index in range(len(FERROFISH_REPLY)):
            for value in (0x00, 0xC0, 0xFF):
                packet = bytearray(FERROFISH_REPLY)
                packet[index] = value
                for name, device_id in parse(bytes(packet)):
                    self.assertLessEqual(len(name), 64)
                    self.assertTrue(name.isprintable() and name == name.strip() and name)
                    self.assertTrue(device_id is None or self.web._RE_DANTE_ID.fullmatch(device_id))
        self.assertEqual(parse(b""), [])
        self.assertEqual(parse(b"\xff" * 600), [])

    def test_mdns_parser_stops_at_a_compression_loop(self):
        parse = self.web.parse_mdns_netaudio_names
        header = bytes.fromhex("000084000000000100000000")
        # A name that points at itself, and two that point at each other.
        self.assertEqual(parse(header + b"\xc0\x0c" + bytes.fromhex("000c000100000078") + b"\x00\x02\xc0\x0c"), [])
        self.assertEqual(parse(header + b"\xc0\x0e\xc0\x0c" + bytes.fromhex("000c000100000078") + b"\x00\x02\xc0\x0c"), [])
        with self.assertRaises(ValueError):
            self.web._dns_name(header + b"\xc0\x0c", 12)
        # A legal chain of pointers longer than the limit is refused too; a short one is read.
        chain = bytearray(12) + b"\x01a\x00"
        for _ in range(20):
            chain += bytes([0xC0 | ((len(chain) - 2) >> 8), (len(chain) - 2) & 0xFF]) if len(chain) > 15 else b"\xc0\x0c"
        self.assertEqual(self.web._dns_name(bytes(chain), 15), ((b"a",), 17))
        with self.assertRaises(ValueError):
            self.web._dns_name(bytes(chain), len(chain) - 2)
        # A pointer past the end, a label past the end, a name over 255 bytes.
        for bad in (b"\xc0\xff", b"\x3fabc", b"\x40a\x00", (b"\x3f" + b"a" * 63) * 5 + b"\x00"):
            with self.assertRaises(ValueError, msg=repr(bad[:8])):
                self.web._dns_name(bytes(12) + bad, 12)

    def test_mdns_names_are_cleaned_and_ids_checked(self):
        parse = self.web.parse_mdns_netaudio_names

        def reply(instance: bytes, txt: bytes | None, service: bytes = b"_netaudio-cmc"):
            name = bytes([len(service)]) + service + b"\x04_udp\x05local\x00"
            target = bytes([len(instance)]) + instance + b"\xc0\x0c"
            packet = bytes.fromhex("000084000000") + (2 if txt is not None else 1).to_bytes(2, "big") + bytes(4)
            packet += name + bytes.fromhex("000c000100000078") + len(target).to_bytes(2, "big")
            at = len(packet)
            packet += target
            if txt is not None:
                rdata = bytes([len(txt)]) + txt
                packet += bytes([0xC0, at]) + bytes.fromhex("0010000100000078") + len(rdata).to_bytes(2, "big") + rdata
            return packet

        self.assertEqual(parse(reply(b"Stage Box", b"id=001DC11D27DC0000")), [("Stage Box", "001dc11d27dc0000")])
        self.assertEqual(parse(reply(b"Stage Box", None)), [("Stage Box", None)])
        self.assertEqual(parse(reply(b"Stage Box", None, b"_netaudio-arc")), [("Stage Box", None)])
        self.assertEqual(parse(reply(b"Stage Box", None, b"_other-service")), [], "another service's instances are not devices")
        self.assertEqual(parse(reply(b"Stage Box", b"id=$(reboot)")), [("Stage Box", None)], "an ID that is not sixteen hex digits is dropped")
        self.assertEqual(parse(reply(b"Stage Box", b"id=001dc11d27dc")), [("Stage Box", None)])
        self.assertEqual(parse(reply(b"  A\x00\x1b[31m\nB\x7f ", None)), [("A[31mB", None)], "no control characters")
        self.assertEqual(parse(reply(b"\x00\x01 ", None)), [], "a name with nothing printable is no name")
        self.assertEqual(parse(reply(b"x" * 63, None))[0][0], "x" * 63)
        self.assertEqual(parse(reply("Caf\u00e9 \u00dcbung".encode(), None)), [("Caf\u00e9 \u00dcbung", None)])
        self.assertEqual(parse(reply(b"caf\xe9", None)), [("caf", None)], "bytes that are not UTF-8 are dropped")
        self.assertEqual(self.web._clean_instance_name(b"y" * 200), "y" * 64)

    def test_leader_mac_candidates(self):
        macs = self.web.leader_mac_candidates
        self.assertEqual(macs("001dc11d27dc00000001"), {"00:1d:c1:1d:27:dc"}, "PTPv1: the MAC and zeros")
        self.assertEqual(macs("001dc1fffe1d27dc0001"), {"00:1d:c1:ff:fe:1d", "00:1d:c1:1d:27:dc"}, "PTPv2: an EUI-64")
        self.assertEqual(macs("001DC1FFFE1D27DC0001"), {"00:1d:c1:ff:fe:1d", "00:1d:c1:1d:27:dc"})
        self.assertEqual(macs("001dc11d27dc"), {"00:1d:c1:1d:27:dc"})
        for bad in ("", "001dc1", "$(reboot)$(reboot)", "zz1dc11d27dc0000", None):
            self.assertEqual(macs(bad), set(), repr(bad))

    def test_arp_ip_for_macs(self):
        arp = self.web.arp_ip_for_macs
        table = self.root / "arp"
        table.write_text(ARP_TABLE)
        leader = {"00:1d:c1:1d:27:dc"}
        self.assertEqual(arp(leader, "eth0", table), "169.254.248.189")
        self.assertEqual(arp(leader, None, table), "169.254.248.189")
        self.assertEqual(arp(leader, "wlan0", table), "169.254.248.189", "not on that interface: any row with the MAC")
        self.assertEqual(arp({"68:5b:35:a3:9e:c1"}, "eth0", table), "169.254.130.58", "the first of two")
        self.assertEqual(arp({"aa:bb:cc:00:00:01"}, "eth0", table), "169.254.1.9", "the interface's row before another's")
        self.assertEqual(arp({"aa:bb:cc:00:00:01"}, None, table), "192.168.1.9")
        self.assertIsNone(arp({"aa:bb:cc:00:00:02"}, "eth0", table), "an incomplete entry")
        self.assertIsNone(arp({"00:00:00:00:00:00"}, "eth0", table))
        self.assertIsNone(arp({"de:ad:be:ef:00:00"}, "eth0", table))
        self.assertIsNone(arp(set(), "eth0", table))
        self.assertIsNone(arp(leader, "eth0", self.root / "no-such-file"))
        table.write_text("nonsense\n\x00\x01 00:1d:c1:1d:27:dc\nnot.an.ip.x 0x1 0x2 00:1d:c1:1d:27:dc * eth0\n999 0x1 zz 00:1d:c1:1d:27:dc * eth0\n")
        self.assertIsNone(arp(leader, "eth0", table))

    def fake_network(self, replies):
        """Stand-in for _mdns_ask: replies is {target: [(sender, packet), ...]}; returns the list of questions asked."""
        asked = []

        def ask(target, local_ip, multicast):
            asked.append((target, local_ip, multicast))
            for sender, packet in replies.get(target, []):
                yield sender, self.web.parse_mdns_netaudio_names(packet)

        self.web._mdns_ask = ask
        return asked

    def test_leader_name_is_asked_of_the_leader_first_and_of_the_group_second(self):
        resolve = self.web.resolve_dante_leader_name
        table = self.root / "arp"
        table.write_text(ARP_TABLE)
        leader, ip, group = "001dc11d27dc00000001", "169.254.248.189", "224.0.0.251"
        asked = self.fake_network({ip: [(ip, FERROFISH_REPLY)]})
        self.assertEqual(resolve(leader, "eth0", "169.254.92.97", table), "FF-PULSE-16-DX")
        self.assertEqual(asked, [(ip, "169.254.92.97", False)], "one question, to the leader alone")
        # The EUI-64 form of the same device's identity finds the same device.
        self.assertEqual(resolve("001dc1fffe1d27dc0001", "eth0", None, table), "FF-PULSE-16-DX")
        # No neighbour entry: the group is asked, and only the leader's ID is believed.
        asked = self.fake_network({group: [("169.254.7.7", OTHER_REPLY), (ip, FERROFISH_REPLY)]})
        self.assertEqual(resolve(leader, "eth0", None, self.root / "no-arp"), "FF-PULSE-16-DX")
        self.assertEqual(asked, [(group, None, True)])
        asked = self.fake_network({group: [("169.254.7.7", OTHER_REPLY)]})
        self.assertIsNone(resolve(leader, "eth0", None, self.root / "no-arp"), "another device's name is not the leader's")
        # The leader's address is silent: the group is asked next.
        asked = self.fake_network({group: [(ip, FERROFISH_REPLY)]})
        self.assertEqual(resolve(leader, "eth0", None, table), "FF-PULSE-16-DX")
        self.assertEqual([a[0] for a in asked], [ip, group])
        # A reply from the leader's address carrying another ID is not believed; nor a reply from elsewhere.
        asked = self.fake_network({ip: [("169.254.7.7", FERROFISH_REPLY), (ip, OTHER_REPLY)]})
        self.assertIsNone(resolve(leader, "eth0", None, table))
        self.assertEqual([a[0] for a in asked], [ip, group])
        # One name and no ID from the leader's own address is its name; from the group it is not.
        asked = self.fake_network({ip: [(ip, NAME_ONLY_REPLY)], group: [(ip, NAME_ONLY_REPLY)]})
        self.assertEqual(resolve(leader, "eth0", None, table), "Old Box")
        self.assertIsNone(resolve(leader, "eth0", None, self.root / "no-arp"))
        # Nothing is asked for an identity that is not hex.
        asked = self.fake_network({})
        for bad in ("", "xyz", "$(reboot)$(reboot)", None):
            self.assertIsNone(resolve(bad, "eth0", None, table))
        self.assertEqual(asked, [])

    def test_leader_name_never_raises(self):
        resolve = self.web.resolve_dante_leader_name
        table = self.root / "arp"
        table.write_text(ARP_TABLE)

        def broken(target, local_ip, multicast):
            raise OSError("network is unreachable")
            yield  # pragma: no cover

        self.web._mdns_ask = broken
        self.assertIsNone(resolve("001dc11d27dc00000001", "eth0", None, table))
        self.web._mdns_ask = mock.Mock(side_effect=RuntimeError("anything"))
        self.assertIsNone(resolve("001dc11d27dc00000001", "eth0", None, table))

    def test_mdns_ask_sends_one_question_and_reads_replies(self):
        # The real socket code against a responder on the loopback interface.
        import socket as so
        import threading
        with so.socket(so.AF_INET, so.SOCK_DGRAM) as responder:
            responder.bind(("127.0.0.1", 0))
            responder.settimeout(2.0)
            got = []

            def serve():
                try:
                    packet, sender = responder.recvfrom(2048)
                except OSError:
                    return
                got.append(packet)
                responder.sendto(b"junk", sender)
                responder.sendto(FERROFISH_REPLY, sender)

            thread = threading.Thread(target=serve)
            thread.start()
            self.web.MDNS_PORT = responder.getsockname()[1]
            self.web.MDNS_TIMEOUT_S = 0.3
            started = time.monotonic()
            replies = list(self.web._mdns_ask("127.0.0.1", "127.0.0.1", multicast=False))
            thread.join()
        self.assertLess(time.monotonic() - started, 1.5)
        self.assertEqual(len(got), 1)
        self.assertEqual(self.web.parse_mdns_netaudio_names(got[0]), [])
        self.assertEqual(got[0][12:], b"\x0d_netaudio-cmc\x04_udp\x05local\x00\x00\x0c\x80\x01")
        self.assertEqual(replies, [("127.0.0.1", []), ("127.0.0.1", [("FF-PULSE-16-DX", "001dc11d27dc0000")])])
        # Nobody answering costs the timeout and nothing else.
        self.assertEqual(list(self.web._mdns_ask("127.0.0.1", None, multicast=False)), [])

    def test_clock_state_names_the_leader(self):
        clock = self.web.clock_state
        port = ("Slave", "001dc11d27dc00000001", 30.0)
        self.assertEqual(clock("active", "warn", port, leader_name="FF-PULSE-16-DX"),
                         {"state": "locked", "detail": "following FF-PULSE-16-DX",
                          "leader": "001dc11d27dc00000001", "leaderName": "FF-PULSE-16-DX"})
        self.assertEqual(clock("active", "warn", port, leader_name=None),
                         {"state": "locked", "detail": "following leader 001dc11d27dc00000001"})
        self.assertEqual(clock("active", "warn", port), clock("active", "warn", port, leader_name=""))
        self.assertEqual(clock("active", "warn", ("Slave", "", 1.0), leader_name="FF-PULSE-16-DX"),
                         {"state": "locked", "detail": "following FF-PULSE-16-DX", "leaderName": "FF-PULSE-16-DX"})
        # A name changes nothing about a port that follows nobody, or a stopped follower.
        self.assertNotIn("leaderName", clock("active", "warn", ("Master", "", 5.0), leader_name="X"))
        self.assertNotIn("leaderName", clock("active", "warn", ("Listening", "", 60.0), leader_name="X"))
        self.assertEqual(clock("inactive", "warn", port, leader_name="X")["state"], "no-leader")

    def test_collector_asks_for_the_leaders_name_once_and_keeps_it(self):
        leader = "001dc11d27dc00000001"
        path = self.root / "port-state"
        path.write_text(f"state=Slave port=1 leader={leader}\n")
        answers = ["FF-PULSE-16-DX"]
        calls = []

        def resolve(asked, iface, local_ip=None, arp_path=None):
            calls.append((asked, iface, local_ip))
            return answers[0]

        self.web.resolve_dante_leader_name = resolve
        clock = [1000.0]
        collector = self.web.Collector(self.root, self.root)
        with mock.patch.object(self.web.time, "monotonic", lambda: clock[0]):
            collector.refresh_leader_name("169.254.92.97")
            collector.refresh_leader_name("169.254.92.97")
            self.assertEqual(calls, [(leader, self.web.AOIP_INTERFACE, "169.254.92.97")], "asked once while the answer is fresh")
            clock[0] += self.web.LEADER_NAME_TTL_S - 1
            collector.refresh_leader_name(None)
            self.assertEqual(len(calls), 1)
            clock[0] += 2
            answers[0] = None
            collector.refresh_leader_name(None)
            self.assertEqual(len(calls), 2, "asked again after the hit's five minutes")
            self.assertEqual(collector._leader_name_cache[leader][1], "FF-PULSE-16-DX", "one silence does not unname the leader")
            clock[0] += self.web.LEADER_NAME_MISS_TTL_S - 1
            collector.refresh_leader_name(None)
            self.assertEqual(len(calls), 2)
            clock[0] += 2
            collector.refresh_leader_name(None)
            self.assertEqual(len(calls), 3, "a miss is asked again after thirty seconds")
            # A leader never named: the miss is remembered too.
            other = "00aabbccddee00000001"
            path.write_text(f"state=Slave port=1 leader={other}\n")
            collector.refresh_leader_name(None)
            collector.refresh_leader_name(None)
            self.assertEqual([c[0] for c in calls[3:]], [other])
            self.assertEqual(collector._leader_name_cache[other][1], None)
            # Not following, or no leader in the file: nothing is asked.
            for text in ("state=Master port=1 leader=\n", "state=Listening port=1 leader=\n", "state=Slave port=1 leader=\n"):
                path.write_text(text)
                clock[0] += 1000
                collector.refresh_leader_name(None)
            path.unlink()
            collector.refresh_leader_name(None)
            self.assertEqual(len(calls), 4)
            # The cache is bounded.
            answers[0] = "N"
            for index in range(40):
                path.write_text(f"state=Slave port=1 leader={index:012x}00000001\n")
                collector.refresh_leader_name(None)
            self.assertEqual(len(collector._leader_name_cache), self.web.LEADER_NAME_CACHE_MAX)

    def test_snapshot_carries_the_cached_name_and_the_fast_tier_never_asks(self):
        leader = "001dc11d27dc00000001"
        (self.root / "port-state").write_text(f"state=Slave port=1 leader={leader}\n")
        calls = []
        self.web.resolve_dante_leader_name = lambda *a, **k: calls.append(a) or "FF-PULSE-16-DX"
        collector = self.web.Collector(self.root, self.root)
        collector._slow = {"services": {"gadget": {"state": "active"}, "dante": {"state": "active"}, "statime": {"state": "active"}},
                           "profile": {"selected": "direct", "profiles": []}}
        collector._daemon = {"owner": {"present": False}}
        collector._fast = collector.collect_fast()
        self.assertEqual(collector.build()["clock"], {"state": "locked", "detail": f"following leader {leader}"})
        self.assertEqual(calls, [], "neither the fast tier nor a snapshot asks the network")
        self.web.run = lambda argv, timeout=4.0: None
        self.web.interface_address = lambda name: "169.254.92.97"
        collector.collect_slow()
        self.assertEqual(calls, [(leader, self.web.AOIP_INTERFACE, "169.254.92.97")], "the slow tier asks")
        for _ in range(3):
            collector._fast = collector.collect_fast()
            clock = collector.build()["clock"]
        clock.pop("timestamps")
        self.assertEqual(clock, {"state": "locked", "detail": "following FF-PULSE-16-DX", "leader": leader, "leaderName": "FF-PULSE-16-DX"})
        collector.collect_slow()
        self.assertEqual(len(calls), 1)
        # Another leader takes over: the old name is not shown for it.
        (self.root / "port-state").write_text("state=Slave port=1 leader=00aabbccddee00000001\n")
        self.assertEqual(collector.build()["clock"]["detail"], "following leader 00aabbccddee00000001")
        self.assertNotIn("leaderName", collector.build()["clock"])

    def test_existing_fields_are_still_there(self):
        snapshot = self.snapshot()
        for key in ("ok", "generated", "service", "host", "audio", "stack", "mode", "meters", "dsp", "owner",
                    "apply", "dspLive"):
            self.assertIn(key, snapshot)
        self.assertEqual(snapshot["service"]["version"], "1.23.0")
        self.assertEqual((snapshot["audio"]["inputs"], snapshot["audio"]["outputs"]), (16, 16))

    def test_a_32_wide_owner_makes_the_audio_32_wide(self):
        collector = self.web.Collector(self.root, self.root)
        collector._fast = collector.collect_fast()
        collector._slow = {"control": {"usbReturn": {"usb": 32}, "danteTx": {"usb": 32}}}
        audio = collector.build()["audio"]
        self.assertEqual((audio["inputs"], audio["outputs"]), (32, 32))
        collector._slow = {"control": {"usbReturn": {}, "danteTx": {}}}
        audio = collector.build()["audio"]
        self.assertEqual((audio["inputs"], audio["outputs"]), (16, 16))

    def test_the_dante_dsp_answer_runs_no_engine_probe(self):
        collector = self.web.Collector(self.root, self.root)
        calls = []
        self.web.run = lambda argv, timeout=4.0: calls.append(argv)
        dsp = collector.collect_dsp()
        self.assertIsNone(dsp["engine"])
        self.assertEqual(calls, [])

    def test_log_units(self):
        self.assertIn("usb16x16-dante.service", self.web.DANTE_LOG_UNITS["all"])
        self.assertNotIn("usb16x16-aes67.service", sum(self.web.DANTE_LOG_UNITS.values(), []))

    def test_interface_has_phc_sysfs_first_and_cached(self):
        sysfs = self.root / "sysfs"
        (sysfs / "eth0" / "ptp" / "ptp0").mkdir(parents=True)
        (sysfs / "eth0" / "ifindex").write_text("2\n")
        (sysfs / "eth1").mkdir(parents=True)
        (sysfs / "eth1" / "ifindex").write_text("3\n")
        self.web.NET_SYSFS = sysfs
        calls = []
        self.web.run = lambda argv, timeout=4.0: (calls.append(argv), "PTP Hardware Clock: 0\n")[1]

        # Sysfs ptp0 found without calling ethtool.
        self.assertTrue(self.web.interface_has_phc("eth0"))
        self.assertEqual(calls, [])

        # Missing sysfs falls back to ethtool and caches result per (iface, ifindex).
        with mock.patch.object(self.web.os, "access", return_value=True):
            self.assertTrue(self.web.interface_has_phc("eth1"))
            self.assertEqual(len(calls), 1)
            self.assertTrue(self.web.interface_has_phc("eth1"))
            self.assertEqual(len(calls), 1, "cached within 120s TTL")

            # New ifindex invalidates the cache.
            (sysfs / "eth1" / "ifindex").write_text("4\n")
            self.assertTrue(self.web.interface_has_phc("eth1"))
            self.assertEqual(len(calls), 2)

    def test_collect_owner_throttles_journalctl_once_fresh(self):
        collector = self.web.Collector(self.root, self.root)
        calls = []
        fresh_stamp = f"{time.time() - 5:.6f}"
        fresh_journal = f"{fresh_stamp} audio-dev usb16x16-dante[1]: OWNER t=10.0 gap_us_max=100\n"

        def fake_run(argv, timeout=8.0):
            calls.append(argv)
            return "" if len(calls) == 1 else fresh_journal

        self.web.run = fake_run
        # First poll returns empty -> stays unthrottled (10s).
        self.assertFalse(collector.collect_owner()["owner"]["present"])
        self.assertFalse(collector._owner_seen_fresh)
        # Second poll sees fresh OWNER line -> flips to throttled (30s).
        self.assertTrue(collector.collect_owner()["owner"]["present"])
        self.assertTrue(collector._owner_seen_fresh)
        self.assertEqual(len(calls), 2)
        # Third poll within 30s does not spawn journalctl.
        self.assertTrue(collector.collect_owner()["owner"]["present"])
        self.assertEqual(len(calls), 2)

    def test_port_state_and_dante_profiles_caches(self):
        port_path = self.root / "port-state"
        port_path.write_text("state=Slave port=1 leader=001dc1fffe0a0b0c0001\n")
        with mock.patch.object(self.web, "read_text", wraps=self.web.read_text) as rt:
            self.assertEqual(self.web.read_port_state(port_path)[:2], ("Slave", "001dc1fffe0a0b0c0001"))
            self.assertEqual(self.web.read_port_state(port_path)[:2], ("Slave", "001dc1fffe0a0b0c0001"))
            self.assertEqual(rt.call_count, 1)

        (self.root / "dsp" / "dante-room-a.dsp").write_text(ARTIFACT)
        conf = self.conf()
        with mock.patch.object(self.web, "artifact_title", wraps=self.web.artifact_title) as at:
            sel1, rows1 = self.web.dante_profiles(conf)
            sel2, rows2 = self.web.dante_profiles(conf)
            self.assertEqual((sel1, len(rows1)), ("direct", 2))
            self.assertEqual((sel2, len(rows2)), ("direct", 2))
            self.assertEqual(at.call_count, 1, "dante_profiles cached when dir and conf unchanged")


if __name__ == "__main__":
    unittest.main()


import json  # noqa: E402
import sys   # noqa: E402

sys.path.insert(0, str(HERE))
import test_web as base   # noqa: E402  (a module, so its TestCases are not collected twice)


class DanteRateRouteTests(base.ServerCase):
    """POST /api/apply/rate (web 1.23.0): the operator's sample-rate switcher."""

    def setUp(self):
        super().setUp()
        self.web._stack["name"] = "dante"
        self.inbox = self.spool / "inbox"
        self.set_snapshot()

    def set_snapshot(self, available=True, rate=48000, offered=(44100, 48000, 88200, 96000)):
        self.web.Handler.collector._snapshot = {
            "ok": True,
            "control": {"apply": {"available": available, "reason": None if available else "applier is inactive"}},
            "profile": {"selected": "direct", "profiles": []},
            "audio": {"sampleRate": rate, "inputs": 16, "outputs": 16, "offeredRates": list(offered)},
        }

    def post(self, body, headers=base.CHANGE, auth=True):
        data = body if isinstance(body, bytes) else json.dumps(body).encode()
        return self.call("POST", "/api/apply/rate", headers=headers, body=data, auth=auth)

    def requests(self):
        return [json.loads(p.read_text()) for p in sorted(self.inbox.glob("*.request"))]

    def test_an_offered_rate_is_queued_as_a_page_rate_request(self):
        status, _, data = self.post({"rate": 96000})
        self.assertEqual(status, 202, data)
        answer = json.loads(data)
        self.assertEqual({k: answer[k] for k in ("ok", "kind", "rate")}, {"ok": True, "kind": "rate", "rate": 96000})
        [request] = self.requests()
        self.assertEqual(request["id"], answer["id"])
        self.assertEqual((request["kind"], request["source"], request["rate"]), ("rate", "page", 96000))
        self.assertEqual(request["requestedBy"], f"page {self.USER}")
        self.assertIsNone(request["expectedProfile"])

    def test_refusals(self):
        for body, code in (({"rate": 32000}, 400), ({"rate": "96000"}, 400), ({"rate": True}, 400), ({}, 400),
                           ({"rate": 96000, "source": "usb"}, 400), ([96000], 400), (b"not json", 400),
                           ({"rate": 48000}, 409)):
            with self.subTest(body=body):
                status, _, data = self.post(body)
                self.assertEqual(status, code, data)
        self.set_snapshot(offered=(48000, 96000))
        status, _, data = self.post({"rate": 88200})
        self.assertEqual(status, 400, data)
        self.assertIn("not offered", json.loads(data)["error"])
        self.set_snapshot(offered=())
        self.assertEqual(self.post({"rate": 96000})[0], 400)
        self.assertEqual(self.requests(), [])

    def test_aes67_stack_is_refused(self):
        self.web._stack["name"] = "aes67"
        status, _, data = self.post({"rate": 96000})
        self.assertEqual(status, 409, data)
        self.assertEqual(self.requests(), [])

    def test_needs_apply_and_one_at_a_time(self):
        self.set_snapshot(available=False)
        status, _, data = self.post({"rate": 96000})
        self.assertEqual(status, 503, data)
        self.set_snapshot()
        self.assertEqual(self.post({"rate": 96000})[0], 202)
        self.assertEqual(self.post({"rate": 88200})[0], 409)
        self.assertEqual(len(self.requests()), 1)

    def test_gated_like_every_apply_route(self):
        status, _, _ = self.post({"rate": 96000}, headers={"Content-Type": "application/json"})
        self.assertEqual(status, 403, "no X-USB-AoIP header")
        status, _, _ = self.post({"rate": 96000}, headers={**base.CHANGE, "Origin": "http://evil.example"})
        self.assertEqual(status, 403, "foreign Origin")
        status, _, _ = self.post({"rate": 96000}, auth=False)
        self.assertEqual(status, 401, "not signed in")
        self.assertEqual(self.requests(), [])
