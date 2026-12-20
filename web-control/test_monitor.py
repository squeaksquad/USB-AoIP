"""Tests for the monitor block (phase 3): usb16x16-web 1.9.0's state file,
its strict parsers for the three files of docs/web/MONITOR-FILES.md, the
remembered copy's debounce, GET and POST /api/monitor, the two apply routes;
and usb16x16-apply 1.11.0's monitor-limits and monitor-reference kinds and
its modinfo fallback for the support bundle.
Run from the repo root: python3 -m unittest web-control/test_monitor.py"""
import io
import http.client
import json
import os
import re
import stat
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_web as base            # noqa: E402  (modules, so their TestCases are not collected twice)
import test_apply as apply_tests   # noqa: E402
import test_dante_apply as dante_tests   # noqa: E402

CHANGE = base.CHANGE
REPO = Path(__file__).resolve().parent.parent
CONTRACT = REPO / "docs/web/MONITOR-FILES.md"
ZEROS = ",".join(["0"] * 16)


def contract_examples():
    """The three example files of MONITOR-FILES.md, in order: state, limits, status."""
    text = CONTRACT.read_text()
    blocks = re.findall(r"### Example\n\n```\n(.*?)```", text, re.S)
    assert len(blocks) == 3, len(blocks)
    return blocks


def status_text(sets=(("mains", "speakers", "full,stereo,mono"), ("phones", "headphones", "full,mono")),
                state="applied", seq="7", active="mains", outs=None):
    lines = [f'MONITOR v=1 gen=3 seq={seq} state={state} reason="" t_us=123456', f"active={active}", "dim_db=-20.0 subs=on"]
    for ident, kind, folds in sets:
        lines.append(f"set id={ident} kind={kind} level_db=-30.0 trim_db=0.0 dim=0 mute=0 fold=full folds={folds} gain_db=-30.0")
    if outs is None:
        outs = [f'out n={i} set={sets[0][0]} role=speaker label="Out {i + 1}"' for i in range(2)] if sets else []
    lines += outs
    lines += [f"solo={ZEROS} mute={ZEROS}", "end"]
    return "\n".join(lines) + "\n"


class Clock:
    def __init__(self):
        self.now = 1000.0

    def __call__(self):
        return self.now


class FormatTests(unittest.TestCase):
    """The parsers and writers, against the contract's own examples."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        root = Path(self.tmp.name)
        self.web = base.load(base.make_spool(root), root / "aes67.conf")
        self.state_example, self.limits_example, self.status_example = contract_examples()

    def tearDown(self):
        self.tmp.cleanup()

    def test_the_contracts_examples_parse_and_the_state_renders_back_byte_for_byte(self):
        seq, state = self.web.parse_monitor_state(self.state_example)
        self.assertEqual((seq, state["active"], list(state["sets"])), (42, "mains", ["mains", "nearfield", "phones"]))
        self.assertEqual(state["sets"]["nearfield"], {"levelDb": -24.0, "trimDb": -1.5, "dim": False, "mute": False,
                                                      "fold": "stereo"})
        self.assertEqual(state["outMute"], [False] * 14 + [True, True])
        self.assertEqual(self.web.render_monitor_state(seq, state), self.state_example)
        limits = self.web.parse_monitor_limits(self.limits_example)
        self.assertEqual((limits["maxDb"], limits["start"], limits["lock"]), (-6.0, "reference", True))
        self.assertEqual(limits["startDb"], -30.0)
        clamped = self.web.parse_monitor_limits(self.limits_example.replace("start_db=-30.0", "start_db=-1.0"))
        self.assertEqual(clamped["startDb"], -6.0, "start_db clamped to max_db by the reader")
        self.assertEqual(limits["refs"]["mains"], {"levelDb": -18.0, "note": "79 dB SPL C at the desk"})
        status = self.web.parse_monitor_status(self.status_example)
        self.assertEqual([s["id"] for s in status["sets"]], ["mains", "nearfield", "phones"])
        topology = self.web.monitor_topology(status)
        self.assertEqual([o["n"] for o in topology["sets"][1]["outputs"]], [4, 5, 3], "the shared sub is in both sets")
        self.assertEqual(self.web.monitor_effective(status)["sets"]["mains"]["gainDb"], -18.5)

    def test_the_applier_reads_and_writes_the_limits_the_same_way(self):
        limits = apply_tests.apply_module.parse_monitor_limits(self.limits_example)
        self.assertEqual(limits, self.web.parse_monitor_limits(self.limits_example))
        raw = self.limits_example.replace("start_db=-30.0", "start_db=-36.0")
        self.assertEqual(apply_tests.apply_module.render_monitor_limits(apply_tests.apply_module.parse_monitor_limits(raw)),
                         raw, "a file already within its limits renders back byte for byte")

    def test_state_round_trip_keeps_numbers_to_one_decimal(self):
        state = self.web.empty_monitor_state()
        state["sets"]["a"] = {"levelDb": -0.04, "trimDb": 11.96, "dim": True, "mute": False, "fold": "5.1"}
        state["active"] = "a"
        text = self.web.render_monitor_state(9, state)
        self.assertIn("set id=a level_db=0.0 trim_db=12.0 dim=1 mute=0 fold=5.1\n", text, "never -0.0")
        self.assertEqual(self.web.parse_monitor_state(text)[1]["sets"]["a"]["levelDb"], 0.0)

    def test_hostile_state_files_are_refused(self):
        good = self.state_example
        many = good.replace("solo=", "".join(f"set id=s{i} level_db=-1.0 trim_db=0.0 dim=0 mute=0 fold=full\n"
                                              for i in range(14)) + "solo=")
        cases = {
            "no end": good.replace("end\n", ""),
            "after end": good + "set id=x level_db=0.0 trim_db=0.0 dim=0 mute=0 fold=full\n",
            "no final newline": good[:-1],
            "nan": good.replace("dim_db=-20.0", "dim_db=nan"),
            "inf": good.replace("level_db=-18.5", "level_db=inf"),
            "exponent": good.replace("level_db=-18.5", "level_db=-1e1"),
            "no decimal": good.replace("level_db=-18.5", "level_db=-18"),
            "two decimals": good.replace("level_db=-18.5", "level_db=-18.55"),
            "out of range": good.replace("level_db=-18.5", "level_db=0.5"),
            "trim out of range": good.replace("trim_db=-1.5", "trim_db=-12.1"),
            "upper-case id": good.replace("id=mains", "id=Mains"),
            "digit first": good.replace("id=mains", "id=1mains"),
            "long id": good.replace("id=phones", "id=" + "p" * 33),
            "bad fold": good.replace("fold=stereo", "fold=Stereo"),
            "duplicate set": good.replace("id=nearfield", "id=mains"),
            "17 sets": many,
            "active not listed": good.replace("active=mains", "active=sub"),
            "order": good.replace("dim_db=-20.0\nsubs=on\n", "subs=on\ndim_db=-20.0\n"),
            "carriage return": good.replace("\n", "\r\n"),
            "15 flags": good.replace("solo=" + ZEROS, "solo=" + ",".join(["0"] * 15)),
            "a 2 flag": good.replace("solo=0,", "solo=2,"),
            "extra space": good.replace("dim=0 mute=0 fold=full", "dim=0  mute=0 fold=full", 1),
            "unknown key": good.replace("fold=full\n", "fold=full gain=1\n", 1),
            "version 2": good.replace("v=1", "v=2"),
            "seq not a number": good.replace("seq=42", "seq=-1"),
        }
        self.assertEqual(len(self.web.parse_monitor_state(many.replace("set id=s13 level_db=-1.0 trim_db=0.0 dim=0 mute=0 fold=full\n", ""))[1]["sets"]), 16,
                         "sixteen sets are allowed")
        for name, text in cases.items():
            with self.assertRaises(ValueError, msg=name):
                self.web.parse_monitor_state(text)

    def test_hostile_status_files_are_refused(self):
        good = status_text()
        self.web.parse_monitor_status(good)
        cases = {
            "fold not offered": good.replace("fold=full folds=full,mono", "fold=stereo folds=full,mono"),
            "folds without full": good.replace("folds=full,mono", "folds=mono"),
            "repeated fold": good.replace("folds=full,mono", "folds=full,full"),
            "out for an unknown set": good.replace("set=mains role", "set=nobody role", 1),
            "output 16": good.replace("out n=0 ", "out n=16 "),
            "repeated output": good.replace("out n=1 ", "out n=0 "),
            "gain inf": good.replace("gain_db=-30.0", "gain_db=inf", 1),
            "quote in label": good.replace('label="Out 1"', 'label="Out "1"'),
            "backslash in label": good.replace('label="Out 1"', 'label="Out \\1"'),
            "unknown state": good.replace("state=applied", "state=running"),
            "no end": good.replace("end\n", ""),
        }
        moved = good.split("\n")
        moved.insert(3, moved.pop(5))      # an out line between the set lines
        cases["out between sets"] = "\n".join(moved)
        for name, text in cases.items():
            with self.assertRaises(ValueError, msg=name):
                self.web.parse_monitor_status(text)
        muted = self.web.parse_monitor_status(good.replace("gain_db=-30.0", "gain_db=-inf", 1))
        self.assertIsNone(muted["sets"][0]["gainDb"])
        self.assertIsNone(json.loads(json.dumps(self.web.monitor_effective(muted)))["sets"]["mains"]["gainDb"])
        shared = self.web.parse_monitor_status(status_text(outs=['out n=3 set=mains role=sub label="Sub"',
                                                                 'out n=3 set=phones role=sub label="Sub"']))
        self.assertEqual(len(shared["outputs"]), 2, "a shared sub repeats with another set")
        listed = self.web.parse_monitor_status(good.replace("folds=full,mono", "folds=full,mono,off"))
        self.assertEqual(listed["sets"][1]["folds"], ["full", "mono"], "off is the compiler's, never offered")
        with self.assertRaises(ValueError, msg="a set reported in off"):
            self.web.parse_monitor_status(good.replace("fold=full folds=full,mono", "fold=off folds=full,mono,off"))

    def test_hostile_limits_files_are_refused(self):
        good = self.limits_example
        for name, text in {"max_db too low": good.replace("max_db=-6.0", "max_db=-30.1"),
                           "start rule": good.replace("start=reference", "start=loud"),
                           "lock 2": good.replace("lock=1", "lock=2"),
                           "note quote": good.replace('note=""', 'note="a"b"'),
                           "note too long": good.replace('note=""', 'note="' + "x" * 65 + '"'),
                           "repeated ref": good.replace("ref id=nearfield", "ref id=mains"),
                           "no end": good.replace("end\n", ""),
                           "order": good.replace("start=reference\nstart_db=-30.0", "start_db=-30.0\nstart=reference")}.items():
            with self.assertRaises(ValueError, msg=name):
                self.web.parse_monitor_limits(text)
            with self.assertRaises(ValueError, msg=f"applier: {name}"):
                apply_tests.apply_module.parse_monitor_limits(text)

    def test_reading_never_follows_a_link_or_blocks_and_is_bounded(self):
        root = Path(self.tmp.name)
        target = root / "target"
        target.write_text(self.state_example)
        os.symlink(target, root / "link")
        with self.assertRaises(OSError):
            self.web.read_monitor_file(root / "link", 8192)
        os.mkfifo(root / "fifo")
        with self.assertRaises(ValueError):
            self.web.read_monitor_file(root / "fifo", 8192)
        (root / "big").write_text("x" * 8193)
        with self.assertRaises(ValueError):
            self.web.read_monitor_file(root / "big", 8192)
        (root / "utf8").write_bytes(self.state_example.replace("mains", "mäins").encode())
        with self.assertRaises(ValueError):
            self.web.read_monitor_file(root / "utf8", 8192)
        with self.assertRaises(FileNotFoundError):
            self.web.read_monitor_file(root / "absent", 8192)

    def test_limits_absent_present_invalid(self):
        self.assertEqual(self.web.read_monitor_limits(), {**self.web.default_monitor_limits(), "file": "absent"})
        path = self.web.APPLY_STATE / "monitor-limits"
        path.write_text(self.limits_example)
        self.assertEqual(self.web.read_monitor_limits()["file"], "present")
        path.write_text("MONITOR-LIMITS v=1\nmax_db=nan\n")
        self.assertEqual(self.web.read_monitor_limits(), {**self.web.default_monitor_limits(), "file": "invalid"})


class StoreTests(unittest.TestCase):
    """MonitorStore: the run file, the remembered copy, read-back and adoption."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        root = Path(self.tmp.name)
        self.web = base.load(base.make_spool(root), root / "aes67.conf")
        self.run_dir, self.keep_dir = root / "run", root / "keep"
        self.run_dir.mkdir()
        self.keep_dir.mkdir()
        self.clock = Clock()
        self.status = self.web.parse_monitor_status(status_text())
        self.stderr = mock.patch.object(sys, "stderr", new=io.StringIO())
        self.stderr.start()

    def tearDown(self):
        self.stderr.stop()
        self.tmp.cleanup()

    def store(self):
        return self.web.MonitorStore(self.run_dir, self.keep_dir, clock=self.clock)

    def run_file(self):
        return self.run_dir / "state"

    def keep_file(self):
        return self.keep_dir / "state"

    def test_nothing_is_written_until_a_change(self):
        store = self.store()
        self.assertEqual(store.view(self.status)[1], 0)
        self.assertFalse(self.run_file().exists())
        self.assertFalse(store.tick())
        self.assertFalse(store.flush())
        self.assertEqual(list(self.keep_dir.iterdir()), [])

    def test_a_change_writes_the_run_file_0644_whatever_the_umask(self):
        old = os.umask(0o027)
        try:
            store = self.store()
            state, seq = store.change({"set": "mains", "levelDb": -20.0}, self.status, 0.0)
            self.clock.now += 5
            self.assertTrue(store.tick())
        finally:
            os.umask(old)
        self.assertEqual(seq, 1)
        for path in (self.run_file(), self.keep_file()):
            self.assertEqual(stat.S_IMODE(path.stat().st_mode), 0o644, path)
        self.assertEqual([p.name for p in self.run_dir.iterdir()], ["state"], "no temporary file left")
        seq, parsed = self.web.parse_monitor_state(self.run_file().read_text())
        self.assertEqual((seq, parsed["sets"]["mains"]["levelDb"]), (1, -20.0))
        self.assertEqual(list(parsed["sets"]), ["mains", "phones"], "every set of the running preset is listed")
        self.assertEqual(parsed["sets"]["phones"]["levelDb"], -30.0, "a new set starts at the owner's values")
        self.assertEqual(state, parsed)

    def test_seq_continues_from_the_run_file_read_back(self):
        store = self.store()
        for level in (-20.0, -21.0, -22.0):
            store.change({"set": "mains", "levelDb": level}, self.status, 0.0)
        again = self.store()
        self.assertTrue(again.run_written)
        state, seq = again.view(self.status)
        self.assertEqual((seq, state["sets"]["mains"]["levelDb"]), (3, -22.0))
        self.assertEqual(again.change({"set": "mains", "mute": True}, self.status, 0.0)[1], 4)

    def test_the_remembered_copy_is_written_2_s_after_the_last_change(self):
        store = self.store()
        store.change({"set": "mains", "levelDb": -20.0, }, self.status, 0.0)
        self.clock.now += 1.5
        store.change({"set": "mains", "levelDb": -19.0}, self.status, 0.0)   # a drag goes on
        self.clock.now += 1.9
        self.assertFalse(store.tick())
        self.assertFalse(self.keep_file().exists())
        store.change({"solo": [True] + [False] * 15}, self.status, 0.0)
        self.clock.now += 2.0
        self.assertTrue(store.tick())
        seq, kept = self.web.parse_monitor_state(self.keep_file().read_text())
        self.assertEqual((seq, kept["sets"]["mains"]["levelDb"]), (3, -19.0))
        self.assertEqual(kept["solo"], [False] * 16, "solo is not remembered")
        self.assertTrue(self.web.parse_monitor_state(self.run_file().read_text())[1]["solo"][0], "it is in the run file")
        self.clock.now += 10
        self.assertFalse(store.tick(), "once per change, not every period")

    def test_flush_on_a_clean_stop_writes_an_unwritten_change(self):
        store = self.store()
        store.change({"dimDb": -12.0}, self.status, 0.0)
        self.assertTrue(store.flush())
        self.assertEqual(self.web.parse_monitor_state(self.keep_file().read_text())[1]["dimDb"], -12.0)
        self.assertFalse(store.flush(), "nothing left to write")

    def test_after_a_boot_the_remembered_copy_is_remembered_and_not_written(self):
        state = self.web.empty_monitor_state()
        state["sets"]["mains"] = {"levelDb": -12.0, "trimDb": 0.0, "dim": False, "mute": False, "fold": "full"}
        state["solo"] = [True] * 16
        self.keep_file().write_text(self.web.render_monitor_state(41, state))
        store = self.store()
        self.assertFalse(self.run_file().exists())
        self.assertFalse(store.run_written)
        view, seq = store.view(self.status)
        self.assertEqual((seq, view["sets"]["mains"]["levelDb"], view["solo"]), (41, -12.0, [False] * 16))
        self.assertFalse(self.run_file().exists(), "a view does not write the run file")
        self.assertEqual(store.change({"subs": False}, self.status, 0.0)[1], 42, "seq continues from the copy")

    def test_the_owners_start_is_adopted_and_written_to_the_run_file_at_once(self):
        state = self.web.empty_monitor_state()
        state["sets"]["mains"] = {"levelDb": -3.0, "trimDb": 0.0, "dim": False, "mute": False, "fold": "full"}
        state["dimDb"] = -10.0
        self.keep_file().write_text(self.web.render_monitor_state(5, state))
        start = self.web.parse_monitor_status(status_text(state="start", seq="none", active="phones"))
        store = self.store()
        view, seq = store.view(start)
        self.assertEqual((view["sets"]["mains"]["levelDb"], view["active"]), (-30.0, "phones"),
                         "the owner's start rule wins over the remembered -3.0")
        self.assertEqual(view["dimDb"], -10.0, "dim_db is not among what is adopted")
        self.assertEqual(seq, 6, "adopting is a write: seq one more than the remembered copy's")
        self.assertTrue(store.run_written)
        written_seq, written = self.web.parse_monitor_state(self.run_file().read_text())
        self.assertEqual((written_seq, written), (6, view),
                         "so an owner restart before any knob move finds a run file and does not apply its start rule again")
        state, seq = store.change({"set": "phones", "trimDb": 1.0}, start, 0.0)
        self.assertEqual((state["sets"]["mains"]["levelDb"], state["sets"]["phones"]["trimDb"], seq), (-30.0, 1.0, 7))
        later = self.web.parse_monitor_status(status_text(state="start").replace("level_db=-30.0", "level_db=-40.0"))
        self.assertEqual(store.view(later)[0]["sets"]["mains"]["levelDb"], -30.0, "not once the run file is ours")

    def test_a_failed_write_after_adopting_follows_in_memory_and_tries_again(self):
        start = self.web.parse_monitor_status(status_text(state="start", seq="none"))
        store = self.store()
        self.run_dir.rmdir()
        view, seq = store.view(start)
        self.assertEqual((view["sets"]["mains"]["levelDb"], seq, store.run_written), (-30.0, 0, False))
        self.assertIn("after adopting the owner's start", sys.stderr.getvalue())
        self.run_dir.mkdir()
        self.assertEqual(store.view(start)[1], 1)
        self.assertTrue(self.run_file().exists())

    def test_the_run_loop_adopts_without_a_page(self):
        import threading
        start = self.web.parse_monitor_status(status_text(state="start", seq="none"))
        store = self.store()
        stop = threading.Event()
        looks = []

        def status():
            looks.append(1)
            stop.set()
            return start
        store.run(stop, period=0.0, status=status)
        self.assertEqual(len(looks), 1)
        self.assertTrue(self.run_file().exists(), "the run file is written after a boot even with no GET")

    def test_a_status_other_than_start_is_not_adopted(self):
        store = self.store()
        applied = self.web.parse_monitor_status(status_text(state="applied"))
        self.assertEqual(store.view(applied)[0]["sets"], {})

    def test_a_bad_run_file_is_discarded_with_a_log_line(self):
        self.run_file().write_text("MONITOR-STATE v=1 seq=9\nactive=all\n")
        state = self.web.empty_monitor_state()
        self.keep_file().write_text(self.web.render_monitor_state(4, state))
        store = self.store()
        self.assertFalse(store.run_written)
        self.assertEqual(store.seq, 4, "the remembered copy instead")
        self.assertIn(f"monitor: {self.run_file()} discarded", sys.stderr.getvalue())

    def test_a_link_at_the_run_path_is_neither_read_nor_written_through(self):
        target = Path(self.tmp.name) / "elsewhere"
        target.write_text(self.web.render_monitor_state(77, self.web.empty_monitor_state()))
        os.symlink(target, self.run_file())
        store = self.store()
        self.assertEqual(store.seq, 0, "the link is not read")
        store.change({"subs": False}, self.status, 0.0)
        self.assertFalse(self.run_file().is_symlink(), "the rename replaced the link itself")
        self.assertIn("seq=77", target.read_text(), "the link's target is untouched")

    def test_an_unwritable_run_directory_changes_nothing(self):
        store = self.store()
        self.run_dir.rmdir()
        with self.assertRaises(OSError):
            store.change({"subs": False}, self.status, 0.0)
        self.assertEqual((store.seq, store.state["subs"], store.dirty), (0, True, False))

    def test_sixteen_sets_at_most_the_remembered_ones_go_first(self):
        state = self.web.empty_monitor_state()
        for i in range(15):
            state["sets"][f"old{i}"] = {"levelDb": -1.0, "trimDb": 0.0, "dim": False, "mute": False, "fold": "full"}
        state["active"] = "old0"
        self.run_file().write_text(self.web.render_monitor_state(1, state))
        store = self.store()
        state, _ = store.change({"set": "mains", "levelDb": -5.0}, self.status, 0.0)
        self.assertEqual(len(state["sets"]), 16)
        self.assertEqual(list(state["sets"])[-2:], ["mains", "phones"])
        self.assertNotIn("old0", state["sets"])
        self.assertEqual(state["active"], "all", "the active set went with it")
        self.web.parse_monitor_state(self.run_file().read_text())


class MonitorServerCase(base.ServerCase):
    def setUp(self):
        super().setUp()
        root = Path(self.tmp.name)
        self.web._stack["name"] = "dante"
        self.status_path = root / "monitor.status"
        self.web.MONITOR_STATUS = self.status_path
        self.run_dir, self.keep_dir = root / "monitor-run", root / "monitor-keep"
        self.run_dir.mkdir()
        self.keep_dir.mkdir()
        self.clock = Clock()
        self.web.Handler.monitor = self.web.MonitorStore(self.run_dir, self.keep_dir, clock=self.clock)
        self.inbox = self.spool / "inbox"
        self.state = self.spool / "state"
        self.set_snapshot()
        self.write_status(status_text())
        # The event streams' wakeup and its watcher, as main() wires them.
        self.events = self.web.MonitorEvents()
        self.web.Handler.monitor.events = self.events
        self.web.Handler.monitor_events = self.events
        self.events_stop = threading.Event()
        collector = self.web.Handler.collector
        threading.Thread(target=self.events.watch, args=(self.events_stop, lambda: self.web.monitor_signature(collector), 0.02),
                         daemon=True).start()

    def tearDown(self):
        self.events.close()
        self.events_stop.set()
        super().tearDown()

    def open_events(self, auth=True, headers=None):
        """GET /api/monitor/events, the response left open for read_event."""
        connection = http.client.HTTPConnection("127.0.0.1", self.port, timeout=5)
        sent = dict(self.basic() if auth else {})
        sent.update(headers or {})
        connection.request("GET", "/api/monitor/events", headers=sent)
        response = connection.getresponse()
        self.addCleanup(connection.close)
        return response

    @staticmethod
    def read_event(response):
        """The next event as (name, data), or ("comment", text). None at the stream's end."""
        name, data = None, []
        while True:
            line = response.readline()
            if not line:
                return None
            line = line.decode().rstrip("\n")
            if line == "":
                if name or data:
                    return name or "message", "\n".join(data)
                continue
            if line.startswith(":"):
                return "comment", line[1:].strip()
            field, _, value = line.partition(": ")
            if field == "event":
                name = value
            elif field == "data":
                data.append(value)

    def set_snapshot(self, dante="active", apply=True):
        self.web.Handler.collector._snapshot = {
            "ok": True, "services": {"dante": {"unit": "usb16x16-dante.service", "state": dante}},
            "control": {"apply": {"available": apply, "reason": None if apply else "applier is inactive"}},
            "profile": {"selected": "direct", "profiles": []},
        }

    def write_status(self, text):
        temporary = self.status_path.with_name(".status.tmp")
        temporary.write_text(text)
        os.replace(temporary, self.status_path)

    def post(self, body, headers=CHANGE, auth=True, route="/api/monitor"):
        data = body if isinstance(body, bytes) else json.dumps(body).encode()
        status, _, data = self.call("POST", route, headers=headers, body=data, auth=auth)
        return status, json.loads(data) if data else None

    def get(self):
        status, response, data = self.call("GET", "/api/monitor")
        self.assertEqual(status, 200)
        self.assertEqual(response.getheader("Cache-Control"), "no-store")
        return json.loads(data)

    def run_state(self):
        return self.web.parse_monitor_state((self.run_dir / "state").read_text())

    def requests(self):
        return [json.loads(p.read_text()) for p in sorted(self.inbox.glob("*.request"))]


class MonitorRouteTests(MonitorServerCase):
    def test_get_carries_state_effective_topology_and_limits(self):
        answer = self.get()
        self.assertEqual(set(answer), {"ok", "available", "version", "state", "effective", "topology", "limits", "seq"})
        self.assertEqual(answer["version"], 1, "a version 1 owner")
        self.assertTrue(answer["available"])
        self.assertEqual(answer["seq"], 0)
        self.assertEqual(answer["effective"]["sets"]["mains"]["kind"], "speakers")
        self.assertEqual(answer["topology"]["sets"][0],
                         {"id": "mains", "kind": "speakers", "folds": ["full", "stereo", "mono"],
                          "outputs": [{"n": 0, "role": "speaker", "label": "Out 1"},
                                      {"n": 1, "role": "speaker", "label": "Out 2"}]})
        self.assertEqual(answer["limits"], {**self.web.default_monitor_limits(), "file": "absent"})

    def test_unavailable_without_a_status_or_the_service_or_on_aes67(self):
        self.status_path.unlink()
        answer = self.get()
        self.assertEqual((answer["ok"], answer["available"]), (True, False))
        self.assertIn("limits", answer)
        self.assertNotIn("state", answer)
        self.write_status("MONITOR v=1 nonsense\n")
        self.assertFalse(self.get()["available"])
        self.write_status(status_text())
        self.set_snapshot(dante="inactive")
        self.assertIn("inactive", self.get()["reason"])
        self.set_snapshot()
        self.web._stack["name"] = "aes67"
        self.assertFalse(self.get()["available"])

    def test_a_status_changed_on_disk_is_read_again(self):
        self.assertEqual(len(self.get()["topology"]["sets"]), 2)
        self.write_status(status_text(sets=(("mains", "speakers", "full"),)))
        self.assertEqual(len(self.get()["topology"]["sets"]), 1)

    def test_the_reserved_off_fold_is_never_offered_or_taken(self):
        # Two speaker sets: the owner engages `off` on the set not playing and
        # may list it; the page never sees it and cannot ask for it.
        self.write_status(status_text(sets=(("mains", "speakers", "full,stereo,off"), ("near", "speakers", "full,off"))))
        topology = self.get()["topology"]["sets"]
        self.assertEqual([s["folds"] for s in topology], [["full", "stereo"], ["full"]])
        for body in ({"set": "near", "fold": "off"}, {"sets": ["mains", "near"], "fold": "off"}):
            self.assertEqual(self.post(body)[0], 409, body)
        self.assertEqual(self.post({"active": "near"})[0], 200)

    def test_a_level_post_writes_the_run_file_at_once(self):
        status, answer = self.post({"set": "mains", "levelDb": -21.37})
        self.assertEqual(status, 200, answer)
        self.assertEqual(set(answer), {"ok", "version", "seq", "state"})
        self.assertEqual((answer["seq"], answer["state"]["sets"]["mains"]["levelDb"]), (1, -21.4))
        seq, state = self.run_state()
        self.assertEqual((seq, state["sets"]["mains"]["levelDb"]), (1, -21.4))
        self.assertEqual(stat.S_IMODE((self.run_dir / "state").stat().st_mode), 0o644)
        self.assertEqual(self.get()["state"], answer["state"])

    def test_every_kind_of_change(self):
        for body in ({"set": "phones", "trimDb": -3.0, "dim": True, "mute": True, "fold": "mono"},
                     {"active": "phones"}, {"active": "all"}, {"dimDb": -40.0}, {"subs": False},
                     {"solo": [True, False] * 8}, {"outMute": [False] * 15 + [True]}):
            status, answer = self.post(body)
            self.assertEqual(status, 200, (body, answer))
        state = self.run_state()[1]
        self.assertEqual(state["sets"]["phones"], {"levelDb": -30.0, "trimDb": -3.0, "dim": True, "mute": True, "fold": "mono"})
        self.assertEqual((state["active"], state["dimDb"], state["subs"]), ("all", -40.0, False))
        self.assertEqual(state["solo"], [True, False] * 8)
        self.assertTrue(state["outMute"][15])
        status, answer = self.post({"clearSolo": True})
        self.assertEqual((status, answer["state"]["solo"], answer["seq"]), (200, [False] * 16, 8))

    def test_the_validation_matrix(self):
        sixteen = [False] * 16
        refused = [
            {}, [], "x", {"bogus": 1}, {"set": "mains"}, {"levelDb": -10.0},
            {"set": "Mains", "levelDb": -1.0}, {"set": 3, "levelDb": -1.0}, {"set": "a" * 33, "levelDb": -1.0},
            {"set": "mains", "levelDb": "-10"}, {"set": "mains", "levelDb": True}, {"set": "mains", "levelDb": None},
            {"set": "mains", "levelDb": 0.5}, {"set": "mains", "levelDb": -96.1}, {"set": "mains", "levelDb": 1e400},
            {"set": "mains", "levelDb": 10 ** 400}, {"set": "mains", "trimDb": 12.5}, {"set": "mains", "dim": 1},
            {"set": "mains", "mute": "true"}, {"set": "mains", "fold": "Full"}, {"set": "mains", "fold": "x" * 17},
            {"active": "Mains"}, {"active": None}, {"dimDb": -41}, {"dimDb": 1}, {"subs": "on"},
            {"solo": sixteen[:15]}, {"solo": sixteen + [False]}, {"solo": [0] * 16}, {"outMute": "0" * 16},
            {"clearSolo": False}, {"clearSolo": True, "solo": sixteen},
        ]
        for body in refused:
            status, answer = self.post(body)
            self.assertEqual(status, 400, (body, answer))
        for text in (b'{"set": "mains", "levelDb": NaN}', b'{"set": "mains", "levelDb": -Infinity}', b"not json"):
            status, _ = self.post(text)
            self.assertEqual(status, 400, text)
        status, _ = self.post({"set": "mains", "levelDb": -1.0, "pad": "x" * 5000})
        self.assertEqual(status, 400, "a body over 4096 bytes")
        self.assertFalse((self.run_dir / "state").exists(), "nothing refused was written")
        for body in ({"set": "mains", "levelDb": -96}, {"set": "mains", "levelDb": 0}, {"dimDb": 0}, {"set": "mains", "trimDb": 12}):
            self.assertEqual(self.post(body)[0], 200, body)

    def test_sets_applies_the_same_fields_to_several_sets_in_one_write(self):
        status, answer = self.post({"sets": ["mains", "phones"], "levelDb": -14.0, "dim": True})
        self.assertEqual((status, answer["seq"]), (200, 1), answer)
        state = self.run_state()[1]
        for ident in ("mains", "phones"):
            self.assertEqual((state["sets"][ident]["levelDb"], state["sets"][ident]["dim"]), (-14.0, True), ident)
        for body in ({"sets": []}, {"sets": "mains", "levelDb": -1.0}, {"sets": ["mains", "mains"], "levelDb": -1.0},
                     {"sets": ["Mains"], "levelDb": -1.0}, {"sets": ["mains"]},
                     {"set": "mains", "sets": ["phones"], "levelDb": -1.0}, {"sets": [f"s{i}" for i in range(17)], "mute": True}):
            self.assertEqual(self.post(body)[0], 400, body)
        self.assertEqual(self.post({"sets": ["mains", "nearfield"], "levelDb": -1.0})[0], 409, "one unknown set refuses all")
        self.assertEqual(self.post({"sets": ["mains", "phones"], "fold": "stereo"})[0], 409, "phones offers no stereo")
        self.assertEqual(self.run_state()[0], 1, "nothing refused was written")

    def test_409_for_what_the_running_preset_does_not_have(self):
        for body in ({"set": "nearfield", "levelDb": -10.0}, {"active": "nearfield"},
                     {"set": "phones", "fold": "stereo"}):
            status, answer = self.post(body)
            self.assertEqual(status, 409, (body, answer))
        self.assertFalse((self.run_dir / "state").exists())

    def test_503_without_a_status(self):
        self.status_path.unlink()
        status, answer = self.post({"set": "mains", "levelDb": -10.0})
        self.assertEqual(status, 503, answer)
        self.set_snapshot(dante="failed")
        self.write_status(status_text())
        self.assertEqual(self.post({"subs": False})[0], 503)
        self.web.Handler.monitor = None
        self.set_snapshot()
        self.assertEqual(self.post({"subs": False})[0], 503, "no store")

    def test_a_level_above_the_maximum_is_lowered_to_it(self):
        (self.state / "monitor-limits").write_text("MONITOR-LIMITS v=1\nmax_db=-12.0\nstart=last\nstart_db=-30.0\nlock=0\nend\n")
        status, answer = self.post({"set": "mains", "levelDb": -3.0})
        self.assertEqual((status, answer["state"]["sets"]["mains"]["levelDb"]), (200, -12.0))
        self.assertEqual(self.run_state()[1]["sets"]["mains"]["levelDb"], -12.0)
        self.assertEqual(self.post({"set": "mains", "levelDb": -20.0})[1]["state"]["sets"]["mains"]["levelDb"], -20.0)

    def test_post_is_gated_like_every_change(self):
        body = {"set": "mains", "levelDb": -10.0}
        self.assertEqual(self.post(body, headers={"Content-Type": "application/json"})[0], 403, "no X-USB-AoIP")
        self.assertEqual(self.post(body, headers={"X-USB-AoIP": "1", "Content-Type": "text/plain"})[0], 403, "not JSON")
        self.assertEqual(self.post(body, headers={**CHANGE, "Origin": "http://evil.example"})[0], 403, "foreign Origin")
        self.assertEqual(self.post(body, auth=False)[0], 401)
        self.assertEqual(self.call("GET", "/api/monitor", auth=False)[0], 401)
        self.assertFalse((self.run_dir / "state").exists())

    def test_a_knob_works_while_an_apply_is_in_flight_or_unavailable(self):
        now = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())
        (self.state / "current.json").write_text(json.dumps({"state": "verifying", "updatedAt": now}))
        self.web.write_apply_request("direct", None, "tester")
        self.assertTrue(self.web.apply_state()["inFlight"] and self.web.apply_state()["pending"])
        self.assertEqual(self.post({"set": "mains", "levelDb": -10.0})[0], 200)
        self.set_snapshot(apply=False)
        self.assertEqual(self.post({"set": "mains", "levelDb": -11.0})[0], 200)
        self.assertEqual(len(self.requests()), 1, "no request was queued for a knob")

    def test_the_remembered_copy_through_the_routes(self):
        self.post({"set": "mains", "levelDb": -10.0})
        self.clock.now += 2.5
        self.assertTrue(self.web.Handler.monitor.tick())
        self.assertEqual(self.web.parse_monitor_state((self.keep_dir / "state").read_text())[1]["sets"]["mains"]["levelDb"], -10.0)


class MonitorEventsTests(MonitorServerCase):
    """GET /api/monitor/events: Server-Sent Events carrying GET /api/monitor's answer."""

    def next_monitor(self, response, want=lambda body: True, tries=10):
        for _ in range(tries):
            event = self.read_event(response)
            self.assertIsNotNone(event, "the stream ended")
            if event[0] == "monitor":
                body = json.loads(event[1])
                if want(body):
                    return body
        self.fail("no matching monitor event")

    def test_the_first_event_is_the_monitor_answer_at_once(self):
        response = self.open_events()
        self.assertEqual(response.status, 200)
        self.assertEqual(response.getheader("Content-Type"), "text/event-stream; charset=utf-8")
        self.assertEqual(response.getheader("Cache-Control"), "no-cache")
        self.assertEqual(response.getheader("X-Accel-Buffering"), "no")
        first = self.next_monitor(response)
        self.assertEqual(first, self.get())

    def test_a_knob_move_is_pushed(self):
        response = self.open_events()
        self.next_monitor(response)
        started = time.monotonic()
        status, _ = self.post({"set": "mains", "levelDb": -40})
        self.assertEqual(status, 200)
        pushed = self.next_monitor(response, lambda b: b["state"]["sets"]["mains"]["levelDb"] == -40.0)
        self.assertEqual(pushed["seq"], 1)
        self.assertLess(time.monotonic() - started, 1.0)

    def test_a_change_the_store_writes_without_a_post_is_pushed(self):
        """The Grid worker's path: MonitorStore.change straight from a thread."""
        response = self.open_events()
        self.next_monitor(response)
        status, _ = self.web.monitor_available(self.web.Handler.collector.snapshot())
        self.web.Handler.monitor.change({"set": "mains", "levelDb": -25.0}, status, 0.0)
        self.next_monitor(response, lambda b: b["state"]["sets"]["mains"]["levelDb"] == -25.0)

    def test_an_owner_status_change_is_pushed(self):
        response = self.open_events()
        self.next_monitor(response)
        self.write_status(status_text(seq="8", active="phones"))
        pushed = self.next_monitor(response, lambda b: b["effective"]["active"] == "phones")
        self.assertEqual(pushed["effective"]["seq"], 8)

    def test_the_dante_unit_stopping_is_pushed(self):
        response = self.open_events()
        self.next_monitor(response)
        self.set_snapshot(dante="inactive")
        pushed = self.next_monitor(response, lambda b: b["available"] is False)
        self.assertIn("inactive", pushed["reason"])

    def test_a_quiet_stream_sends_keepalives(self):
        with mock.patch.object(self.web, "MONITOR_KEEPALIVE_S", 0.1):
            response = self.open_events()
            self.next_monitor(response)
            self.assertEqual(self.read_event(response), ("comment", "keepalive"))

    def test_streams_past_the_limit_get_503_and_others_are_served(self):
        self.events = self.web.MonitorEvents(limit=2)
        self.web.Handler.monitor_events = self.events
        streams = [self.open_events() for _ in range(2)]
        for response in streams:
            self.assertEqual(response.status, 200)
            self.next_monitor(response)
        status, response, data = self.call("GET", "/api/monitor/events")
        self.assertEqual(status, 503)
        self.assertFalse(json.loads(data)["ok"])
        # Ordinary requests still answer while the streams hold their threads.
        self.assertTrue(self.get()["available"])
        status, _, _ = self.call("GET", "/api/health")
        self.assertEqual(status, 200)

    def test_a_slot_is_given_back_when_a_client_goes(self):
        self.events = self.web.MonitorEvents(limit=1)
        self.web.Handler.monitor_events = self.events
        response = self.open_events()
        self.next_monitor(response)
        response.close()
        # The stream finds the client gone at its next write: a change or a keepalive.
        with mock.patch.object(self.web, "MONITOR_KEEPALIVE_S", 0.05):
            deadline = time.monotonic() + 3
            while self.events.streams and time.monotonic() < deadline:
                self.events.notify()
                time.sleep(0.05)
        self.assertEqual(self.events.streams, 0)
        again = self.open_events()
        self.assertEqual(again.status, 200)

    def test_close_ends_every_stream(self):
        streams = [self.open_events() for _ in range(3)]
        for response in streams:
            self.next_monitor(response)
        self.assertEqual(self.events.streams, 3)
        self.events.close()
        for response in streams:
            while self.read_event(response) is not None:
                pass
        deadline = time.monotonic() + 2
        while self.events.streams and time.monotonic() < deadline:
            time.sleep(0.02)
        self.assertEqual(self.events.streams, 0)
        status, _, _ = self.call("GET", "/api/monitor/events")
        self.assertEqual(status, 503, "no new stream after close")

    def test_no_event_source_answers_503(self):
        self.web.Handler.monitor_events = None
        status, _, _ = self.call("GET", "/api/monitor/events")
        self.assertEqual(status, 503)

    def test_head_sends_the_headers_only(self):
        status, response, data = self.call("HEAD", "/api/monitor/events")
        self.assertEqual((status, data), (200, b""))
        self.assertEqual(response.getheader("Content-Type"), "text/event-stream; charset=utf-8")
        self.assertEqual(self.events.streams, 0)

    def test_signed_out_is_challenged(self):
        status, response, _ = self.call("GET", "/api/monitor/events", auth=False)
        self.assertEqual(status, 401)
        self.assertEqual(self.events.streams, 0)


class MonitorEventsUnitTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.web = base.load(base.make_spool(Path(tmp.name)), Path(tmp.name) / "aes67.conf")

    def test_the_watcher_notifies_only_on_a_change_and_only_with_a_stream(self):
        events = self.web.MonitorEvents()
        values = iter([1, 1, 2, 2, 2, 3] + [3] * 1000)
        looks = []

        def signature():
            value = next(values)
            looks.append(value)
            return value
        stop = threading.Event()
        thread = threading.Thread(target=events.watch, args=(stop, signature, 0.005), daemon=True)
        thread.start()
        time.sleep(0.05)
        self.assertEqual(looks, [], "no stream: no look")
        self.assertTrue(events.acquire())
        deadline = time.monotonic() + 2
        while len(looks) < 8 and time.monotonic() < deadline:
            time.sleep(0.01)
        self.assertEqual(events.generation, 2)
        events.release()
        stop.set()
        thread.join(2)
        self.assertFalse(thread.is_alive())

    def test_close_wakes_a_waiter_and_refuses_new_streams(self):
        events = self.web.MonitorEvents()
        got = []
        thread = threading.Thread(target=lambda: got.append(events.wait(events.generation, 10)), daemon=True)
        thread.start()
        events.close()
        thread.join(2)
        self.assertFalse(thread.is_alive())
        self.assertFalse(events.acquire())


class MonitorApplyRouteTests(MonitorServerCase):
    def test_limits_are_queued_with_their_fields(self):
        status, answer = self.post({"maxDb": -6.04, "start": "fixed", "startDb": -20, "lock": True},
                                   route="/api/apply/monitor-limits")
        self.assertEqual(status, 202, answer)
        [request] = self.requests()
        self.assertEqual((request["kind"], request["maxDb"], request["start"], request["startDb"], request["lock"]),
                         ("monitor-limits", -6.0, "fixed", -20.0, True))
        self.assertEqual(request["id"], answer["id"])

    def test_limits_validation(self):
        for body in ({}, {"maxDb": -31}, {"maxDb": 1}, {"maxDb": True}, {"start": "loud"}, {"startDb": -97},
                     {"lock": 1}, {"lock": True, "extra": 1}):
            status, answer = self.post(body, route="/api/apply/monitor-limits")
            self.assertEqual(status, 400, (body, answer))
        self.assertEqual(self.requests(), [])

    def test_reference_is_queued(self):
        status, answer = self.post({"set": "mains", "levelDb": -18.0, "note": "79 dB SPL C"},
                                   route="/api/apply/monitor-reference")
        self.assertEqual(status, 202, answer)
        [request] = self.requests()
        self.assertEqual((request["kind"], request["set"], request["levelDb"], request["note"]),
                         ("monitor-reference", "mains", -18.0, "79 dB SPL C"))

    def test_reference_refusals(self):
        for body in ({"set": "mains"}, {"levelDb": -1.0}, {"set": "mains", "levelDb": -1.0, "note": 'a"b'},
                     {"set": "mains", "levelDb": -1.0, "note": "x" * 65}, {"set": "mains", "levelDb": -1.0, "note": "é"},
                     {"set": "mains", "levelDb": -1.0, "x": 1}):
            self.assertEqual(self.post(body, route="/api/apply/monitor-reference")[0], 400, body)
        status, answer = self.post({"set": "nearfield", "levelDb": -1.0}, route="/api/apply/monitor-reference")
        self.assertEqual(status, 409, "not a set of the running preset")
        (self.state / "monitor-limits").write_text("MONITOR-LIMITS v=1\nmax_db=0.0\nstart=last\nstart_db=-30.0\nlock=1\nend\n")
        status, answer = self.post({"set": "mains", "levelDb": -1.0}, route="/api/apply/monitor-reference")
        self.assertEqual(status, 409, answer)
        self.assertIn("locked", answer["error"])
        self.assertEqual(self.requests(), [])
        self.assertEqual(self.post({"lock": False}, route="/api/apply/monitor-limits")[0], 202, "unlocking is allowed")

    def test_the_apply_routes_need_apply_and_the_dante_stack(self):
        self.set_snapshot(apply=False)
        self.assertEqual(self.post({"maxDb": -6.0}, route="/api/apply/monitor-limits")[0], 503)
        self.assertEqual(self.post({"set": "mains", "levelDb": -1.0}, route="/api/apply/monitor-reference")[0], 503)
        self.set_snapshot()
        self.web._stack["name"] = "aes67"
        self.assertEqual(self.post({"maxDb": -6.0}, route="/api/apply/monitor-limits")[0], 409)
        self.assertEqual(self.post({"set": "mains", "levelDb": -1.0}, route="/api/apply/monitor-reference")[0], 409)
        self.assertEqual(self.requests(), [])

    def test_a_reference_while_the_owner_shows_nothing_is_still_queued(self):
        self.status_path.unlink()
        self.assertEqual(self.post({"set": "anything", "levelDb": -1.0}, route="/api/apply/monitor-reference")[0], 202)


class MonitorHealthTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        root = Path(self.tmp.name)
        self.spool = base.make_spool(root)
        self.web = base.load(self.spool, root / "aes67.conf")
        self.web.run = self.systemctl("active")
        self.web.MONITOR_STATUS = root / "monitor.status"

    def tearDown(self):
        self.tmp.cleanup()

    @staticmethod
    def systemctl(word):
        """is-active prints one line per unit named."""
        return lambda argv, timeout=4.0: "\n".join([word] * max(1, len(argv) - 2))

    def control(self, stack):
        self.web._stack["name"] = stack
        self.web.detect_stack = lambda: stack
        return self.web.Collector(Path(self.tmp.name), Path(self.tmp.name)).collect_slow()["control"]

    def test_control_monitor(self):
        control = self.control("dante")
        self.assertEqual((control["monitor"]["available"], control["monitor"]["kinds"]),
                         (False, ["monitor-limits", "monitor-reference"]), "the limits do not need the owner")
        self.assertEqual(control["apply"]["actions"][-1], "shutdown", "control.apply.actions is unchanged")
        self.assertNotIn("monitor-limits", control["apply"]["actions"])
        self.web.MONITOR_STATUS.write_text(status_text())
        self.assertTrue(self.control("dante")["monitor"]["available"])
        aes67 = self.control("aes67")["monitor"]
        self.assertEqual((aes67["available"], aes67["kinds"]), (False, []))
        self.web.run = self.systemctl("inactive")
        dead = self.control("dante")["monitor"]
        self.assertEqual((dead["available"], dead["kinds"]), (False, []))


# ------------------------------------------------------------------ the applier

class ApplierMonitorTests(unittest.TestCase):
    apply = apply_tests.apply_module

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.env = apply_tests.Env(self.tmp.name)
        self.runner = apply_tests.FakeRunner(self.env)
        self.applier = apply_tests.make(self.env, self.runner)
        self.applier.ensure_state()
        self.path = self.env.state / "monitor-limits"
        self.count = 0

    def tearDown(self):
        self.tmp.cleanup()

    def request(self, **fields):
        self.count += 1
        body = {"id": f"{self.count:010x}", "profile": "dsp-direct", "expectedProfile": None,
                "requestedAt": time.time(), "requestedBy": "bryan"}
        body.update(fields)
        self.env.drop(body)
        return body

    def limits(self):
        return self.apply.parse_monitor_limits(self.path.read_text())

    def test_monitor_limits_from_nothing(self):
        self.request(kind="monitor-limits", maxDb=-6.0, lock=True)
        result = self.applier.consume()
        self.assertEqual((result["kind"], result["state"], result["error"]), ("monitor-limits", "done", None))
        self.assertEqual(self.path.read_text(), "MONITOR-LIMITS v=1\nmax_db=-6.0\nstart=last\nstart_db=-30.0\nlock=1\nend\n")
        self.assertEqual(stat.S_IMODE(self.path.stat().st_mode), 0o644)
        self.assertEqual(result["limits"], {"maxDb": -6.0, "start": "last", "startDb": -30.0, "lock": True, "refs": {}})
        self.assertEqual([s["name"] for s in result["steps"]], ["validating", "writing"])
        self.assertEqual(self.runner.calls, [], "nothing restarted or signalled")
        self.assertEqual((result["request"]["maxDb"], result["request"]["lock"]), (-6.0, True))
        receipt = json.loads((self.env.state / "receipts" / f"{result['id']}.json").read_text())
        self.assertEqual(receipt["limits"], result["limits"])

    def test_a_reference_and_the_clamp_to_max_db(self):
        self.applier.apply(self.request(kind="monitor-reference", set="mains", levelDb=-8.0, note="79 dB SPL C"))
        self.applier.apply(self.request(kind="monitor-limits", startDb=-20.0, start="fixed"))
        result = self.applier.apply(self.request(kind="monitor-limits", maxDb=-12.0))
        self.assertEqual(result["state"], "done", result["error"])
        self.assertEqual(self.limits(), {"maxDb": -12.0, "start": "fixed", "startDb": -20.0, "lock": False,
                                         "refs": {"mains": {"levelDb": -12.0, "note": "79 dB SPL C"}}})
        self.assertIn('ref id=mains level_db=-12.0 note="79 dB SPL C"\n', self.path.read_text(), "written clamped")
        result = self.applier.apply(self.request(kind="monitor-reference", set="phones", levelDb=-3.0))
        self.assertEqual(result["limits"]["refs"]["phones"], {"levelDb": -12.0, "note": ""})

    def test_a_reference_is_refused_while_locked_and_unlocking_is_allowed(self):
        self.applier.apply(self.request(kind="monitor-limits", lock=True))
        before = self.path.read_bytes()
        result = self.applier.apply(self.request(kind="monitor-reference", set="mains", levelDb=-8.0))
        self.assertEqual(result["state"], "refused")
        self.assertIn("locked", result["error"])
        self.assertEqual(self.path.read_bytes(), before)
        self.assertEqual(self.applier.apply(self.request(kind="monitor-limits", lock=False))["state"], "done")
        self.assertEqual(self.applier.apply(self.request(kind="monitor-reference", set="mains", levelDb=-8.0))["state"], "done")

    def test_a_corrupt_file_is_replaced_by_the_defaults_and_the_request(self):
        self.path.write_text("MONITOR-LIMITS v=1\nmax_db=-6.0\nlock=1\n")
        result = self.applier.apply(self.request(kind="monitor-reference", set="mains", levelDb=-9.0))
        self.assertEqual(result["state"], "done", result["error"])
        self.assertIn("limitsReplaced", result)
        self.assertIn("replaced", result["steps"][0]["detail"])
        self.assertEqual(self.limits(), {**self.apply.default_monitor_limits(),
                                         "refs": {"mains": {"levelDb": -9.0, "note": ""}}})
        self.path.unlink()
        os.symlink(self.env.root / "aes67.conf", self.path)
        result = self.applier.apply(self.request(kind="monitor-limits", maxDb=-1.0))
        self.assertEqual(result["state"], "done")
        self.assertIn("limitsReplaced", result, "a link is not read")
        self.assertFalse(self.path.is_symlink())
        self.assertTrue(self.env.conf.read_text().startswith("PROFILE="), "nor written through")

    def test_refusals(self):
        for fields in ({"kind": "monitor-limits"}, {"kind": "monitor-limits", "maxDb": -31.0},
                       {"kind": "monitor-limits", "maxDb": float("nan")}, {"kind": "monitor-limits", "maxDb": True},
                       {"kind": "monitor-limits", "maxDb": "0"}, {"kind": "monitor-limits", "start": "loud"},
                       {"kind": "monitor-limits", "startDb": 0.1}, {"kind": "monitor-limits", "lock": 1},
                       {"kind": "monitor-reference", "levelDb": -1.0}, {"kind": "monitor-reference", "set": "Mains", "levelDb": -1.0},
                       {"kind": "monitor-reference", "set": "mains"}, {"kind": "monitor-reference", "set": "mains", "levelDb": -97.0},
                       {"kind": "monitor-reference", "set": "mains", "levelDb": -1.0, "note": 'a"b'},
                       {"kind": "monitor-reference", "set": "mains", "levelDb": -1.0, "note": 5}):
            result = self.applier.apply(self.request(**fields))
            self.assertEqual(result["state"], "refused", fields)
        self.assertFalse(self.path.exists())

    def test_seventeen_references_are_refused(self):
        for i in range(16):
            self.assertEqual(self.applier.apply(self.request(kind="monitor-reference", set=f"s{i}", levelDb=-1.0))["state"], "done")
        self.assertEqual(self.applier.apply(self.request(kind="monitor-reference", set="s16", levelDb=-1.0))["state"], "refused")
        self.assertEqual(self.applier.apply(self.request(kind="monitor-reference", set="s3", levelDb=-2.0))["state"], "done",
                         "replacing one of the sixteen is fine")

    def test_a_drain_goes_on_after_them(self):
        self.request(kind="monitor-limits", maxDb=-6.0)
        self.request(kind="monitor-reference", set="mains", levelDb=-3.0)
        self.request(kind="bundle")
        with mock.patch.object(self.apply, "MODINFO", ("modinfo",)):
            self.runner.run = lambda argv, timeout=60.0: (1, "no")
            handled = self.applier.drain()
        self.assertEqual([r["kind"] for r in handled], ["monitor-limits", "monitor-reference", "bundle"])
        self.assertEqual(self.limits()["refs"]["mains"]["levelDb"], -6.0)

    def test_check_says_what_it_would_do(self):
        request = self.request(kind="monitor-limits", maxDb=-6.0)
        self.assertIn("monitor-limits", self.applier.check_system(request))

    def test_the_dante_stack_takes_them_too(self):
        os.mkdir(self.tmp.name + "/dante")
        env = dante_tests.Env(self.tmp.name + "/dante")
        applier = dante_tests.apply_module.DanteApplier(inbox=env.inbox, state_dir=env.state, conf_path=env.conf,
                                                        run_dir=env.run_dir, runner=dante_tests.FakeRunner(env))
        result = applier.apply({"id": "0123456789", "kind": "monitor-limits", "maxDb": -3.0, "requestedAt": time.time()})
        self.assertEqual((result["state"], result["stack"], result["limits"]["maxDb"]), ("done", "dante", -3.0))
        self.assertTrue((env.state / "monitor-limits").read_text().startswith("MONITOR-LIMITS v=1\nmax_db=-3.0\n"))


class ModinfoTests(unittest.TestCase):
    """The support bundle's usb_f_uac2 hash: modinfo by its sbin paths, then
    PATH; when every attempt fails the bundle says why instead of a bare null."""
    apply = apply_tests.apply_module

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.env = apply_tests.Env(self.tmp.name)
        root = Path(self.tmp.name)
        self.sbin = root / "sbin-modinfo"
        self.sbin.write_text("#!/bin/sh\n")
        self.sbin.chmod(0o755)
        self.module = root / "usb_f_uac2.ko"
        self.module.write_bytes(b"module")
        self.calls = []

    def tearDown(self):
        self.tmp.cleanup()

    def bundle_hashes(self, answer):
        env = self.env

        class Runner(apply_tests.FakeRunner):
            def run(inner, argv, timeout=60.0):
                if argv[0] in ("journalctl", "systemctl"):
                    return 0, ""
                self.calls.append(argv[0])
                return answer(argv[0])
        applier = apply_tests.make(env, Runner(env))
        with mock.patch.object(self.apply, "MODINFO", (str(self.tmp.name) + "/absent", str(self.sbin), "modinfo")):
            result = applier.apply(env.request(kind="bundle"))
        self.assertEqual(result["state"], "done", result["error"])
        return json.loads((env.state / "bundles" / result["bundle"]["file"]).read_text())["hashes"]

    def test_the_sbin_path_is_used_when_there(self):
        hashes = self.bundle_hashes(lambda program: (0, str(self.module)) if program == str(self.sbin) else (1, "x"))
        self.assertEqual(hashes[str(self.module)], apply_tests.apply_module.hashlib.sha256(b"module").hexdigest())
        self.assertNotIn("usb_f_uac2_error", hashes)
        self.assertEqual(self.calls, [str(self.sbin)], "an absent path is not run; PATH is not needed")

    def test_path_is_the_last_resort(self):
        hashes = self.bundle_hashes(lambda program: (0, str(self.module) + "\n") if program == "modinfo" else
                                    (1, "modinfo: FATAL: Module usb_f_uac2 not found."))
        self.assertIn(str(self.module), hashes)
        self.assertEqual(self.calls, [str(self.sbin), "modinfo"])

    def test_every_failure_is_recorded(self):
        hashes = self.bundle_hashes(lambda program: (1, "modinfo: FATAL: Module usb_f_uac2 not found in directory /lib/modules/6.18.34"))
        self.assertIsNone(hashes["usb_f_uac2"])
        why = hashes["usb_f_uac2_error"]
        self.assertIn("absent: not there", why)
        self.assertIn(f"{self.sbin} exited 1: modinfo: FATAL: Module usb_f_uac2 not found", why)
        self.assertIn("modinfo exited 1", why)

    def test_a_module_that_cannot_be_read_says_so(self):
        hashes = self.bundle_hashes(lambda program: (0, "/lib/modules/hidden/usb_f_uac2.ko"))
        self.assertIsNone(hashes["/lib/modules/hidden/usb_f_uac2.ko"])
        self.assertEqual(hashes["usb_f_uac2_error"], "/lib/modules/hidden/usb_f_uac2.ko could not be read")


class Phase1MonitorTests(MonitorServerCase):
    """Phase 1 monitor optimizations: log filtering, no-op POST skip, event-driven run(), limits cache."""

    def test_monitor_access_log_silences_200_and_logs_errors(self):
        self.web.Handler.log_message = self._orig_log_message
        self.assertEqual(self.call("GET", "/api/monitor")[0], 200)
        self.assertEqual(self.post({"set": "mains", "levelDb": -25.0})[0], 200)
        self.assertEqual(sys.stderr.getvalue(), "", "routine 200s on GET/POST /api/monitor are silent")

        self.assertEqual(self.post({"set": "mains", "levelDb": 12.0})[0], 400)
        self.assertEqual(self.post({"set": "unknown", "levelDb": -10.0})[0], 409)
        logged = sys.stderr.getvalue()
        self.assertEqual(logged.count("/api/monitor"), 2, logged)

    def test_noop_post_skips_write_and_seq_bump_once_run_written(self):
        (self.state / "monitor-limits").write_text(
            "MONITOR-LIMITS v=1\nmax_db=-10.0\nstart=last\nstart_db=-30.0\nlock=0\nend\n"
        )
        # First POST writes run file and sets seq=1, run_written=True.
        s1, a1 = self.post({"set": "mains", "levelDb": -10.0})
        self.assertEqual((s1, a1["seq"]), (200, 1))
        self.web.Handler.monitor.dirty = False

        # Dragging past max_db (-5.0 clamps to -10.0) is a no-op -> no write, no seq bump, not dirty.
        with mock.patch.object(self.web, "write_monitor_file", wraps=self.web.write_monitor_file) as wf:
            s2, a2 = self.post({"set": "mains", "levelDb": -5.0})
            self.assertEqual((s2, a2["seq"]), (200, 1))
            self.assertEqual(wf.call_count, 0)
            self.assertFalse(self.web.Handler.monitor.dirty)

            # Clear solo when already clear is also a no-op.
            s3, a3 = self.post({"clearSolo": True})
            self.assertEqual((s3, a3["seq"]), (200, 1))
            self.assertEqual(wf.call_count, 0)

    def test_monitor_store_event_driven_run_and_debounce(self):
        import threading
        status = self.web.parse_monitor_status(status_text())
        self.web.MONITOR_PERSIST_S = 0.05
        store = self.web.MonitorStore(self.run_dir, self.keep_dir, clock=time.monotonic)
        store.change({"set": "mains", "levelDb": -18.0}, status, 0.0)
        store.flush()
        self.assertFalse(store.dirty)

        stop = threading.Event()
        looks = []
        t = threading.Thread(target=store.run, args=(stop, 0.05, lambda: looks.append(1) or status), daemon=True)
        t.start()
        try:
            time.sleep(0.1)
            self.assertEqual(looks, [], "when run_written is True, run() does not poll status()")
            # Trigger a change and confirm event wake persists after MONITOR_PERSIST_S debounce.
            store.change({"set": "mains", "levelDb": -22.0}, status, 0.0)
            deadline = time.monotonic() + 1.0
            while store.dirty and time.monotonic() < deadline:
                time.sleep(0.01)
            self.assertFalse(store.dirty, "event wake persisted remembered copy after debounce")
        finally:
            stop.set()
            t.join(timeout=1.0)
            self.assertFalse(t.is_alive(), "run() exited promptly on stop.set()")

    def test_limits_cache_and_single_status_read_in_monitor_control(self):
        limits_path = self.state / "monitor-limits"
        limits_path.write_text("MONITOR-LIMITS v=1\nmax_db=-6.0\nstart=last\nstart_db=-30.0\nlock=0\nend\n")
        with mock.patch.object(self.web, "read_monitor_file", wraps=self.web.read_monitor_file) as rf:
            l1 = self.web.read_monitor_limits()
            l2 = self.web.read_monitor_limits()
            self.assertEqual(l1["maxDb"], -6.0)
            self.assertEqual(l2["maxDb"], -6.0)
            self.assertEqual(rf.call_count, 1)

        with mock.patch.object(self.web, "read_monitor_status", wraps=self.web.read_monitor_status) as rs:
            ctrl = self.web.monitor_control(True, {"dante": {"state": "active"}}, True)
            self.assertTrue(ctrl["available"])
            self.assertEqual(rs.call_count, 1)


# ------------------------------------------------------------------ version 2: sources

def contract_v2_examples():
    """MONITOR-FILES.md's two version 2 files, in order: state, status."""
    blocks = re.findall(r"#### A version 2 file\n\n```\n(.*?)```", CONTRACT.read_text(), re.S)
    assert len(blocks) == 2, len(blocks)
    return blocks


V2_STATE, V2_STATUS = contract_v2_examples()


def v2_status(state="applied", active="mains", sels=None, net="active", sources=None):
    """The contract's version 2 status, with its selections, sources, state or active set replaced."""
    text = V2_STATUS.replace("state=applied", f"state={state}").replace("active=mains\n", f"active={active}\n")
    text = text.replace("net=active", f"net={net}")
    if sources is not None:
        text = re.sub(r"(?m)^src .*\n", "", text).replace("out n=0 ", "".join(line + "\n" for line in sources) + "out n=0 ", 1)
    if sels is not None:
        text = re.sub(r"(?m)^sel .*\n", "", text).replace("out n=0 ", "".join(
            f"sel set={a} src={b} cue_db={c}\n" for a, b, c in sels) + "out n=0 ", 1)
    return text


class FormatV2Tests(unittest.TestCase):
    """Version 2 of the three files: both versions read, each written as asked."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        root = Path(self.tmp.name)
        self.web = base.load(base.make_spool(root), root / "aes67.conf")
        self.state_v1, self.limits_v1, self.status_v1 = contract_examples()

    def tearDown(self):
        self.tmp.cleanup()

    def test_caps(self):
        self.assertEqual((self.web.MONITOR_FILE_MAX, self.web.MONITOR_LIMITS_MAX, self.web.MONITOR_STATUS_MAX),
                         (32768, 8192, 32768))
        path = Path(self.tmp.name) / "big"
        path.write_text("x" * 20000)
        self.assertEqual(len(self.web.read_monitor_file(path, self.web.MONITOR_FILE_MAX)), 20000)
        path.write_text("x" * 32769)
        with self.assertRaises(ValueError):
            self.web.read_monitor_file(path, self.web.MONITOR_FILE_MAX)

    def test_the_version_2_state_parses_and_renders_back_byte_for_byte(self):
        seq, state = self.web.parse_monitor_state(V2_STATE)
        self.assertEqual(seq, 43)
        self.assertEqual(state["sets"]["nearfield"], {"levelDb": -24.0, "trimDb": -1.5, "dim": False, "mute": False,
                                                      "fold": "stereo", "sum": True, "follow": False})
        self.assertEqual(state["sources"], {"usb": {"trimDb": 0.0}, "stage": {"trimDb": -3.0}, "talkback": {"trimDb": 0.0}})
        self.assertEqual(state["sel"], {"mains": {"usb": 0.0}, "nearfield": {"usb": 0.0, "stage": 0.0},
                                        "phones": {"usb": -6.0, "talkback": 3.0}})
        self.assertEqual(self.web.render_monitor_state(seq, state), V2_STATE)
        self.assertEqual(self.web.render_monitor_state(seq, state, 1).replace("v=1 seq=43", "v=1 seq=42"),
                         self.state_v1.replace(" trim_db=0.0 dim=0 mute=0 fold=full\nset id=nearfield",
                                               " trim_db=0.0 dim=0 mute=0 fold=full\nset id=nearfield"),
                         "written as version 1: no src or sel lines, no sum or follow")
        _, v1 = self.web.parse_monitor_state(self.state_v1)
        self.assertNotIn("sources", v1, "a version 1 file reads as version 1")
        self.assertIn("set id=mains level_db=-18.5 trim_db=0.0 dim=0 mute=0 fold=full sum=0 follow=0\n",
                      self.web.render_monitor_state(42, v1, 2))
        self.assertEqual(self.web.parse_monitor_state(self.web.render_monitor_state(42, v1, 2))[1]["sel"],
                         {"mains": {}, "nearfield": {}, "phones": {}})

    def test_hostile_version_2_state_files_are_refused(self):
        good = V2_STATE
        cases = {
            "version 3": good.replace("v=2", "v=3"),
            "a v2 set line without follow": good.replace(" sum=0 follow=0\nset id=nearfield", " sum=0\nset id=nearfield"),
            "sum and follow swapped": good.replace(" sum=0 follow=0\nset id=nearfield", " follow=0 sum=0\nset id=nearfield"),
            "a trim under -24.0": good.replace("src id=stage trim_db=-3.0", "src id=stage trim_db=-24.1"),
            "a trim over 12.0": good.replace("src id=stage trim_db=-3.0", "src id=stage trim_db=12.1"),
            "a repeated src": good.replace("src id=stage", "src id=usb"),
            "a cue over 12.0": good.replace("cue_db=3.0", "cue_db=12.1"),
            "a cue under -60.0": good.replace("cue_db=3.0", "cue_db=-60.1"),
            "a sel of an unknown source": good.replace("src=talkback", "src=other"),
            "a sel of an unknown set": good.replace("sel set=phones src=talkback", "sel set=other src=talkback"),
            "a repeated sel": good.replace("sel set=phones src=talkback", "sel set=phones src=usb"),
            "sel out of set order": good.replace("sel set=mains src=usb cue_db=0.0\nsel set=nearfield src=usb",
                                                 "sel set=nearfield src=usb cue_db=0.0\nsel set=mains src=usb"),
            "sel out of source order": good.replace("sel set=nearfield src=usb cue_db=0.0\nsel set=nearfield src=stage",
                                                    "sel set=nearfield src=stage cue_db=0.0\nsel set=nearfield src=usb"),
            "a src after sel": good.replace("solo=", "src id=late trim_db=0.0\nsolo="),
            "thirteen sources": good.replace("src id=usb trim_db=0.0\n", "".join(
                f"src id=s{i} trim_db=0.0\n" for i in range(10)) + "src id=usb trim_db=0.0\n"),
            "a src line in a version 1 file": self.state_v1.replace("solo=", "src id=usb trim_db=0.0\nsolo="),
            "sum and follow in a version 1 file": self.state_v1.replace("fold=full\nset id=nearfield",
                                                                        "fold=full sum=0 follow=0\nset id=nearfield"),
        }
        for name, text in cases.items():
            with self.subTest(name), self.assertRaises(ValueError):
                self.web.parse_monitor_state(text)

    def test_the_version_2_status_parses(self):
        status = self.web.parse_monitor_status(V2_STATUS)
        self.assertEqual((status["version"], status["netActive"]), (2, True))
        self.assertEqual([(s["sum"], s["follow"], s["sumDb"]) for s in status["sets"]],
                         [(False, False, 0.0), (True, False, 4.6), (True, False, 5.6)])
        self.assertEqual(status["sources"][1], {"id": "stage", "from": "dante", "first": 0, "width": 6,
                                                "label": "Stage 5.1", "trimDb": -3.0, "offer": ["mains", "nearfield"]})
        self.assertEqual(status["sources"][0]["offer"], ["mains", "nearfield", "phones"], "offer=all is every set")
        self.assertEqual(status["sel"]["phones"], {"usb": -6.0, "talkback": 3.0})
        effective = self.web.monitor_effective(status)
        self.assertEqual(effective["sets"]["phones"]["sumDb"], 5.6)
        self.assertEqual((effective["netActive"], effective["sources"]["stage"]), (True, -3.0))
        self.assertEqual(effective["sel"]["nearfield"], {"usb": 0.0, "stage": 0.0})
        topology = self.web.monitor_topology(status)
        self.assertEqual(topology["sources"][2], {"id": "talkback", "from": "dante", "first": 14, "width": 1,
                                                  "label": "Talkback", "offer": ["phones"]})
        silent = self.web.parse_monitor_status(V2_STATUS.replace("sum_db=5.6", "sum_db=-inf"))
        self.assertIsNone(silent["sets"][2]["sumDb"])
        v1 = self.web.parse_monitor_status(self.status_v1)
        self.assertEqual(v1["version"], 1)
        self.assertNotIn("sources", self.web.monitor_topology(v1))
        self.assertNotIn("netActive", self.web.monitor_effective(v1))
        self.assertNotIn("sumDb", self.web.monitor_effective(v1)["sets"]["mains"])

    def test_hostile_version_2_status_files_are_refused(self):
        good = V2_STATUS
        cases = {
            "v1 header on a v2 body": good.replace("MONITOR v=2", "MONITOR v=1"),
            "no net": good.replace(" net=active", ""),
            "net neither": good.replace(" net=active", " net=busy"),
            "no sum_db": good.replace(" sum_db=0.0", ""),
            "follow on speakers": good.replace("gain_db=-18.5 sum=0 follow=0", "gain_db=-18.5 sum=0 follow=1"),
            "an offer of an unknown set": good.replace("offer=mains,nearfield", "offer=mains,other"),
            "a repeated offer": good.replace("offer=mains,nearfield", "offer=mains,mains"),
            "an empty offer": good.replace("offer=mains,nearfield", "offer="),
            "past 32 channels": good.replace("first=14 width=1", "first=14 width=19"),
            "from neither": good.replace("from=dante first=0", "from=net first=0"),
            "a sel of an unoffered pair": good.replace("sel set=phones src=talkback", "sel set=mains src=talkback"),
            "a repeated sel": good.replace("sel set=mains src=usb cue_db=0.0\n",
                                           "sel set=mains src=usb cue_db=0.0\nsel set=mains src=usb cue_db=0.0\n"),
            "a src line in a v1 status": self.status_v1.replace(
                "out n=0", 'src id=usb from=usb first=0 width=16 label="" trim_db=0.0 offer=all\nout n=0', 1),
        }
        for name, text in cases.items():
            with self.subTest(name), self.assertRaises(ValueError):
                self.web.parse_monitor_status(text)

    def test_limits_version_2_read_alike_by_both_and_written_by_the_applier(self):
        text = "MONITOR-LIMITS v=2\nmax_db=-6.0\nsrc_max_db=3.0\nstart=reference\nstart_db=-30.0\nlock=1\nref id=mains level_db=-18.0 note=\"x\"\nend\n"
        web = self.web.parse_monitor_limits(text)
        self.assertEqual((web["srcMaxDb"], web["maxDb"], web["refs"]["mains"]["levelDb"]), (3.0, -6.0, -18.0))
        self.assertEqual(apply_tests.apply_module.parse_monitor_limits(text), web)
        self.assertEqual(apply_tests.apply_module.render_monitor_limits(web), text)
        self.assertNotIn("srcMaxDb", self.web.parse_monitor_limits(self.limits_v1), "a version 1 file has none")
        for bad in (text.replace("src_max_db=3.0", "src_max_db=12.1"), text.replace("src_max_db=3.0", "src_max_db=-0.1"),
                    text.replace("src_max_db=3.0\n", ""), self.limits_v1.replace("max_db=-6.0\n", "max_db=-6.0\nsrc_max_db=1.0\n")):
            with self.subTest(bad), self.assertRaises(ValueError):
                self.web.parse_monitor_limits(bad)
            with self.assertRaises(ValueError):
                apply_tests.apply_module.parse_monitor_limits(bad)
        path = self.web.APPLY_STATE / "monitor-limits"
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(self.limits_v1)
        self.assertEqual(self.web.read_monitor_limits()["srcMaxDb"], 12.0, "a version 1 file reads as 12.0")
        path.write_text(text.replace("3.0", "4.0"))
        self.assertEqual(self.web.read_monitor_limits()["srcMaxDb"], 4.0)


class StoreV2Tests(unittest.TestCase):
    """MonitorStore against a version 2 owner: what it seeds, what it writes, and when it changes version."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        root = Path(self.tmp.name)
        self.web = base.load(base.make_spool(root), root / "aes67.conf")
        self.run_dir, self.keep_dir = root / "run", root / "keep"
        self.run_dir.mkdir()
        self.keep_dir.mkdir()
        self.clock = Clock()
        self.v2 = self.web.parse_monitor_status(v2_status())
        self.v1 = self.web.parse_monitor_status(contract_examples()[2])
        self.stderr = mock.patch.object(sys, "stderr", new=io.StringIO())
        self.stderr.start()

    def tearDown(self):
        self.stderr.stop()
        self.tmp.cleanup()

    def store(self):
        return self.web.MonitorStore(self.run_dir, self.keep_dir, clock=self.clock)

    def run_text(self):
        return (self.run_dir / "state").read_text()

    def test_a_first_meeting_selects_each_sets_first_offered_source(self):
        store = self.store()
        state, seq = store.change({"subs": False}, self.v2, 0.0)
        text = self.run_text()
        self.assertTrue(text.startswith("MONITOR-STATE v=2 seq=1\n"))
        self.assertEqual(state["sel"], {"mains": {"usb": 0.0}, "nearfield": {"usb": 0.0}, "phones": {"usb": 0.0}})
        self.assertEqual(list(state["sources"]), ["usb", "stage", "talkback"])
        self.assertEqual([state["sets"][i]["follow"] for i in ("mains", "nearfield", "phones")], [False, False, False],
                         "a set the owner reports keeps the owner's values")
        self.assertIn("src id=stage trim_db=-3.0\n", text, "a new source at the trim the owner has in force")
        self.web.parse_monitor_state(text)

    def test_a_version_1_state_is_upgraded_as_the_owner_reads_it(self):
        (self.keep_dir / "state").write_text(contract_examples()[0])
        store = self.store()
        state, _ = store.view(self.v2)
        self.assertEqual(state["sel"], {"mains": {"usb": 0.0}, "nearfield": {"usb": 0.0}, "phones": {"usb": 0.0}})
        self.assertEqual((state["sets"]["phones"]["follow"], state["sets"]["mains"]["follow"]), (True, False))
        self.assertEqual(state["sources"]["stage"], {"trimDb": -3.0}, "upgraded: every source at the trim in force")

    def test_a_version_1_owner_gets_version_1_and_a_rollback_rewrites_the_run_file(self):
        store = self.store()
        store.change({"set": "nearfield", "sum": True, "select": {"stage": True}}, self.v2, 0.0)
        self.assertIn("sel set=nearfield src=stage cue_db=0.0\n", self.run_text())
        state, seq = store.view(self.v1)
        self.assertEqual(seq, 2, "the run file rewritten for the version 1 owner")
        text = self.run_text()
        self.assertTrue(text.startswith("MONITOR-STATE v=1 seq=2\n"))
        self.assertNotIn("src ", text)
        self.assertNotIn("sources", state, "a version 1 view keeps sources to itself")
        state, seq = store.change({"set": "mains", "levelDb": -20.0}, self.v1, 0.0)
        self.assertTrue(self.run_text().startswith("MONITOR-STATE v=1 seq=3\n"))
        self.clock.now += 5
        self.assertTrue(store.tick())
        self.assertTrue((self.keep_dir / "state").read_text().startswith("MONITOR-STATE v=1 "), "the copy follows too")
        # The owner comes back as version 2: what was known of sources is still there.
        state, seq = store.view(self.v2)
        self.assertEqual((seq, state["sel"]["nearfield"]), (4, {"usb": 0.0, "stage": 0.0}))
        self.assertTrue(self.run_text().startswith("MONITOR-STATE v=2 seq=4\n"))

    def test_a_preset_change_keeps_remembered_sources_and_reseeds_a_set_left_with_none(self):
        store = self.store()
        store.change({"set": "mains", "source": "stage"}, self.v2, 0.0)
        store.change({"set": "phones", "select": {"usb": False}}, self.v2, 0.0)
        self.assertEqual(store.view(self.v2)[0]["sel"]["phones"], {}, "nothing selected is kept: silence")
        other = self.web.parse_monitor_status(v2_status(sels=[("mains", "usb", "0.0")], sources=[
            'src id=usb from=usb first=0 width=16 label="Computer" trim_db=0.0 offer=all',
            'src id=desk from=dante first=0 width=2 label="Desk" trim_db=0.0 offer=all']))
        state, _ = store.change({"subs": False}, other, 0.0)
        self.assertEqual(list(state["sources"]), ["usb", "desk", "stage", "talkback"], "the running first, then remembered")
        self.assertEqual(state["sel"]["mains"], {"stage": 0.0, "usb": 0.0},
                         "mains' only selection is not in this preset: its first offered source is added")
        self.assertEqual(state["sel"]["phones"], {}, "an empty selection stays empty")
        self.web.parse_monitor_state(self.run_text())

    def test_patch_operations(self):
        store = self.store()
        state, _ = store.change({"set": "nearfield", "sum": True, "select": {"stage": True}}, self.v2, 0.0)
        self.assertEqual((state["sets"]["nearfield"]["sum"], state["sel"]["nearfield"]), (True, {"usb": 0.0, "stage": 0.0}))
        state, _ = store.change({"set": "nearfield", "source": "stage"}, self.v2, 0.0)
        self.assertEqual(state["sel"]["nearfield"], {"stage": 0.0}, "source: the one selection")
        state, _ = store.change({"set": "phones", "sum": True, "follow": False, "select": {"talkback": True},
                                 "cueDb": {"talkback": 9.0, "usb": -6.0}}, self.v2, 0.0, 6.0)
        self.assertEqual(state["sel"]["phones"], {"usb": -6.0, "talkback": 6.0}, "a cue clamped to src_max_db")
        state, _ = store.change({"srcTrimDb": {"stage": 11.0, "usb": -24.0}}, self.v2, 0.0, 3.0)
        self.assertEqual((state["sources"]["stage"], state["sources"]["usb"]), ({"trimDb": 3.0}, {"trimDb": -24.0}))
        with self.assertRaises(self.web.MonitorRefusal) as refused:
            store.change({"set": "mains", "cueDb": {"talkback": 1.0}}, self.v2, 0.0)
        self.assertEqual(refused.exception.status, 409)
        self.assertIn("sel set=phones src=talkback cue_db=6.0\n", self.run_text())


class MonitorRouteV2Tests(MonitorServerCase):
    def setUp(self):
        super().setUp()
        self.write_status(v2_status())

    def test_get_carries_the_version_2_fields(self):
        answer = self.get()
        self.assertEqual(answer["version"], 2)
        self.assertEqual(answer["effective"]["sets"]["nearfield"]["sumDb"], 4.6)
        self.assertEqual((answer["effective"]["netActive"], answer["effective"]["sources"]),
                         (True, {"usb": 0.0, "stage": -3.0, "talkback": 0.0}))
        self.assertEqual(answer["effective"]["sel"]["phones"], {"usb": -6.0, "talkback": 3.0})
        self.assertEqual([s["id"] for s in answer["topology"]["sources"]], ["usb", "stage", "talkback"])
        self.assertEqual(answer["state"]["sel"], {"mains": {"usb": 0.0}, "nearfield": {"usb": 0.0}, "phones": {"usb": 0.0}},
                         "nothing written yet: each set seeded on its first offered source")
        self.assertEqual(answer["limits"]["srcMaxDb"], 12.0)
        self.assertFalse((self.run_dir / "state").exists(), "a GET writes nothing")

    def test_posts_write_a_version_2_run_file(self):
        status, answer = self.post({"set": "nearfield", "sum": True, "select": {"stage": True, "usb": True}})
        self.assertEqual((status, answer["version"]), (200, 2))
        self.assertTrue((self.run_dir / "state").read_text().startswith("MONITOR-STATE v=2 seq=1\n"))
        self.assertEqual(self.post({"set": "mains", "source": "stage"})[1]["state"]["sel"]["mains"], {"stage": 0.0})
        (self.state / "monitor-limits").write_text(
            "MONITOR-LIMITS v=2\nmax_db=0.0\nsrc_max_db=6.0\nstart=last\nstart_db=-30.0\nlock=0\nend\n")
        state = self.post({"srcTrimDb": {"stage": 12.0}})[1]["state"]
        self.assertEqual(state["sources"]["stage"], {"trimDb": 6.0}, "clamped to the limits' src_max_db")
        state = self.post({"set": "phones", "sum": True, "select": {"talkback": True}, "cueDb": {"talkback": -3.0}})[1]["state"]
        self.assertEqual(state["sel"]["phones"], {"usb": 0.0, "talkback": -3.0})
        self.assertTrue(self.post({"set": "phones", "follow": True})[1]["state"]["sets"]["phones"]["follow"])
        _, written = self.run_state()
        self.assertEqual(written["sel"]["phones"], {"usb": 0.0, "talkback": -3.0})

    def test_version_2_refusals(self):
        cases = [
            ({"set": "mains", "follow": True}, 409),                      # follow is for headphones
            ({"set": "mains", "source": "talkback"}, 409),                # not offered to mains
            ({"set": "mains", "select": {"talkback": True}}, 409),
            ({"set": "mains", "source": "nothing"}, 409),                 # not in the preset
            ({"srcTrimDb": {"nothing": 0.0}}, 409),
            ({"set": "mains", "cueDb": {"stage": 0.0}}, 409),             # not selected
            ({"set": "mains", "source": "usb", "select": {"usb": True}}, 400),
            ({"set": "mains", "source": "Usb"}, 400),
            ({"set": "mains", "select": {"usb": 1}}, 400),
            ({"set": "mains", "select": {}}, 400),
            ({"set": "mains", "select": ["usb"]}, 400),
            ({"set": "mains", "sum": 1}, 400),
            ({"set": "phones", "cueDb": {"usb": 12.1}}, 400),
            ({"srcTrimDb": {"usb": -24.1}}, 400),
            ({"srcTrimDb": {"usb": "0"}}, 400),
            ({"sum": True}, 400),                                         # needs set or sets
            ({"source": "usb"}, 400),
        ]
        for body, expected in cases:
            with self.subTest(body=body):
                self.assertEqual(self.post(body)[0], expected)
        self.assertFalse((self.run_dir / "state").exists(), "nothing written by a refusal")

    def test_version_2_keys_are_refused_while_the_owner_is_version_1(self):
        self.write_status(status_text())
        for body in ({"set": "mains", "sum": True}, {"srcTrimDb": {"usb": 0.0}}, {"set": "mains", "source": "usb"}):
            with self.subTest(body=body):
                status, answer = self.post(body)
                self.assertEqual(status, 409)
                self.assertIn("sources", answer["error"])
        status, answer = self.post({"set": "mains", "levelDb": -20.0})
        self.assertEqual((status, answer["version"]), (200, 1))
        self.assertTrue((self.run_dir / "state").read_text().startswith("MONITOR-STATE v=1 "))

    def test_src_max_db_is_asked_of_the_applier_only_for_a_version_2_owner(self):
        status, _ = self.post({"srcMaxDb": 6.0}, route="/api/apply/monitor-limits")
        self.assertEqual(status, 202)
        self.assertEqual(self.requests()[-1]["srcMaxDb"], 6.0)
        self.assertEqual(self.post({"srcMaxDb": 12.1}, route="/api/apply/monitor-limits")[0], 400)
        self.write_status(status_text())
        self.assertEqual(self.post({"srcMaxDb": 6.0}, route="/api/apply/monitor-limits")[0], 409)
        self.assertEqual(len(self.requests()), 1)

    def test_health_says_sources_from_a_version_2_status(self):
        control = self.web.monitor_control(True, {"dante": {"state": "active"}}, True)
        self.assertTrue(control["sources"], "a version 2 status, whatever the binary")
        self.write_status(status_text())
        self.assertFalse(self.web.monitor_control(True, {"dante": {"state": "active"}}, True)["sources"])


class ApplierMonitorV2Tests(unittest.TestCase):
    apply = apply_tests.apply_module

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.env = apply_tests.Env(self.tmp.name)
        self.runner = apply_tests.FakeRunner(self.env)
        self.applier = apply_tests.make(self.env, self.runner)
        self.applier.ensure_state()
        self.path = self.env.state / "monitor-limits"
        self.status = self.env.run_dir / "monitor.status"
        self.count = 0

    def tearDown(self):
        self.tmp.cleanup()

    def request(self, **fields):
        self.count += 1
        body = {"id": f"{self.count:010x}", "profile": "dsp-direct", "expectedProfile": None,
                "requestedAt": time.time(), "requestedBy": "bryan"}
        body.update(fields)
        self.env.drop(body)
        return body

    def test_version_2_only_while_the_status_says_so(self):
        self.status.write_text(V2_STATUS)
        self.assertEqual(self.applier.monitor_status_version(), 2)
        result = self.applier.apply(self.request(kind="monitor-limits", maxDb=-6.0))
        self.assertEqual(result["state"], "done", result["error"])
        self.assertEqual(self.path.read_text(),
                         "MONITOR-LIMITS v=2\nmax_db=-6.0\nsrc_max_db=12.0\nstart=last\nstart_db=-30.0\nlock=0\nend\n")
        result = self.applier.apply(self.request(kind="monitor-limits", srcMaxDb=3.0))
        self.assertEqual((result["state"], result["limits"]["srcMaxDb"]), ("done", 3.0))
        self.assertIn("src_max_db=3.0\n", self.path.read_text())
        self.assertEqual(self.applier.apply(self.request(kind="monitor-limits", srcMaxDb=12.1))["state"], "refused")
        # A version 1 owner: srcMaxDb refused; the file rewritten as version 1, the receipt saying what went.
        self.status.write_text(contract_examples()[2])
        self.assertEqual(self.applier.monitor_status_version(), 1)
        refused = self.applier.apply(self.request(kind="monitor-limits", srcMaxDb=6.0))
        self.assertEqual(refused["state"], "refused")
        self.assertIn("MONITOR v=2", refused["error"])
        result = self.applier.apply(self.request(kind="monitor-reference", set="mains", levelDb=-20.0))
        self.assertEqual((result["state"], result["srcMaxDbDropped"]), ("done", 3.0))
        self.assertTrue(self.path.read_text().startswith("MONITOR-LIMITS v=1\nmax_db=-6.0\nstart=last\n"))
        self.assertIn("dropped", result["steps"][0]["detail"])

    def test_a_status_that_does_not_read_whole_is_version_1(self):
        for text in (V2_STATUS[:-4], "MONITOR v=2 gen=1\n", V2_STATUS.replace("MONITOR v=2", "MONITOR v=1")):
            self.status.write_text(text)
            self.assertEqual(self.applier.monitor_status_version(), 1, text[:30])
        self.status.unlink()
        os.symlink(self.env.root / "aes67.conf", self.status)
        self.assertEqual(self.applier.monitor_status_version(), 1, "a link is not read")
        self.status.unlink()
        self.assertEqual(self.applier.monitor_status_version(), 1, "no status")

    def test_version_3_status_allows_version_2_limits(self):
        v3_status = V3_STATUS
        self.status.write_text(v3_status)
        self.assertEqual(self.applier.monitor_status_version(), 2)
        result = self.applier.apply(self.request(kind="monitor-limits", srcMaxDb=6.0))
        self.assertEqual((result["state"], result["limits"]["srcMaxDb"]), ("done", 6.0))
        self.assertIn("src_max_db=6.0\n", self.path.read_text())


def contract_v3_examples():
    """MONITOR-FILES.md's two version 3 files, in order: state, status."""
    blocks = re.findall(r"#### A version 3 file\n\n```\n(.*?)```", CONTRACT.read_text(), re.S)
    assert len(blocks) == 2, len(blocks)
    return blocks


V3_STATE, V3_STATUS = contract_v3_examples()


class FormatV3Tests(unittest.TestCase):
    """Version 3 (Talkback): round-trip parsing/rendering and validation."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        root = Path(self.tmp.name)
        self.web = base.load(base.make_spool(root), root / "aes67.conf")

    def tearDown(self):
        self.tmp.cleanup()

    def test_the_version_3_state_parses_and_renders_byte_for_byte(self):
        seq, state = self.web.parse_monitor_state(V3_STATE)
        self.assertEqual(seq, 12)
        self.assertEqual((state["talk"], state["talkIn"], state["talkDb"]), (True, 31, 0.0))
        self.assertEqual(self.web.monitor_state_version(state), 3)
        self.assertEqual(self.web.render_monitor_state(seq, state), V3_STATE)
        v2_rendered = self.web.render_monitor_state(seq, state, 2)
        self.assertTrue(v2_rendered.startswith("MONITOR-STATE v=2 seq=12\n"))
        self.assertNotIn("talk ", v2_rendered)

    def test_hostile_version_3_state_files_are_refused(self):
        cases = {
            "missing talk": V3_STATE.replace("talk on=1 in=31 db=0.0\n", ""),
            "version 4": V3_STATE.replace("MONITOR-STATE v=3", "MONITOR-STATE v=4"),
            "talk on=2": V3_STATE.replace("talk on=1", "talk on=2"),
            "talk in=32": V3_STATE.replace("in=31", "in=32"),
            "talk db under -24": V3_STATE.replace("db=0.0", "db=-24.1"),
            "talk db over 12": V3_STATE.replace("db=0.0", "db=12.1"),
            "talk line in v2 state": V2_STATE.replace("end\n", "talk on=0 in=0 db=0.0\nend\n"),
        }
        for name, text in cases.items():
            with self.subTest(name), self.assertRaises(ValueError):
                self.web.parse_monitor_state(text)

    def test_the_version_3_status_parses(self):
        status = self.web.parse_monitor_status(V3_STATUS)
        self.assertEqual(status["version"], 3)
        self.assertEqual(status["talk"], {"on": True, "in": 31, "db": 0.0})
        eff = self.web.monitor_effective(status)
        self.assertEqual(eff["talk"], {"on": True, "in": 31, "db": 0.0})
        self.assertIn("sources", self.web.monitor_topology(status))


class StoreV3Tests(unittest.TestCase):
    """Hot-mic safety and v3 <-> v2 downgrades in MonitorStore."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        root = Path(self.tmp.name)
        self.web = base.load(base.make_spool(root), root / "aes67.conf")
        self.run_dir, self.keep_dir = root / "run", root / "keep"
        self.run_dir.mkdir()
        self.keep_dir.mkdir()
        self.clock = Clock()
        self.v3 = self.web.parse_monitor_status(V3_STATUS)
        self.v2 = self.web.parse_monitor_status(v2_status())
        self.stderr = mock.patch.object(sys, "stderr", new=io.StringIO())
        self.stderr.start()

    def tearDown(self):
        self.stderr.stop()
        self.tmp.cleanup()

    def store(self):
        return self.web.MonitorStore(self.run_dir, self.keep_dir, clock=self.clock)

    def test_hot_mic_never_persists_across_restart_or_remembered_copy(self):
        # Active talk in run file on load is forced off and rewritten at once.
        (self.run_dir / "state").write_text(V3_STATE.replace("db=0.0", "db=3.5"))
        store = self.store()
        state, seq = store.view(self.v3)
        self.assertEqual((state["talk"], state["talkIn"], state["talkDb"]), (False, 31, 3.5))
        _, disk = self.web.parse_monitor_state((self.run_dir / "state").read_text())
        self.assertFalse(disk["talk"])
        self.assertEqual(seq, 13)
        # Turning talk on remembers talk=False in keep_dir while preserving talkIn/talkDb.
        state, _ = store.change({"talk": True, "talkIn": 12, "talkDb": -4.0}, self.v3, 0.0)
        self.assertTrue(state["talk"])
        kept_seq, kept = self.web.parse_monitor_state(store.remembered_text().decode("ascii"))
        self.assertEqual(kept_seq, 14)
        self.assertEqual((kept["talk"], kept["talkIn"], kept["talkDb"]), (False, 12, -4.0))
        # Loading from keep_dir with talk=True forces talk=False as well.
        (self.run_dir / "state").unlink()
        (self.keep_dir / "state").write_text(V3_STATE)
        reloaded, _ = self.store().view(self.v3)
        self.assertEqual((reloaded["talk"], reloaded["talkIn"]), (False, 31))

    def test_version_3_downgrades_to_version_2_and_returns(self):
        store = self.store()
        store.change({"talk": True, "talkIn": 9, "talkDb": 1.5}, self.v3, 0.0)
        v2_state, _ = store.view(self.v2)
        self.assertNotIn("talk", v2_state)
        self.assertTrue((self.run_dir / "state").read_text().startswith("MONITOR-STATE v=2 "))
        v3_back, _ = store.view(self.v3)
        self.assertEqual((v3_back["talkIn"], v3_back["talkDb"]), (9, 1.5))


class MonitorRouteV3Tests(MonitorServerCase):
    def setUp(self):
        super().setUp()
        self.write_status(V3_STATUS)

    def test_get_and_post_talkback_and_dante_rx_bounds(self):
        answer = self.get()
        self.assertEqual(answer["version"], 3)
        self.assertEqual(answer["effective"]["talk"], {"on": True, "in": 31, "db": 0.0})
        self.assertEqual(answer["state"]["talk"], False, "GET clears/seeds talk=False")
        self.set_snapshot()
        self.web.Handler.collector._snapshot["device"] = {"name": "USB-AoIP", "danteRx": 16, "danteTx": 16}
        self.assertEqual(self.post({"talkIn": 16})[0], 400, "talkIn past 16ch danteRx refused")
        status, ok = self.post({"talk": True, "talkIn": 15, "talkDb": -3.24})
        self.assertEqual((status, ok["version"]), (200, 3))
        self.assertEqual((ok["state"]["talk"], ok["state"]["talkIn"], ok["state"]["talkDb"]), (True, 15, -3.2))
        self.web.Handler.collector._snapshot["device"] = {"name": "USB-AoIP", "danteRx": 32, "danteTx": 32}
        self.assertEqual(self.post({"talkIn": 31})[0], 200)
        for bad in ({"talk": 1}, {"talkIn": True}, {"talkIn": -1}, {"talkIn": 32}, {"talkDb": -24.1}, {"talkDb": 12.1}):
            self.assertEqual(self.post(bad)[0], 400, bad)
        # Apply srcMaxDb works against version 3 owner.
        self.assertEqual(self.post({"srcMaxDb": 5.0}, route="/api/apply/monitor-limits")[0], 202)
        # Against version 2 owner: talkback keys are 409 Conflict.
        self.write_status(v2_status())
        for body in ({"talk": True}, {"talkIn": 0}, {"talkDb": 0.0}):
            self.assertEqual(self.post(body)[0], 409, body)

    def test_health_says_talkback_from_version_3_status(self):
        ctl = self.web.monitor_control(True, {"dante": {"state": "active"}}, True)
        self.assertTrue(ctl["talkback"])
        self.assertTrue(ctl["sources"])
        self.write_status(v2_status())
        ctl2 = self.web.monitor_control(True, {"dante": {"state": "active"}}, True)
        self.assertFalse(ctl2["talkback"])
        self.assertTrue(ctl2["sources"])


if __name__ == "__main__":
    unittest.main()
