import importlib.machinery
import importlib.util
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FIXTURE = ROOT / "dsp-compiler" / "fixtures" / "pinned-strips-vector.dsp"
PINNED_KEY = "e4519c6cf9d9cb4da638be2d070ef14fd225184106354a1d84dd3e29ebe53d0d"


def _load(rel_path: str, name: str):
    path = str(ROOT / rel_path)
    loader = importlib.machinery.SourceFileLoader(name, path)
    spec = importlib.util.spec_from_loader(name, loader)
    mod = importlib.util.module_from_spec(spec)
    loader.exec_module(mod)
    return mod


apply_mod = _load("web-control/usb16x16-apply", "usb16x16_apply_strips_test")
web_mod = _load("web-control/usb16x16-web", "usb16x16_web_strips_test")


class StripsSectionTest(unittest.TestCase):
    def setUp(self):
        self.text = FIXTURE.read_text()

    def test_pinned_shape_key_matches_js_and_cpp(self):
        self.assertEqual(apply_mod.shape_key(self.text), PINNED_KEY)
        self.assertEqual(web_mod.shape_key(self.text), PINNED_KEY)

    def test_live_param_and_bypass_edits_preserve_shape(self):
        edited = (
            self.text
            .replace("bypass 0", "bypass 1", 1)
            .replace("comp 1 rms -18 4 6 10 100 2", "comp 0 peak -24 8 12 2 200 6", 1)
        )
        self.assertEqual(apply_mod.shape_key(edited), PINNED_KEY)
        self.assertEqual(web_mod.shape_key(edited), PINNED_KEY)

    def test_parse_artifact_reports_strips_and_cpu_budget(self):
        stats = apply_mod.parse_artifact(self.text, rate=48000)
        self.assertEqual(stats["stripsCount"], 2)
        self.assertEqual(stats["cpuUs"], 15.89)

    def test_unstable_strip_biquad_refused(self):
        # a2 = 1.0 violates |a2| < 1
        bad = self.text.replace(
            "0.9926026658962417 -1.9852053317924833 0.9926026658962417 -1.9851506153003714 0.9852600482845951",
            "1 0 0 0 1.0",
        )
        with self.assertRaises(apply_mod.Refused) as ctx:
            apply_mod.parse_artifact(bad, rate=48000)
        self.assertIn("unstable", str(ctx.exception))

    def test_overlapping_print_channels_refused(self):
        # Add a second print strip touching Dante channel 0 (already printed by console)
        bad = self.text.replace("count 2\n", "count 3\n").replace(
            "monitor 2\n",
            "strip talk print 1\nch 0\nbypass 0\ngate 0 gate peak -40 4 40 1 50 150\n"
            "eq 0\n1 0 0 0 0\n1 0 0 0 0\n1 0 0 0 0\n1 0 0 0 0\n"
            "comp 0 peak -18 4 6 10 100 0\nmonitor 2\n",
        )
        with self.assertRaises(apply_mod.Refused):
            apply_mod.parse_artifact(bad, rate=48000)

    def test_over_budget_artifact_refused(self):
        # Build an artifact at 96 kHz with 5 x 16ch monitor strips (80ch -> > 240 us/ms > 150 us ceiling)
        lines = [
            "usb16x16-dsp 1", "preset heavy", "rate 96000", "channels 16", "internal 1", "maxdelay 960",
            "expand 1", "0 0 1", "branch 0", "assign 1", "0 0 1", "output 0",
            "strips 1", "count 5",
        ]
        for i in range(5):
            lines.extend([
                f"strip s{i} monitor 16",
                "ch " + " ".join(str(c) for c in range(16)),
                "bypass 1",
                "gate 0 expander peak -40 4 40 1 50 150",
                "eq 0", "1 0 0 0 0", "1 0 0 0 0", "1 0 0 0 0", "1 0 0 0 0",
                "comp 0 peak -18 4 6 10 100 0",
            ])
        lines.extend([
            "monitor 2", "inputs usb 16 net 16 ext 80",
            "sets 1", "set mains speakers", "outs 1", "out 0 speaker 0",
            "sources 5",
        ])
        for i in range(5):
            lines.extend([f"source s{i} usb 16 1", f"0 {32 + i * 16} 1"])
        lines.extend(["offers 5"] + [f"0 {i}" for i in range(5)] + ["expandsets 1", "0", "folds 0", "end"])
        heavy = "\n".join(lines) + "\n"
        with self.assertRaises(apply_mod.Refused) as ctx:
            apply_mod.parse_artifact(heavy, rate=96000)
        self.assertIn("real-time budget", str(ctx.exception))

    def test_binary_loader_mark_and_web_refusal(self):
        with tempfile.TemporaryDirectory() as tmp:
            old_bin = Path(tmp) / "owner-old"
            new_bin = Path(tmp) / "owner-new"
            old_bin.write_bytes(b"ELF" + apply_mod.MONITOR_LOADER_MARK + apply_mod.SOURCES_LOADER_MARK)
            new_bin.write_bytes(
                b"ELF" + apply_mod.MONITOR_LOADER_MARK + apply_mod.SOURCES_LOADER_MARK + apply_mod.STRIPS_LOADER_MARK
            )
            self.assertFalse(apply_mod.binary_knows_strips(old_bin))
            self.assertTrue(apply_mod.binary_knows_strips(new_bin))
            self.assertFalse(web_mod.owner_knows_strips(old_bin))
            self.assertTrue(web_mod.owner_knows_strips(new_bin))

            # check_monitor_engine refuses strips on old binary, accepts on new binary.
            stats = apply_mod.parse_artifact(self.text, rate=48000)
            orig_apply = apply_mod.DANTE_OWNER
            try:
                apply_mod.DANTE_OWNER = old_bin
                applier = apply_mod.DanteApplier()
                with self.assertRaises(apply_mod.Refused) as ctx:
                    applier.check_monitor_engine(stats, "preset")
                self.assertIn("input strips", str(ctx.exception))
                apply_mod.DANTE_OWNER = new_bin
                applier.check_monitor_engine(stats, "preset")
            finally:
                apply_mod.DANTE_OWNER = orig_apply

            # Web early refusal respects owner_knows_strips.
            orig = web_mod.DANTE_OWNER
            orig_stack = web_mod.stack
            try:
                web_mod.stack = lambda: "dante"
                web_mod.DANTE_OWNER = old_bin
                msg = web_mod.monitor_section_refusal([self.text])
                self.assertIsNotNone(msg)
                self.assertIn("input strips", msg)
                web_mod.DANTE_OWNER = new_bin
                self.assertIsNone(web_mod.monitor_section_refusal([self.text]))
            finally:
                web_mod.DANTE_OWNER = orig
                web_mod.stack = orig_stack

    def test_parse_meters_reads_gr_lines_and_settles_stale_gr(self):
        tap = "TAP stage=dante-capture seq=5 frames=2400 position=12000 peak_dbfs=" + ",".join(["-12.0"] * 16) + \
              " rms_dbfs=" + ",".join(["-18.0"] * 16) + " clip=" + ",".join(["0"] * 16)
        text = (
            "METERS v=1 t_us=500000 window_frames=2400 writes=5\n"
            + tap + "\n"
            "GR source=usb seq=5 gate_db=-12.3 comp_db=-4.5\n"
            "GR source=console seq=5 gate_db=0.0 comp_db=-8.2\n"
        )
        parsed = web_mod.parse_meters(text)
        self.assertIsNotNone(parsed)
        self.assertIn("gr", parsed)
        self.assertEqual(parsed["gr"]["usb"], {"source": "usb", "sequence": 5, "gateDb": -12.3, "compDb": -4.5})
        self.assertEqual(parsed["gr"]["console"], {"source": "console", "sequence": 5, "gateDb": 0.0, "compDb": -8.2})

        # Without GR lines, `gr` is omitted so older meter snapshots keep exact shape.
        plain = web_mod.parse_meters("METERS v=1 t_us=1 window_frames=2400 writes=1\n" + tap + "\n")
        self.assertNotIn("gr", plain)

        # Settle stale GR readings back to 0.0 dB after METERS_FRESH_S.
        web_mod._gr_progress.clear()
        fresh = web_mod.settle_gr(parsed["gr"], 100.0)
        self.assertEqual(fresh["usb"]["compDb"], -4.5)
        self.assertFalse(fresh["usb"].get("idle", False))
        stale = web_mod.settle_gr(parsed["gr"], 100.0 + web_mod.METERS_FRESH_S + 1.0)
        self.assertEqual(stale["usb"]["gateDb"], 0.0)
        self.assertEqual(stale["usb"]["compDb"], 0.0)
        self.assertTrue(stale["usb"]["idle"])


if __name__ == "__main__":
    unittest.main()
