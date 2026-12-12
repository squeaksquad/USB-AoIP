#!/usr/bin/env python3
"""Tests for chanhole-match.py: python3 test_chanhole_match.py (from this directory)."""
import contextlib
import importlib.util
import io
import os
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("chanhole_match", os.path.join(HERE, "chanhole-match.py"))
cm = importlib.util.module_from_spec(spec)
spec.loader.exec_module(cm)


def lines(point, wall, frame, frames, channels, n0=1, jitter_us=0):
    """CHANHOLE lines of one event on several channels, as the owner prints them."""
    out = []
    for i, ch in enumerate(channels):
        w = wall + i * jitter_us / 1e6
        out.append(f"CHANHOLE n={n0 + i} wall={w:.6f} point={point} ch={ch} frame={frame} frames={frames}")
    return out


CH = range(2, 9)


def run(text, **kw):
    return cm.match(cm.parse(text), **kw)


class Match(unittest.TestCase):
    def test_single_event_matches(self):
        log = lines("out", 100.000, 5000, 32, CH) + lines("back", 100.006, 9000, 32, CH, jitter_us=3)
        r = run(log)
        self.assertEqual((r["groups_out"], r["groups_back"]), (1, 1))
        self.assertEqual(r["back"][0]["verdict"], "matched")
        self.assertAlmostEqual(r["back"][0]["delay_ms"], 6.0, places=3)
        self.assertEqual(r["back"][0]["frame_offset"], 4000)
        self.assertEqual(r["unmatched_out"], [])

    def test_pair_27_44_spacing(self):
        # The 16:49 shape: 27 then 44 frames, five frames apart, on channels 2-8.
        log = (lines("out", 50.000, 1000, 27, CH) + lines("out", 50.001, 1032, 44, CH)
               + lines("back", 50.007, 7000, 27, CH) + lines("back", 50.008, 7032, 44, CH))
        r = run(log)
        self.assertEqual([b["verdict"] for b in r["back"]], ["matched", "matched"])
        self.assertEqual(r["back"][1]["spacing"], "same")

    def test_spacing_differs(self):
        log = (lines("out", 50.000, 1000, 27, CH) + lines("out", 50.001, 1032, 44, CH)
               + lines("back", 50.007, 7000, 27, CH) + lines("back", 50.008, 7100, 44, CH))
        r = run(log)
        self.assertTrue(r["back"][1]["spacing"].startswith("differs"))

    def test_return_only_is_unmatched(self):
        log = lines("out", 10.0, 100, 64, CH) + lines("back", 30.0, 900, 64, CH)
        r = run(log)
        self.assertEqual(r["back"][0]["verdict"], "unmatched")
        self.assertEqual(len(r["unmatched_out"]), 1)

    def test_length_mismatch_is_unmatched(self):
        r = run(lines("out", 10.0, 100, 32, CH) + lines("back", 10.005, 900, 64, CH))
        self.assertEqual(r["back"][0]["verdict"], "unmatched")

    def test_negative_delay_not_matched(self):
        r = run(lines("back", 10.0, 900, 32, CH) + lines("out", 10.005, 100, 32, CH))
        self.assertEqual(r["back"][0]["verdict"], "unmatched")

    def test_two_candidates_ambiguous(self):
        log = (lines("out", 10.000, 100, 32, CH) + lines("out", 10.004, 900, 32, CH)
               + lines("back", 10.008, 5000, 32, CH))
        r = run(log)
        self.assertEqual(r["back"][0]["verdict"], "ambiguous")
        self.assertEqual(len(r["back"][0]["candidates"]), 2)
        self.assertEqual(len(r["unmatched_out"]), 2)

    def test_one_out_claimed_twice_ambiguous(self):
        log = (lines("out", 10.000, 100, 32, CH) + lines("back", 10.006, 5000, 32, CH)
               + lines("back", 10.012, 5400, 32, CH))
        r = run(log)
        self.assertEqual([b["verdict"] for b in r["back"]], ["ambiguous", "ambiguous"])

    def test_shared_candidate_with_ambiguous_group(self):
        log = (lines("out", 10.000, 100, 32, CH) + lines("out", 10.008, 800, 32, CH)
               + lines("back", 10.005, 5000, 32, CH) + lines("back", 10.012, 5600, 32, CH))
        self.assertEqual([b["verdict"] for b in run(log)["back"]], ["ambiguous", "ambiguous"])

    def test_channel_subset_is_partial(self):
        r = run(lines("out", 10.0, 100, 32, range(2, 9)) + lines("back", 10.005, 900, 32, range(2, 5)))
        self.assertEqual(r["back"][0]["verdict"], "partial")

    def test_disjoint_channels_unmatched_and_map(self):
        log = lines("out", 10.0, 100, 32, [1, 2]) + lines("back", 10.005, 900, 32, [9, 10])
        self.assertEqual(run(log)["back"][0]["verdict"], "unmatched")
        self.assertEqual(run(log, chmap={1: 9, 2: 10})["back"][0]["verdict"], "matched")

    def test_legacy_back_only_log(self):
        log = lines("back", 1.0, 10, 17, CH) + ["LINK owner=loop", "CHANHOLE garbage"]
        r = run(log)
        self.assertEqual((r["groups_out"], r["groups_back"]), (0, 1))
        self.assertEqual(r["back"][0]["verdict"], "unmatched")

    def test_cli_text_and_bound(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "owner.log")
            with open(path, "w") as f:
                f.write("\n".join(lines("out", 1.0, 10, 20, CH) + lines("back", 1.004, 50, 20, CH)) + "\n")
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                self.assertEqual(cm.main([path]), 0)
            self.assertIn("matched   back", buf.getvalue())
            with self.assertRaises(SystemExit):
                cm.main([path, "--max-lines", "3"])


if __name__ == "__main__":
    unittest.main()
