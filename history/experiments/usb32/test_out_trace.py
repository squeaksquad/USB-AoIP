#!/usr/bin/env python3
"""Tests for out-trace.py: python3 test_out_trace.py (from this directory)."""
import contextlib
import importlib.util
import io
import os
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("out_trace", os.path.join(HERE, "out-trace.py"))
ot = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ot)

HEAD = """# usb_aoip_out_trace v1
# gen=3 cap=40000 count={count} total={total} errors=0 qerrors=0
# start_mono_ns=1000000000 start_real_ns=1765500000000000000 stop_mono_ns={stop}
# read_mono_ns=8000000000 read_real_ns=1765500007000000000
# srate=96000 maxpacket=624 mult=2 req_bytes=1248 req_number=4 binterval=1 ssize=3 channels=32 speed=3
# flags: 0x1 ep_disabled 0x2 shutdown 0x4 no_substream 0x8 not_running 0x10 copied 0x20 period 0x40 requeued
gen\tidx\tmono_ns\tframe\tlength\tactual\tstatus\tqret\treq\thw_ptr\tflags
"""


def trace(rows, stop=0, total=None, trailer="complete"):
    """rows: (frame, actual[, status, flags, dt_intervals]); 125 us apart by default."""
    out, t = [], 1000000000
    for i, r in enumerate(rows):
        frame, actual = r[0], r[1]
        status = r[2] if len(r) > 2 else 0
        flags = r[3] if len(r) > 3 else 0x50
        t += 125000 * (r[4] if len(r) > 4 else 1)
        out.append("3\t%d\t%d\t%d\t1248\t%d\t%d\t0\t%d\t-1\t0x%x" % (i, t, frame, actual, status, i % 4, flags))
    end = ("# end complete gen=3 count=%d" % len(rows) if trailer == "complete"
           else "# end truncated gen=3 reset_by_gen=4")
    return HEAD.format(count=len(rows), total=total or len(rows), stop=stop) + "\n".join(out) + "\n" + end + "\n"


def run(text, **kw):
    h, e, tr = ot.parse(text)
    return ot.analyse(h, e, tr, **kw)


class Parse(unittest.TestCase):
    def test_header_and_rows(self):
        h, e, tr = ot.parse(trace([(5, 1152), (6, 1248)]))
        self.assertEqual(h["gen"], 3)
        self.assertEqual(h["maxpacket"], 624)
        self.assertEqual(len(e), 2)
        self.assertEqual(e[1]["actual"], 1248)
        self.assertEqual(e[1]["flags"], 0x50)
        self.assertEqual(e[0]["hw_ptr"], -1)
        self.assertEqual(tr["kind"], "complete")

    def test_truncated(self):
        r = run(trace([(5, 1152)], trailer="truncated"))
        self.assertEqual(r["trailer"]["kind"], "truncated")
        self.assertEqual(r["trailer"]["reset_by_gen"], "4")

    def test_not_a_trace(self):
        with self.assertRaises(ot.NotATrace):
            ot.parse("hello\n")


HEAD_V2 = (HEAD.replace("# usb_aoip_out_trace v1", "# usb_aoip_out_trace v2")
           .replace("speed=3\n# flags:",
                    "speed=3\n# span marker_bytes=3cc35aa5 lengths=1248,1344 measured=7 unarmed=1 expired=3 expired_written=2\n# flags:")
           .replace("\tflags\n", "\tflags\tspan\n"))


def trace_v2(rows):
    """rows: (frame, actual, status, span); 125 us apart."""
    out, t = [], 1000000000
    for i, (frame, actual, status, span) in enumerate(rows):
        t += 125000
        out.append("3\t%d\t%d\t%d\t1248\t%d\t%d\t0\t%d\t-1\t0x50\t%d"
                   % (i, t, frame, actual, status, i % 4, span))
    return (HEAD_V2.format(count=len(rows), total=len(rows), stop=0)
            + "\n".join(out) + "\n# end complete gen=3 count=%d\n" % len(rows))


class Span(unittest.TestCase):
    ROWS = [(1, 1152, 0, 1152), (2, 0, -61, 672), (3, 0, -61, 0),
            (4, 1152, 0, 1248), (5, 1248, 0, 1248), (6, 0, -61, 672),
            (7, 1152, 0, 1150), (8, 1152, 0, -1)]

    def test_v1_has_no_span(self):
        r = run(trace([(1, 1152), (2, 0, -61)]))
        self.assertEqual(r["header"]["version"], "v1")
        self.assertIsNone(r["span"])
        self.assertEqual(r["expired_runs"][0]["spans"], [])

    def test_v2_parse(self):
        h, e, tr = ot.parse(trace_v2(self.ROWS))
        self.assertEqual(h["version"], "v2")
        self.assertEqual(h["span"]["marker_bytes"], "3cc35aa5")
        self.assertEqual(h["span"]["expired_written"], "2")
        self.assertEqual(h["srate"], 96000)
        self.assertEqual([x["span"] for x in e][:3], [1152, 672, 0])

    def test_v2_summary(self):
        s = run(trace_v2(self.ROWS))["span"]
        self.assertEqual(s["expired"], {672: 2, 0: 1})
        self.assertEqual(s["expired_written"], 2)
        self.assertEqual((s["ok_equal"], s["ok_unmeasured"]), (2, 1))
        self.assertEqual(s["ok_over"], {(1152, 1248): 1})
        self.assertEqual(s["ok_under"], {(1152, 1150): 1})
        self.assertEqual((s["measured"], s["unmeasured"]), (7, 1))

    def test_v2_spans_per_run(self):
        r = run(trace_v2(self.ROWS))
        self.assertEqual([(g["idx"], g["count"], g["spans"]) for g in r["expired_runs"]],
                         [(1, 2, [672, 0]), (5, 1, [672])])

    def test_v2_bad_columns(self):
        with self.assertRaises(ot.NotATrace):
            ot.parse(trace_v2(self.ROWS).replace("\tflags\tspan\n", "\tflags\n"))
        with self.assertRaises(ot.NotATrace):
            ot.parse(trace([(1, 1152)]).replace("# usb_aoip_out_trace v1", "# usb_aoip_out_trace v3"))

    def test_v2_main_text_and_json(self):
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, "t.tsv")
            with open(p, "w") as fh:
                fh.write(trace_v2(self.ROWS))
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                self.assertEqual(ot.main([p]), 0)
            out = buf.getvalue()
            self.assertIn("expired (-61) spans: 0 x1, 672 x2; 2 written, 0 not measured", out)
            self.assertIn("success: span == actual 2, span > actual 1, span < actual 1, not measured 1", out)
            self.assertIn("span > actual (actual->span): 1152->1248 x1", out)
            self.assertIn("count 2 previous bytes 1152 spans 672 0", out)
            self.assertIn("generation counters measured 7 unarmed 1", out)
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                self.assertEqual(ot.main([p, "--json"]), 0)
            self.assertIn('"1152->1248": 1', buf.getvalue())
            self.assertIn('"expired_written": 2', buf.getvalue())


class Gaps(unittest.TestCase):
    def test_expired_with_consecutive_targets(self):
        r = run(trace([(4, 0, -61), (5, 1152), (6, 0, -61), (7, 0, -61),
                       (8, 1152), (9, 0, -61, 1)]))
        self.assertEqual(r["frame_gaps"], [])
        self.assertEqual([(g["frame"], g["count"], g["prev_actual"])
                          for g in r["expired_runs"]], [(4, 1, None), (6, 2, 1152)])

    def test_wrap_is_not_a_gap(self):
        r = run(trace([(16382, 1152), (16383, 1152), (0, 1152), (1, 1152)]))
        self.assertEqual(r["frame_mod"], 16384)
        self.assertEqual(r["frame_gaps"], [])
        self.assertEqual(r["time_gaps"], [])

    def test_gap_after_full_packet(self):
        r = run(trace([(10, 1152), (11, 1248), (13, 1152, 0, 0x50, 2), (14, 1152)]))
        self.assertEqual(len(r["frame_gaps"]), 1)
        g = r["frame_gaps"][0]
        self.assertEqual((g["delta"], g["missing"], g["prev_full"]), (2, 1, True))
        self.assertEqual(len(r["time_gaps"]), 1)
        self.assertEqual(r["time_gaps"][0]["missing_by_time"], 1)
        t = r["hypothesis"]
        self.assertEqual(t["H1_every_gap_after_full"], "HOLDS")
        self.assertEqual(t["H2_every_full_then_gap"], "HOLDS")
        self.assertEqual((t["full_packets"], t["full_then_gap"]), (1, 1))

    def test_gap_after_partial_packet_fails_h1(self):
        r = run(trace([(10, 1248), (11, 1152), (13, 1152), (14, 1152)]))
        t = r["hypothesis"]
        self.assertEqual(t["H1_every_gap_after_full"], "FAILS")
        self.assertEqual(t["H2_every_full_then_gap"], "FAILS")
        self.assertEqual(t["H1_counterexamples"][0]["idx"], 2)
        self.assertEqual(t["H2_counterexamples_idx"], [0])

    def test_one_full_transaction_counts_as_full(self):
        r = run(trace([(1, 624), (3, 1152)]))
        self.assertTrue(r["frame_gaps"][0]["prev_full"])

    def test_maxpacket_override(self):
        r = run(trace([(1, 1344), (3, 1152)]), maxpacket=672)
        self.assertTrue(r["frame_gaps"][0]["prev_full"])

    def test_teardown_and_after_stop_excluded(self):
        rows = [(1, 1152), (2, 1152), (9, 0, -104, 0x50), (0, 0, -108, 0x01)]
        stop = 1000000000 + 3 * 125000
        r = run(trace(rows, stop=stop))
        self.assertEqual(r["live"], 2)
        self.assertEqual(r["teardown_or_after_stop"], 2)
        self.assertEqual(r["frame_gaps"], [])
        self.assertEqual(r["status"][-104], 1)
        self.assertEqual(r["flags"]["ep_disabled"], 1)

    def test_frame_number_not_filled(self):
        r = run(trace([(0, 1152), (0, 1152), (0, 1152)]))
        self.assertFalse(r["frame_number_populated"])
        self.assertEqual(r["frame_gaps"], [])
        self.assertEqual(r["hypothesis"]["H1_every_gap_after_full"], "n/a")

    def test_small_counter_wraps_at_2048(self):
        r = run(trace([(2046, 1152), (2047, 1152), (0, 1152)]).replace("speed=3", "speed=2"))
        self.assertEqual(r["frame_mod"], 2048)
        self.assertEqual(r["frame_gaps"], [])

    def test_wall_clock_and_owner_match(self):
        text = trace([(10, 1248), (12, 1152, 0, 0x50, 2)])
        h, e, tr = ot.parse(text)
        w = ot.wall(h, e[1]["mono_ns"])
        self.assertAlmostEqual(w, 1765500000.000375, places=6)
        owner = [(w + 0.01, "FLOWTRACE dir=out kind=late wall=x"), (w + 1.0, "far")]
        r = ot.analyse(h, e, tr, owner=owner, window=0.05)
        self.assertEqual(r["frame_gaps"][0]["owner"], ["FLOWTRACE dir=out kind=late wall=x"])

    def test_main_text_and_json(self):
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, "t.tsv")
            with open(p, "w") as fh:
                fh.write(trace([(10, 1248), (12, 1152, 0, 0x50, 2)], total=40005))
            log = os.path.join(d, "o.log")
            with open(log, "w") as fh:
                fh.write("FLOWTRACE dir=out kind=prime t=1.0 wall=1765500000.000375 x\nnoise\n")
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                self.assertEqual(ot.main([p, "--owner-log", log]), 0)
            out = buf.getvalue()
            self.assertIn("frame gaps (delta != 1 mod 16384): 1", out)
            self.assertIn("H1 every gap follows a full packet: HOLDS", out)
            self.assertIn("past the cap", out)
            self.assertIn("owner: FLOWTRACE dir=out kind=prime", out)
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                self.assertEqual(ot.main([p, "--json"]), 0)
            self.assertIn('"frames_missing": 1', buf.getvalue())
            bad = os.path.join(d, "bad")
            with open(bad, "w") as fh:
                fh.write("x\n")
            with contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(ot.main([bad]), 2)


if __name__ == "__main__":
    unittest.main()
