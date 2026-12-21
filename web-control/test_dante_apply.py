"""Tests for usb16x16-apply's Dante backend: the same requests against
usb16x16-dante.service, with systemd and the owner stood in by a scripted
runner and the configuration checked by the real usb16x16-dante-start.
Run: python3 -m unittest web-control/test_dante_apply.py"""
import base64
import contextlib
import hashlib
import io
import importlib.machinery
import importlib.util
import json
import os
import subprocess
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

HERE = Path(__file__).resolve().parent
REPO = HERE.parent
loader = importlib.machinery.SourceFileLoader("usb16x16_apply_dante", str(HERE / "usb16x16-apply"))
spec = importlib.util.spec_from_loader("usb16x16_apply_dante", loader)
apply_module = importlib.util.module_from_spec(spec)
loader.exec_module(apply_module)

START = REPO / "dante/service/usb16x16-dante-start"


def artifact(gain=1.0, inputs=16, name="straight", rate=48000):
    rows = lambda count, fmt: "".join(fmt(c) for c in range(count))
    return ("usb16x16-dsp 1\npreset " + name + f"\nrate {rate}\nchannels 16\ninternal 16\nmaxdelay {rate // 100}\n"
            f"expand {inputs}\n" + rows(inputs, lambda c: f"{c} {c} {gain}\n") + "branch 0\nassign 16\n"
            + rows(16, lambda c: f"{c} {c} 1\n") + "output 16\n" + rows(16, lambda c: f"{c} 0 1 0\n") + "end\n").encode()


def sha(data):
    return hashlib.sha256(data).hexdigest()


class FakeRunner:
    """systemd, the journal and the owner as a small model; the wrapper is the real one."""

    def __init__(self, env, fail_start_for=None, fatal_after_start_for=None, never_netstart_for=None,
                 restart_during_settle_for=None, owner_ignores_live=False, owner_refuses_live=False,
                 host=(48000, 48000), host_after=None, old_owner=False, rate_request=False):
        self.env = env
        self.host = host                # the gadget's Capture/Playback Rate; None: unreadable
        self.rate_request = rate_request  # the gadget has Device Rate Request (the Mac then follows)
        self.host_after = host_after    # (seconds, rates): what the host reads once that much time has passed
        self.old_owner = old_owner      # an owner without --rate (62879558): RATE in owner.conf is fatal
        self.started_at = time.time()
        self.clock = time.time()
        self.unit = "active"
        self.invocation = 1
        self.log = env.start_lines(env.live())
        self.calls = []
        self.fail_start_for = fail_start_for
        self.fatal_after_start_for = fatal_after_start_for
        self.never_netstart_for = never_netstart_for
        self.restart_during_settle_for = restart_during_settle_for
        self.owner_ignores_live = owner_ignores_live
        self.owner_refuses_live = owner_refuses_live
        self.ticks = 0
        self.seen_live = None
        self.generation = 0

    def now(self):
        return self.clock

    def sleep(self, seconds):
        self.clock += seconds
        self.ticks += 1
        live = self.env.live()
        if self.unit == "active" and self.fatal_after_start_for == live and self.ticks == 3:
            self.log.append("NETERROR count=1 last=-32 (Broken pipe) t=3.000")
        if self.unit == "active" and self.restart_during_settle_for == live and self.ticks == 4:
            self.invocation += 1
        # the owner's live follower
        path = self.env.run_dir / "dsp-live.dsp"
        if self.unit == "active" and path.exists() and not self.owner_ignores_live:
            data = path.read_bytes()
            if sha(data) != self.seen_live:
                self.seen_live = sha(data)
                state = "refused" if self.owner_refuses_live else "applied"
                reason = "shape differs" if self.owner_refuses_live else ""
                if state == "applied":
                    self.generation += 1
                (self.env.run_dir / "dsp-live.status").write_text(
                    f'DSPLIVE gen={self.generation} sha256={self.seen_live} state={state} reason="{reason}" t_us={int(self.clock * 1e6)}\n')

    def run(self, argv, timeout=60.0, env=None):
        self.calls.append(argv)
        if argv[:3] == ["systemctl", "show", "-p"]:
            if argv[3] == "ActiveState,InvocationID":
                return 0, f"{self.unit}\ninv{self.invocation}"
            return 0, self.unit if argv[3] == "ActiveState" else f"inv{self.invocation}"
        if argv[:2] == ["systemctl", "reset-failed"]:
            return 0, ""
        if argv[:2] == ["systemctl", "stop"]:
            self.unit = "inactive"
            for name in ("dsp-live.dsp", "dsp-live.status"):   # RuntimeDirectory goes with the unit
                (self.env.run_dir / name).unlink(missing_ok=True)
            return 0, ""
        if argv[:2] == ["systemctl", "start"]:
            live = self.env.live()
            self.invocation += 1
            self.ticks = 0
            self.seen_live = None
            self.generation = 0
            if self.fail_start_for == live:
                self.unit = "failed"
                self.log = ["usb16x16-dante-start: REFUSED: DSP_PRESET is missing or unreadable"]
                return 0, ""
            self.unit = "active"
            if self.old_owner and "RATE" in self.env.conf_values():
                self.unit = "failed"
                self.log = ["unknown option --rate"]
                return 0, ""
            self.log = self.env.start_lines(live, netstart=self.never_netstart_for != live)
            return 0, ""
        if argv[0] == "journalctl":
            return 0, "\n".join(self.log) if argv[-1] == f"_SYSTEMD_INVOCATION_ID=inv{self.invocation}" else ""
        if argv[0] == apply_module.DANTE_START:
            completed = subprocess.run([str(START), "--print"], capture_output=True, text=True,
                                       env={**os.environ, **(env or {}), "USB16X16_DSP_DIR": str(self.env.dsp_dir)})
            return completed.returncode, completed.stdout + completed.stderr
        if argv[0] == apply_module.OFFLINE_RUNNER:
            return 0, "loaded preset internal=16 biquads=0"
        if argv[:2] == ["systemctl", "poweroff"]:
            return 0, ""
        if argv[0] == "amixer" and argv[3] == "cset":
            if not self.rate_request:
                return 1, "amixer: Cannot find the given element"
            self.host = (int(argv[-1]), int(argv[-1]))
            self.host_after = None
            return 0, ""
        if argv[0] == "amixer":
            host = self.host
            if self.host_after and self.clock - self.started_at >= self.host_after[0]:
                host = self.host_after[1]
            if host is None:
                return 1, "amixer: Cannot find the given element"
            value = host[0] if "Capture" in argv[-1] else host[1]
            return 0, f"numid=8,iface=PCM,name='x'\n  ; type=INTEGER\n  : values={value}\n"
        raise AssertionError(f"unexpected command {argv}")


class Env:
    def __init__(self, root):
        self.root = Path(root)
        self.inbox = self.root / "inbox"
        self.inbox.mkdir()
        self.state = self.root / "state"
        self.run_dir = self.root / "run"
        self.run_dir.mkdir()
        self.dsp_dir = self.root / "dsp"
        self.dsp_dir.mkdir()
        self.conf = self.root / "owner.conf"
        self.conf.write_text("# as installed\nMETERS=1\n")
        self.inferno = self.root / "asound-inferno-owner.conf"
        self.set_inferno(48000, "48000")
        self.rate_request = self.root / "run-rate-request"

    def set_inferno(self, rate, supported):
        self.inferno.write_text(f'pcm.inferno {{\n\ttype inferno\n\tSAMPLE_RATE "{rate}"\n'
                                f'\t# patches/0004\n\tSUPPORTED_SAMPLE_RATES "{supported}"\n\tRX_CHANNELS "16"\n}}\n')

    def inferno_rate(self):
        return apply_module.inferno_rates(self.inferno.read_text())[0]

    def conf_values(self):
        return apply_module.parse_owner_conf(self.conf.read_text())

    def live(self):
        return apply_module.dante_profile_of(self.conf_values())

    def install(self, slug, data):
        path = self.dsp_dir / f"dante-{slug}.dsp"
        path.write_bytes(data)
        return path

    def start_lines(self, live, netstart=True):
        rate = self.conf_values().get("RATE", "48000")
        lines = [f"START usb16x16-dante-owner mode=usb pcm=inferno rate={rate} period=64"]
        if live != "direct":
            preset = self.conf_values()["DSP_PRESET"]
            lines += [f"DSP loaded file={preset} preset=\"x\" internal=16 biquads=0 delay_frames=0 shape=abc",
                      "DSPLIVE following file=/run/usb16x16-dante/dsp-live.dsp status=/run/usb16x16-dante/dsp-live.dsp.status"]
        if self.conf_values().get("METERS") == "1":
            lines.append("METERS publishing file=/run/usb16x16-dante/meters.txt window_frames=2400")
        if netstart:
            lines.append("NETSTART capture=RUNNING playback=RUNNING")
        return lines


class DanteFixture(unittest.TestCase):
    """The Dante environment and its helpers; it holds no tests."""

    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.env = Env(self.directory.name)
        runner_path = Path(self.directory.name) / "offline"
        runner_path.write_text("")
        self.saved = (apply_module.DSP_DIR, apply_module.OFFLINE_RUNNER, apply_module.DANTE_INFERNO_CONF,
                      apply_module.DANTE_RATE_REQUEST)
        apply_module.DSP_DIR = self.env.dsp_dir
        apply_module.OFFLINE_RUNNER = str(runner_path)
        apply_module.DANTE_INFERNO_CONF = self.env.inferno
        apply_module.DANTE_RATE_REQUEST = self.env.rate_request
        self.counter = 0

    def tearDown(self):
        (apply_module.DSP_DIR, apply_module.OFFLINE_RUNNER, apply_module.DANTE_INFERNO_CONF,
         apply_module.DANTE_RATE_REQUEST) = self.saved
        self.directory.cleanup()

    def make(self, runner=None, **options):
        self.runner = runner or FakeRunner(self.env, **options)
        applier = apply_module.DanteApplier(inbox=self.env.inbox, state_dir=self.env.state, conf_path=self.env.conf,
                                            run_dir=self.env.run_dir, runner=self.runner, start_timeout=20, settle=5, poll=1)
        # The arbiter's kind as the --rate-request entry passes it; the inbox never can.
        applier.apply_rate = lambda request: applier.apply(request, rate_trigger=True)
        return applier

    def request(self, **fields):
        self.counter += 1
        base = {"id": f"{self.counter:08x}", "requestedAt": time.time(), "requestedBy": "test"}
        base.update(fields)
        return base

    def with_artifact(self, data, **fields):
        request = self.request(**fields)
        (self.env.inbox / f"{request['id']}.dsp").write_bytes(data)
        request.update(artifactFile=f"{request['id']}.dsp", artifactSha256=sha(data))
        return request

    def with_rates(self, request, rates):
        """Add rateArtifacts {rate: data} to a request, files in the inbox as the web service writes them."""
        extra = {}
        for rate, data in rates.items():
            name = f"{request['id']}-{rate}.dsp"
            (self.env.inbox / name).write_bytes(data)
            extra[str(rate)] = {"file": name, "sha256": sha(data)}
        request["rateArtifacts"] = extra
        return request

    def load_checks(self):
        return [c[1:] for c in self.runner.calls if c[0] == apply_module.OFFLINE_RUNNER]

    def commands(self):
        return [" ".join(c[:2]) for c in self.runner.calls if c[0] == "systemctl" and c[1] in ("stop", "start", "poweroff")]


class DanteApplyTest(DanteFixture):
    # ---- parsing and rendering

    def test_owner_conf_round_trip_is_what_the_wrapper_accepts(self):
        path = self.env.install("a", artifact())
        text = apply_module.render_owner_conf("1", path, sha(artifact()))
        values = apply_module.parse_owner_conf(text)
        self.assertEqual(values, {"METERS": "1", "DSP_PRESET": str(path), "DSP_SHA256": sha(artifact()), "DSP_LIVE": "1"})
        self.assertEqual(apply_module.dante_profile_of(values), "dante-a")
        self.assertEqual(apply_module.dante_profile_of({"METERS": "1"}), "direct")
        self.assertNotIn("DSP_", apply_module.render_owner_conf("0", None, None))
        with self.assertRaises(apply_module.Refused):
            apply_module.parse_owner_conf("METERS=1\nPROFILE=dsp-direct\n")

    def test_stack_detection(self):
        class Enabled:
            def __init__(self, answer): self.answer = answer
            def run(self, argv, timeout=10): return (0 if self.answer == "enabled" else 1), self.answer
        os.environ.pop("USB16X16_STACK", None)
        self.assertEqual(apply_module.detect_stack(Enabled("enabled")), "dante")
        self.assertEqual(apply_module.detect_stack(Enabled("disabled")), "aes67")
        os.environ["USB16X16_STACK"] = "aes67"
        try:
            self.assertEqual(apply_module.detect_stack(Enabled("enabled")), "aes67")
        finally:
            del os.environ["USB16X16_STACK"]

    # ---- profile switches

    def test_switch_to_an_installed_preset_and_back(self):
        path = self.env.install("room", artifact())
        applier = self.make()
        result = applier.apply(self.request(profile="dante-room", expectedProfile="direct"))
        self.assertEqual(result["state"], "done", result["error"])
        self.assertEqual(self.env.conf_values(), {"METERS": "1", "DSP_PRESET": str(path), "DSP_SHA256": sha(artifact()), "DSP_LIVE": "1"})
        self.assertEqual(self.commands(), ["systemctl stop", "systemctl start"])
        self.assertEqual([s["name"] for s in result["steps"]], ["validating", "stopping", "switching", "starting", "verifying", "settling"])
        self.assertEqual(result["previousProfile"], "direct")
        self.assertEqual(result["live"], "dante-room")
        self.assertEqual(result["stack"], "dante")
        self.assertTrue(any(v.startswith("DSP loaded") for v in result["startLines"]["dante-room"]))
        self.assertTrue((self.env.state / "receipts" / f"{result['id']}.json").exists())
        result = self.make().apply(self.request(profile="direct", expectedProfile="dante-room"))
        self.assertEqual(result["state"], "done", result["error"])
        self.assertEqual(self.env.conf_values(), {"METERS": "1"})

    def test_meters_setting_is_kept_across_a_switch(self):
        self.env.conf.write_text("METERS=0\n")
        self.env.install("room", artifact())
        self.assertEqual(self.make().apply(self.request(profile="dante-room"))["state"], "done")
        self.assertEqual(self.env.conf_values()["METERS"], "0")

    def test_refusals_change_nothing(self):
        self.env.install("room", artifact())
        before = self.env.conf.read_text()
        cases = [
            (dict(profile="direct"), "already the live profile"),
            (dict(profile="dante-missing"), "not installed"),
            (dict(profile="dsp-loaded"), "not installed"),
            (dict(profile="Dante Room"), "lower-case"),
            (dict(profile="dante-room", expectedProfile="dante-other"), "the page expected"),
            (dict(profile="dante-room", requestedAt=time.time() - 600), "old"),
            (dict(profile="dante-room", id="nothex"), "request id"),
            (dict(kind="halt"), "unknown request kind"),
        ]
        for fields, expected in cases:
            result = self.make().apply(self.request(**fields))
            self.assertEqual(result["state"], "refused", fields)
            self.assertIn(expected, result["error"])
            self.assertEqual(self.commands(), [], fields)
        self.assertEqual(self.env.conf.read_text(), before)

    def test_an_installed_file_that_fails_the_guards_is_not_switched_to(self):
        self.env.install("bad", b"not an artifact\n")
        result = self.make().apply(self.request(profile="dante-bad"))
        self.assertEqual(result["state"], "refused")
        self.assertEqual(self.commands(), [])

    def test_missing_configuration_is_a_refusal(self):
        self.env.conf.unlink()
        result = self.make(runner=FakeRunnerNoConf()).apply(self.request(profile="direct"))
        self.assertEqual(result["state"], "refused")
        self.assertIn("not installed", result["error"])

    def test_failed_start_rolls_back(self):
        self.env.install("room", artifact())
        before = self.env.conf.read_text()
        result = self.make(fail_start_for="dante-room").apply(self.request(profile="dante-room"))
        self.assertEqual(result["state"], "rolled-back")
        self.assertIn("failed", result["error"])
        self.assertEqual(self.env.conf.read_text(), before)
        self.assertEqual(self.commands(), ["systemctl stop", "systemctl start", "systemctl stop", "systemctl start"])
        self.assertEqual(result["live"], "direct")

    def test_fatal_line_during_settle_rolls_back(self):
        self.env.install("room", artifact())
        result = self.make(fatal_after_start_for="dante-room").apply(self.request(profile="dante-room"))
        self.assertEqual(result["state"], "rolled-back")
        self.assertIn("NETERROR", result["error"])
        self.assertEqual(self.env.live(), "direct")

    def test_a_restart_by_itself_during_settle_rolls_back(self):
        self.env.install("room", artifact())
        result = self.make(restart_during_settle_for="dante-room").apply(self.request(profile="dante-room"))
        self.assertEqual(result["state"], "rolled-back")
        self.assertIn("restarted by itself", result["error"])

    def test_streams_that_never_start_time_out_and_roll_back(self):
        self.env.install("room", artifact())
        result = self.make(never_netstart_for="dante-room").apply(self.request(profile="dante-room"))
        self.assertEqual(result["state"], "rolled-back")
        self.assertIn("not up within", result["error"])

    def test_rollback_that_also_fails_is_failed(self):
        self.env.install("a", artifact())
        self.env.install("b", artifact(0.5))
        self.assertEqual(self.make().apply(self.request(profile="dante-a"))["state"], "done")
        runner = FakeRunner(self.env, fail_start_for="dante-b")
        runner.fail_start_for = None
        applier = self.make(runner=runner)
        original_start = runner.run
        def failing(argv, timeout=60.0, env=None):
            if argv[:2] == ["systemctl", "start"]:
                runner.invocation += 1
                runner.unit = "failed"
                runner.log = ["FATAL the plugin's network threads did not appear"]
                return 0, ""
            return original_start(argv, timeout, env)
        runner.run = failing
        result = applier.apply(self.request(profile="dante-b"))
        self.assertEqual(result["state"], "failed")
        self.assertIn("rollback to dante-a also failed", result["error"])

    def test_a_configuration_the_wrapper_rejects_is_not_started(self):
        # The file changes between validation and the switch: the wrapper's hash check catches it.
        path = self.env.install("room", artifact())
        applier = self.make()
        original = applier.check_conf_text
        def tamper(text):
            path.write_bytes(artifact(0.25))
            return original(text)
        applier.check_conf_text = tamper
        result = applier.apply(self.request(profile="dante-room"))
        self.assertIn(result["state"], ("rolled-back", "failed"))
        self.assertIn("usb16x16-dante-start rejects", result["error"])
        self.assertEqual(self.env.live(), "direct")

    # ---- presets

    def test_preset_installs_and_switches(self):
        data = artifact(0.5, name="Room A")
        result = self.make().apply(self.with_artifact(data, kind="preset", name="Room A", slug="room-a", expectedProfile="direct"))
        self.assertEqual(result["state"], "done", result["error"])
        installed = self.env.dsp_dir / "dante-room-a.dsp"
        self.assertEqual(installed.read_bytes(), data)
        self.assertEqual(self.env.live(), "dante-room-a")
        self.assertEqual(self.env.conf_values()["DSP_SHA256"], sha(data))
        self.assertEqual(result["stats"]["biquads"], 0)
        self.assertTrue(any(c[0] == apply_module.OFFLINE_RUNNER for c in self.runner.calls), "load-checked first")
        self.assertFalse((self.env.inbox / result["request"]["artifactSha256"]).exists())

    def test_reapplying_the_live_slug_restarts_onto_the_new_file(self):
        self.assertEqual(self.make().apply(self.with_artifact(artifact(0.5), kind="preset", name="Room", slug="room"))["state"], "done")
        result = self.make().apply(self.with_artifact(artifact(0.25, inputs=8), kind="preset", name="Room", slug="room",
                                                      expectedProfile="dante-room"))
        self.assertEqual(result["state"], "done", result["error"])
        self.assertEqual(self.env.conf_values()["DSP_SHA256"], sha(artifact(0.25, inputs=8)))
        self.assertEqual(self.commands(), ["systemctl stop", "systemctl start"])

    def test_preset_refusals(self):
        good = artifact()
        cases = [
            (self.with_artifact(good, kind="preset", name="x", slug="Bad Slug"), "slug"),
            (self.with_artifact(good, kind="preset", name="x/y", slug="ok"), "preset name"),
            (self.with_artifact(b"junk", kind="preset", name="x", slug="ok"), "artifact"),
            ({**self.with_artifact(good, kind="preset", name="x", slug="ok"), "artifactSha256": "0" * 64}, "hash does not match"),
            (self.with_artifact(good, kind="preset", name="x", slug="ok", expectedProfile="dante-z"), "the page expected"),
        ]
        for request, expected in cases:
            result = self.make().apply(request)
            self.assertEqual(result["state"], "refused", expected)
            self.assertIn(expected, result["error"])
        self.assertEqual(list(self.env.dsp_dir.iterdir()), [])
        self.assertEqual(self.env.live(), "direct")

    def test_unstable_section_is_refused(self):
        text = artifact().decode().replace("branch 0\n", "branch 1\n0 1\n1 0 0 -2.5 1.2\n")
        result = self.make().apply(self.with_artifact(text.encode(), kind="preset", name="x", slug="ok"))
        self.assertEqual(result["state"], "refused")
        self.assertIn("unstable", result["error"])

    def test_cap_and_remove(self):
        for index in range(apply_module.USER_PROFILE_CAP):
            self.env.install(f"p{index}", artifact())
        result = self.make().apply(self.with_artifact(artifact(), kind="preset", name="x", slug="one-more"))
        self.assertEqual(result["state"], "refused")
        self.assertIn("remove one first", result["error"])
        result = self.make().apply(self.request(kind="remove", slug="p0"))
        self.assertEqual(result["state"], "done", result["error"])
        self.assertFalse((self.env.dsp_dir / "dante-p0.dsp").exists())
        self.assertEqual(self.commands(), [])

    def test_transactional_evict_at_cap_and_rollback_safety(self):
        for index in range(apply_module.USER_PROFILE_CAP):
            self.env.install(f"p{index}", artifact())
        # Refuses evicting unknown or live preset.
        bad = self.make().apply(self.with_artifact(artifact(), kind="preset", name="New", slug="fresh", evictSlug="missing"))
        self.assertEqual(bad["state"], "refused")
        self.assertIn("not installed", bad["error"])
        # Switch to p0 so p0 is live; evicting live p0 must be refused.
        self.assertEqual(self.make().apply(self.request(profile="dante-p0"))["state"], "done")
        live_refused = self.make().apply(self.with_artifact(artifact(), kind="preset", name="New", slug="fresh", evictSlug="p0"))
        self.assertEqual(live_refused["state"], "refused")
        self.assertIn("live profile", live_refused["error"])
        # Rollback: if the new preset fails to start, evicted p1 stays intact and newly staged fresh is cleaned up.
        rolled = self.make(fail_start_for="dante-fresh").apply(
            self.with_artifact(artifact(), kind="preset", name="New", slug="fresh", evictSlug="p1"))
        self.assertEqual(rolled["state"], "rolled-back")
        self.assertTrue((self.env.dsp_dir / "dante-p1.dsp").exists(), "evicted preset survives rollback")
        self.assertFalse((self.env.dsp_dir / "dante-fresh.dsp").exists(), "failed new preset is cleaned up on rollback")
        # Success: fresh starts cleanly, then p1 is removed.
        ok = self.make().apply(self.with_artifact(artifact(), kind="preset", name="New", slug="fresh", evictSlug="p1"))
        self.assertEqual(ok["state"], "done", ok["error"])
        self.assertEqual(ok["evicted"], "dante-p1")
        self.assertTrue((self.env.dsp_dir / "dante-fresh.dsp").exists())
        self.assertFalse((self.env.dsp_dir / "dante-p1.dsp").exists())

    def test_remove_refuses_the_live_preset_and_leaves_other_stacks_files(self):
        self.env.install("room", artifact())
        (self.env.dsp_dir / "user-room.dsp").write_bytes(artifact())     # an AES67 profile's file
        self.assertEqual(self.make().apply(self.request(profile="dante-room"))["state"], "done")
        result = self.make().apply(self.request(kind="remove", slug="room"))
        self.assertEqual(result["state"], "refused")
        self.assertIn("live profile", result["error"])
        self.assertEqual(self.make().apply(self.request(profile="direct"))["state"], "done")
        self.assertEqual(self.make().apply(self.request(kind="remove", slug="room"))["state"], "done")
        self.assertTrue((self.env.dsp_dir / "user-room.dsp").exists())
        self.assertEqual(self.make().apply(self.request(kind="remove", slug="room"))["state"], "refused")

    # ---- live and commit

    def live_setup(self):
        self.assertEqual(self.make().apply(self.with_artifact(artifact(1.0), kind="preset", name="Room", slug="room"))["state"], "done")

    def test_live_update_then_commit(self):
        self.live_setup()
        runner = self.runner
        new = artifact(0.5)
        result = self.make(runner=runner).apply(self.with_artifact(new, kind="live", expectedProfile="dante-room"))
        self.assertEqual(result["state"], "done", result["error"])
        self.assertEqual((self.env.run_dir / "dsp-live.dsp").read_bytes(), new)
        self.assertEqual(result["liveUpdate"]["sha256"], sha(new))
        self.assertEqual(self.env.conf_values()["DSP_SHA256"], sha(artifact(1.0)), "a live push installs nothing")
        self.assertEqual((self.env.dsp_dir / "dante-room.dsp").read_bytes(), artifact(1.0))
        before = len([c for c in runner.calls if c[:2] == ["systemctl", "start"]])
        result = self.make(runner=runner).apply(self.request(kind="commit", expectedProfile="dante-room", expectedLiveSha256=sha(new)))
        self.assertEqual(result["state"], "done", result["error"])
        self.assertEqual(result["committed"], {"sha256": sha(new), "changed": True})
        self.assertEqual((self.env.dsp_dir / "dante-room.dsp").read_bytes(), new)
        self.assertEqual(self.env.conf_values(), {"METERS": "1", "DSP_PRESET": str(self.env.dsp_dir / "dante-room.dsp"),
                                                  "DSP_SHA256": sha(new), "DSP_LIVE": "1"})
        self.assertEqual(len([c for c in runner.calls if c[:2] == ["systemctl", "start"]]), before, "no restart")
        # and the committed pair is one the wrapper starts
        completed = subprocess.run([str(START), "--print"], capture_output=True, text=True,
                                   env={**os.environ, "USB16X16_DANTE_CONF": str(self.env.conf), "USB16X16_DSP_DIR": str(self.env.dsp_dir)})
        self.assertEqual(completed.returncode, 0, completed.stderr)
        again = self.make(runner=runner).apply(self.request(kind="commit"))
        self.assertEqual(again["committed"]["changed"], False)

    def test_live_revert_pushes_the_installed_file(self):
        self.live_setup()
        runner = self.runner
        self.assertEqual(self.make(runner=runner).apply(self.with_artifact(artifact(0.5), kind="live"))["state"], "done")
        result = self.make(runner=runner).apply(self.request(kind="live", revert=True))
        self.assertEqual(result["state"], "done", result["error"])
        self.assertEqual((self.env.run_dir / "dsp-live.dsp").read_bytes(), artifact(1.0))

    def test_live_refusals(self):
        result = self.make().apply(self.with_artifact(artifact(), kind="live"))
        self.assertEqual(result["state"], "refused")
        self.assertIn("nothing to update live", result["error"])
        self.live_setup()
        runner = self.runner
        result = self.make(runner=runner).apply(self.with_artifact(artifact(0.5, inputs=8), kind="live"))
        self.assertEqual(result["state"], "refused")
        self.assertIn("shape differs", result["error"])
        result = self.make(runner=runner).apply(self.with_artifact(artifact(0.5), kind="live", expectedLiveSha256="f" * 64))
        self.assertEqual(result["state"], "refused")
        self.assertIn("the owner reports", result["error"])
        (self.env.dsp_dir / "dante-room.dsp").write_bytes(artifact(0.9))     # changed behind the pin
        result = self.make(runner=runner).apply(self.with_artifact(artifact(0.5), kind="live"))
        self.assertEqual(result["state"], "refused")
        self.assertIn("does not hash to the pin", result["error"])
        self.assertFalse((self.env.run_dir / "dsp-live.dsp").exists())

    def test_live_needs_a_running_unit_and_live_following(self):
        self.live_setup()
        runner = self.runner
        runner.unit = "inactive"
        result = self.make(runner=runner).apply(self.with_artifact(artifact(0.5), kind="live"))
        self.assertIn("nothing is running", result["error"])
        runner.unit = "active"
        self.env.conf.write_text(self.env.conf.read_text().replace("DSP_LIVE=1\n", "DSP_LIVE=0\n"))
        result = self.make(runner=runner).apply(self.with_artifact(artifact(0.5), kind="live"))
        self.assertIn("DSP_LIVE=1", result["error"])

    def test_owner_that_does_not_answer_or_refuses_is_failed(self):
        self.live_setup()
        runner = self.runner
        runner.owner_ignores_live = True
        result = self.make(runner=runner).apply(self.with_artifact(artifact(0.5), kind="live"))
        self.assertEqual(result["state"], "failed")
        self.assertIn("the owner did not report", result["error"])
        runner.owner_ignores_live = False
        runner.owner_refuses_live = True
        result = self.make(runner=runner).apply(self.with_artifact(artifact(0.25), kind="live"))
        self.assertEqual(result["state"], "failed")
        self.assertIn("the owner refused", result["error"])

    def test_commit_with_nothing_applied_is_refused(self):
        self.live_setup()
        result = self.make(runner=self.runner).apply(self.request(kind="commit"))
        self.assertEqual(result["state"], "refused")
        self.assertIn("nothing applied", result["error"])

    # ---- shutdown

    def test_shutdown_stops_the_dante_unit_and_powers_off(self):
        result = self.make().apply(self.request(kind="shutdown"))
        self.assertEqual(result["state"], "done")
        self.assertEqual(self.commands(), ["systemctl stop", "systemctl poweroff"])
        self.assertIn(["systemctl", "stop", "usb16x16-dante.service"], self.runner.calls)

    def test_consume_takes_the_request_file_and_the_artifact(self):
        request = self.with_artifact(artifact(0.5), kind="preset", name="Room", slug="room")
        (self.env.inbox / f"{request['id']}.request").write_text(json.dumps(request))
        result = self.make().consume()
        self.assertEqual(result["state"], "done", result["error"])
        self.assertFalse((self.env.inbox / f"{request['id']}.request").exists())
        self.assertFalse((self.env.inbox / request["artifactFile"]).exists())
        self.assertIsNone(self.make().consume())

    # ---- rates (SAMPLE_RATE_DESIGN.md, step 4d): one artifact per rate, the file for owner.conf's RATE run

    def test_owner_conf_carries_the_rate_and_48k_is_written_as_before(self):
        path = self.env.install("a", artifact())
        self.assertNotIn("RATE", apply_module.render_owner_conf("1", path, sha(artifact())))
        text = apply_module.render_owner_conf("1", self.env.dsp_dir / "dante-a@96000.dsp", "0" * 64, "96000")
        values = apply_module.parse_owner_conf(text)
        self.assertEqual(values["RATE"], "96000")
        self.assertEqual(apply_module.dante_profile_of(values), "dante-a", "the @rate suffix is not part of the profile")
        self.assertEqual(apply_module.running_rate({}), 48000)
        with self.assertRaises(apply_module.Refused):
            apply_module.running_rate({"RATE": "32000"})

    def test_artifacts_are_checked_at_their_own_rate(self):
        self.assertEqual(apply_module.parse_artifact(artifact(rate=96000).decode(), 96000)["rate"], 96000)
        with self.assertRaises(apply_module.Refused) as caught:
            apply_module.parse_artifact(artifact(rate=96000).decode())
        self.assertIn("compiled for rate 96000, expected 48000", str(caught.exception))
        # the delay ceiling is 10 ms at the artifact's rate
        long_delay = artifact(rate=96000).replace(b"\n0 0 1 0\n", b"\n0 960 1 0\n", 1)
        self.assertEqual(apply_module.parse_artifact(long_delay.decode(), 96000)["maxDelay"], 960)

    def test_a_preset_with_every_rate_installs_each_beside_the_48k_file(self):
        rates = {rate: artifact(0.5, rate=rate) for rate in (44100, 88200, 96000, 176400, 192000)}
        request = self.with_rates(self.with_artifact(artifact(0.5), kind="preset", name="Room", slug="room",
                                                     expectedProfile="direct"), rates)
        result = self.make().apply(request)
        self.assertEqual(result["state"], "done", result["error"])
        self.assertEqual((self.env.dsp_dir / "dante-room.dsp").read_bytes(), artifact(0.5))
        for rate, data in rates.items():
            self.assertEqual((self.env.dsp_dir / f"dante-room@{rate}.dsp").read_bytes(), data)
        self.assertEqual(self.env.conf_values()["DSP_PRESET"], str(self.env.dsp_dir / "dante-room.dsp"), "48 kHz runs the 48 kHz file")
        self.assertNotIn("RATE", self.env.conf_values())
        checks = self.load_checks()
        self.assertEqual(len(checks), 6, "every rate is load-checked")
        self.assertNotIn("--rate", checks[0], "the 48 kHz check is the command line the installed runner knows")
        self.assertEqual(sorted(int(c[c.index("--rate") + 1]) for c in checks[1:]), sorted(rates))
        self.assertEqual(result["request"]["rates"], ["176400", "192000", "44100", "88200", "96000"])
        self.assertEqual(self.make().table()["dante-room"]["rates"], [44100, 48000, 88200, 96000, 176400, 192000])
        # A later version without 44.1 removes the old 44.1 file rather than keep other coefficients.
        request = self.with_rates(self.with_artifact(artifact(0.25), kind="preset", name="Room", slug="room",
                                                     expectedProfile="dante-room"), {96000: artifact(0.25, rate=96000)})
        self.assertEqual(self.make().apply(request)["state"], "done")
        self.assertFalse((self.env.dsp_dir / "dante-room@44100.dsp").exists())
        self.assertEqual((self.env.dsp_dir / "dante-room@96000.dsp").read_bytes(), artifact(0.25, rate=96000))
        # Removing the preset removes every rate.
        self.assertEqual(self.make().apply(self.request(profile="direct", expectedProfile="dante-room"))["state"], "done")
        self.assertEqual(self.make().apply(self.request(kind="remove", slug="room"))["state"], "done")
        self.assertEqual(list(self.env.dsp_dir.iterdir()), [])

    def test_rate_artifact_refusals_install_nothing(self):
        cases = [
            ({96000: artifact(rate=48000)}, "compiled for rate 48000, expected 96000"),
            ({48000: artifact()}, "not a rate this request can carry"),
            ({32000: artifact()}, "not a rate this request can carry"),
        ]
        for rates, expected in cases:
            result = self.make().apply(self.with_rates(self.with_artifact(artifact(), kind="preset", name="Room", slug="room"), rates))
            self.assertEqual(result["state"], "refused", rates)
            self.assertIn(expected, result["error"])
        request = self.with_rates(self.with_artifact(artifact(), kind="preset", name="Room", slug="room"), {96000: artifact(rate=96000)})
        request["rateArtifacts"]["96000"]["sha256"] = "0" * 64
        self.assertIn("does not hash", self.make().apply(request)["error"])
        request = self.with_rates(self.with_artifact(artifact(), kind="preset", name="Room", slug="room"), {96000: artifact(rate=96000)})
        request["rateArtifacts"]["96000"]["file"] = f"{request['id']}-44100.dsp"
        self.assertIn("must be <request id>-96000.dsp", self.make().apply(request)["error"])
        self.assertEqual(list(self.env.dsp_dir.iterdir()), [])
        self.assertEqual(self.commands(), [])

    def test_at_a_running_rate_the_switch_runs_that_rates_file(self):
        self.env.conf.write_text("METERS=1\nRATE=96000\n")
        self.env.install("room", artifact())
        at96 = self.env.dsp_dir / "dante-room@96000.dsp"
        at96.write_bytes(artifact(rate=96000))
        result = self.make().apply(self.request(profile="dante-room", expectedProfile="direct"))
        self.assertEqual(result["state"], "done", result["error"])
        self.assertEqual(self.env.conf_values(), {"METERS": "1", "RATE": "96000", "DSP_PRESET": str(at96),
                                                  "DSP_SHA256": sha(artifact(rate=96000)), "DSP_LIVE": "1"})
        self.assertEqual(self.env.live(), "dante-room")
        # A preset with no file for the running rate is refused, never run on 48 kHz coefficients.
        self.env.install("hall", artifact())
        result = self.make().apply(self.request(profile="dante-hall", expectedProfile="dante-room"))
        self.assertEqual(result["state"], "refused")
        self.assertIn("no artifact for 96000 Hz", result["error"])
        # And a new preset must carry the running rate.
        result = self.make().apply(self.with_artifact(artifact(), kind="preset", name="Club", slug="club"))
        self.assertIn("runs at 96000 Hz and the request carries no artifact for it", result["error"])

    def test_commit_rewrites_the_rates_it_carries_and_removes_the_stale_ones(self):
        request = self.with_rates(self.with_artifact(artifact(1.0), kind="preset", name="Room", slug="room"),
                                  {44100: artifact(1.0, rate=44100), 96000: artifact(1.0, rate=96000)})
        self.assertEqual(self.make().apply(request)["state"], "done")
        runner = self.runner
        new = artifact(0.5)
        self.assertEqual(self.make(runner=runner).apply(self.with_artifact(new, kind="live", expectedProfile="dante-room"))["state"], "done")
        commit = self.with_rates(self.request(kind="commit", expectedProfile="dante-room", expectedLiveSha256=sha(new)),
                                 {96000: artifact(0.5, rate=96000)})
        result = self.make(runner=runner).apply(commit)
        self.assertEqual(result["state"], "done", result["error"])
        self.assertEqual(result["committed"], {"sha256": sha(new), "changed": True})
        self.assertEqual(result["rates"], [48000, 96000])
        self.assertEqual((self.env.dsp_dir / "dante-room.dsp").read_bytes(), new)
        self.assertEqual((self.env.dsp_dir / "dante-room@96000.dsp").read_bytes(), artifact(0.5, rate=96000))
        self.assertFalse((self.env.dsp_dir / "dante-room@44100.dsp").exists(), "44.1 held the coefficients from before the edit")

    def test_consume_takes_the_rate_artifacts_too(self):
        request = self.with_rates(self.with_artifact(artifact(0.5), kind="preset", name="Room", slug="room"),
                                  {96000: artifact(0.5, rate=96000)})
        (self.env.inbox / f"{request['id']}.request").write_text(json.dumps(request))
        self.assertEqual(self.make().consume()["state"], "done")
        self.assertEqual(list(self.env.inbox.iterdir()), [])


    # ---- the arbiter (SAMPLE_RATE_DESIGN.md, step 4)

    def rate(self, rate, source="usb", **fields):
        return self.request(kind="rate", rate=rate, source=source, **fields)

    def test_the_inferno_config_and_the_request_line_parse(self):
        text = self.env.inferno.read_text()
        self.assertEqual(apply_module.inferno_rates(text), (48000, [48000]))
        moved = apply_module.with_inferno_rate(text, 96000)
        self.assertEqual(apply_module.inferno_rates(moved), (96000, [48000]))
        self.assertEqual(moved.replace("96000", "48000", 1), text, "only SAMPLE_RATE changes")
        self.assertEqual(apply_module.inferno_rates('SAMPLE_RATE "44100"\n'), (44100, [44100]), "no list: the current rate only")
        self.assertEqual(apply_module.parse_rate_request("rate=96000 source=dante from=169.254.26.52 at=1760700000\n"),
                         {"rate": 96000, "source": "dante", "from": "169.254.26.52", "at": 1760700000.0})
        for bad in ("rate=32000 source=usb", "rate=96000 source=elsewhere", "nonsense"):
            with self.assertRaises(apply_module.Refused):
                apply_module.parse_rate_request(bad)

    def test_a_request_for_the_running_rate_restarts_nothing(self):
        before = (self.env.conf.read_text(), self.env.inferno.read_text())
        result = self.make().apply_rate(self.rate(48000, source="dante"))
        self.assertEqual(result["state"], "done", result["error"])
        self.assertIn("nothing restarted", result["steps"][-1]["detail"])
        self.assertEqual(self.commands(), [])
        self.assertEqual((self.env.conf.read_text(), self.env.inferno.read_text()), before)

    def test_a_rate_that_is_not_offered_is_refused(self):
        before = (self.env.conf.read_text(), self.env.inferno.read_text())
        result = self.make(host=(96000, 96000)).apply_rate(self.rate(96000))
        self.assertEqual(result["state"], "refused")
        self.assertIn("96000 Hz is not an offered rate (offered: 48000)", result["error"])
        self.assertEqual(self.commands(), [])
        self.assertEqual((self.env.conf.read_text(), self.env.inferno.read_text()), before)

    def test_an_offered_rate_moves_both_files_and_restarts_once(self):
        self.env.set_inferno(48000, "48000,96000")
        result = self.make(host=(96000, 96000)).apply_rate(self.rate(96000))
        self.assertEqual(result["state"], "done", result["error"])
        self.assertEqual(self.env.conf_values(), {"METERS": "1", "RATE": "96000"})
        self.assertEqual(self.env.inferno_rate(), 96000)
        self.assertEqual(self.commands(), ["systemctl stop", "systemctl start"])
        self.assertEqual(result["rate"], {"from": 48000, "to": 96000, "source": "usb"})
        # The second signal of the same change on the Mac (Inferno's set) finds it done.
        again = self.make(host=(96000, 96000)).apply_rate(self.rate(96000, source="dante"))
        self.assertEqual(again["state"], "done")
        self.assertEqual(self.commands(), [], "one change, one restart")
        # And back to 48 kHz, once the change is older than the tug-of-war window,
        # writes owner.conf as it was before rates.
        history = self.env.state / "rate-history.json"
        history.write_text(json.dumps({**json.loads(history.read_text()), "at": time.time() - apply_module.RATE_REVERSAL_S - 1}))
        back = self.make(host=(48000, 48000)).apply_rate(self.rate(48000))
        self.assertEqual(back["state"], "done", back["error"])
        self.assertEqual(self.env.conf_values(), {"METERS": "1"})
        self.assertEqual(self.env.inferno_rate(), 48000)

    def test_a_dante_set_overrides_the_mac_and_waits_for_it_to_follow(self):
        # The Mac's half of the same change arriving within the window is waited
        # for (Dante Switcher sets the Mac beside the Dante devices): nothing overridden.
        self.env.set_inferno(48000, "48000,96000")
        result = self.make(host=(48000, 48000), host_after=(2, (96000, 96000))).apply_rate(self.rate(96000, source="dante"))
        self.assertEqual(result["state"], "done", result["error"])
        history = self.env.state / "rate-history.json"
        self.assertNotIn("overrode", json.loads(history.read_text()))
        # A Mac that stays at another rate no longer blocks a Dante-side set
        # (operator, 2026-10-28: the Mac follows Dante); its rate is recorded.
        self.env.set_inferno(48000, "48000,96000")
        self.env.conf.write_text("METERS=1\n")
        result = self.make(host=(48000, 48000)).apply_rate(self.rate(96000, source="dante"))
        self.assertEqual(result["state"], "done", result["error"])
        self.assertEqual(self.env.inferno_rate(), 96000)
        self.assertEqual(json.loads(history.read_text())["overrode"], 48000)
        # The owner asking for the Mac's old rate is refused while the Mac has not
        # followed, also once the reversal window is over.
        history.write_text(json.dumps({**json.loads(history.read_text()), "at": time.time() - apply_module.RATE_REVERSAL_S - 1}))
        result = self.make(host=(48000, 48000)).apply_rate(self.rate(48000))
        self.assertEqual(result["state"], "refused")
        self.assertIn("the Mac has not followed yet", result["error"])
        self.assertEqual(self.commands(), [])
        self.assertEqual(self.env.inferno_rate(), 96000)
        # Once the owner has joined the Mac at 96 kHz, the Mac going to 48 is a new choice.
        applier = self.make(host=(48000, 48000))
        self.runner.log.append("USBOPEN device=hw:CARD=UAC2Gadget,DEV=0 capture period=48 buffer=480 playback period=48 "
                               "buffer=480 rate=96000 host_rate=match host_capture=96000 host_playback=96000")
        result = applier.apply_rate(self.rate(48000))
        self.assertEqual(result["state"], "done", result["error"])
        self.assertEqual(self.env.inferno_rate(), 48000)
        self.assertNotIn("overrode", json.loads(history.read_text()))

    def test_a_dante_set_asks_the_mac_to_follow_after_the_move(self):
        self.env.set_inferno(48000, "48000,96000")
        runner = FakeRunner(self.env, host=(48000, 48000), rate_request=True)
        result = self.make(runner=runner).apply_rate(self.rate(96000, source="dante"))
        self.assertEqual(result["state"], "done", result["error"])
        writes = [c for c in runner.calls if c[:1] == ["amixer"] and c[3] == "cset"]
        self.assertEqual(writes, [["amixer", "-c", "UAC2Gadget", "cset", "iface=PCM,name=Device Rate Request", "96000"]])
        # written after the restart, so the USB half never opens before Dante runs at the rate
        self.assertGreater(runner.calls.index(writes[0]), max(i for i, c in enumerate(runner.calls) if c[:2] == ["systemctl", "start"]))
        follow = [s for s in result["steps"] if s["name"] == "host-follow"]
        self.assertEqual([(s["ok"], s["detail"]) for s in follow], [(True, "asked the Mac to follow to 96000 Hz (gadget clock interrupt)")])
        self.assertEqual(runner.host, (96000, 96000))
        # as soon as the owner runs at the rate: after verifying, before the settle
        names = [s["name"] for s in result["steps"]]
        self.assertEqual(names[names.index("verifying"):], ["verifying", "host-follow", "settling"])
        # The overrode guard stays as the fallback; it lifts when the owner joins the Mac.
        self.assertEqual(json.loads((self.env.state / "rate-history.json").read_text())["overrode"], 48000)

    def test_a_move_that_fails_its_settle_sends_the_mac_back(self):
        self.env.set_inferno(48000, "48000,96000")
        before = (self.env.conf.read_text(), self.env.inferno.read_text())

        class FailsFirstSettle(FakeRunner):
            starts = 0
            def run(self, argv, timeout=60.0, env=None):
                if argv[:2] == ["systemctl", "start"]:
                    self.starts += 1
                return super().run(argv, timeout, env)
            def sleep(self, seconds):
                super().sleep(seconds)
                if self.starts == 1 and self.unit == "active" and self.ticks == 3:
                    self.log.append("NETERROR count=1 last=-32 (Broken pipe) t=3.000")

        runner = FailsFirstSettle(self.env, host=(48000, 48000), rate_request=True)
        result = self.make(runner=runner).apply_rate(self.rate(96000, source="dante"))
        self.assertEqual(result["state"], "rolled-back", result["error"])
        self.assertEqual((self.env.conf.read_text(), self.env.inferno.read_text()), before)
        writes = [c[-1] for c in runner.calls if c[:1] == ["amixer"] and c[3] == "cset"]
        self.assertEqual(writes, ["96000", "48000"])
        self.assertEqual(runner.host, (48000, 48000))
        names = [s["name"] for s in result["steps"]]
        back = names.index("rolling-back")
        self.assertEqual(names[back:], ["rolling-back", "stopping", "switching", "starting", "verifying", "host-follow",
                                        "settling"])
        # A Mac that was never told is not told on a rollback either.
        runner = FailsFirstSettle(self.env, host=(48000, 48000))
        result = self.make(runner=runner).apply_rate(self.rate(96000, source="dante"))
        self.assertEqual(result["state"], "rolled-back", result["error"])
        self.assertEqual(len([s for s in result["steps"] if s["name"] == "host-follow"]), 1)

    def test_without_the_control_a_dante_set_still_stands(self):
        self.env.set_inferno(48000, "48000,96000")
        result = self.make(host=(48000, 48000)).apply_rate(self.rate(96000, source="dante"))
        self.assertEqual(result["state"], "done", result["error"])
        follow = [s for s in result["steps"] if s["name"] == "host-follow"]
        self.assertEqual(len(follow), 1)
        self.assertFalse(follow[0]["ok"])
        self.assertIn("could not ask the Mac to follow", follow[0]["detail"])
        self.assertEqual(self.env.inferno_rate(), 96000)

    def test_no_follow_request_when_the_mac_chose_or_already_agrees(self):
        self.env.set_inferno(48000, "48000,96000")
        runner = FakeRunner(self.env, host=(96000, 96000), rate_request=True)
        self.assertEqual(self.make(runner=runner).apply_rate(self.rate(96000))["state"], "done")
        self.env.set_inferno(48000, "48000,96000")
        self.env.conf.write_text("METERS=1\n")
        (self.env.state / "rate-history.json").unlink()
        self.assertEqual(self.make(runner=runner).apply_rate(self.rate(96000, source="dante"))["state"], "done")
        self.assertEqual([c for c in runner.calls if c[:1] == ["amixer"] and c[3] == "cset"], [])

    def test_a_mac_request_the_mac_no_longer_agrees_with_is_refused(self):
        self.env.set_inferno(48000, "48000,96000")
        result = self.make(host=(44100, 44100)).apply_rate(self.rate(96000))
        self.assertEqual(result["state"], "refused")
        self.assertIn("the Mac's USB 16x16 is at 44100 Hz, not the 96000 Hz asked for", result["error"])
        self.assertEqual(self.commands(), [])

    def test_a_host_with_no_known_rate_overrides_nothing(self):
        # Interface down on the stock module, or after a disconnect on the
        # rate-report module (0), and unreadable controls, record nothing.
        self.env.set_inferno(96000, "48000,96000,44100")
        self.env.conf.write_text("METERS=1\nRATE=96000\n")
        self.assertEqual(self.make(host=(0, 0)).apply_rate(self.rate(44100, source="dante"))["state"], "done")
        self.assertNotIn("overrode", json.loads((self.env.state / "rate-history.json").read_text()))

    def test_a_preset_without_an_artifact_for_the_rate_is_refused(self):
        self.env.set_inferno(48000, "48000,96000")
        self.env.install("room", artifact())
        self.assertEqual(self.make().apply(self.request(profile="dante-room"))["state"], "done")
        result = self.make(host=(96000, 96000)).apply_rate(self.rate(96000))
        self.assertEqual(result["state"], "refused")
        self.assertIn("no artifact for 96000 Hz", result["error"])
        self.assertEqual(self.env.inferno_rate(), 48000)
        at96 = self.env.dsp_dir / "dante-room@96000.dsp"
        at96.write_bytes(artifact(rate=96000))
        result = self.make(host=(96000, 96000)).apply_rate(self.rate(96000))
        self.assertEqual(result["state"], "done", result["error"])
        self.assertEqual(self.env.conf_values()["DSP_PRESET"], str(at96))
        self.assertEqual(self.env.conf_values()["DSP_SHA256"], sha(artifact(rate=96000)))

    def test_an_owner_that_does_not_come_up_at_the_rate_rolls_both_files_back(self):
        self.env.set_inferno(48000, "48000,96000")
        before = (self.env.conf.read_text(), self.env.inferno.read_text())
        result = self.make(host=(96000, 96000), old_owner=True).apply_rate(self.rate(96000))
        self.assertEqual(result["state"], "rolled-back", result["error"])
        self.assertEqual((self.env.conf.read_text(), self.env.inferno.read_text()), before)
        self.assertEqual(self.commands(), ["systemctl stop", "systemctl start", "systemctl stop", "systemctl start"])
        # An owner that starts at another rate than asked is caught too.
        class Liar(FakeRunner):
            def run(self, argv, timeout=60.0, env=None):
                code, out = super().run(argv, timeout, env)
                if argv[:2] == ["systemctl", "start"]:
                    self.log = [line.replace("rate=96000", "rate=48000") for line in self.log]
                return code, out
        result = self.make(runner=Liar(self.env, host=(96000, 96000))).apply_rate(self.rate(96000))
        self.assertEqual(result["state"], "rolled-back")
        self.assertIn("started at 48000 Hz, not 96000", result["error"])

    def test_a_change_straight_back_is_a_tug_of_war(self):
        self.env.set_inferno(48000, "48000,96000")
        self.assertEqual(self.make(host=(96000, 96000)).apply_rate(self.rate(96000))["state"], "done")
        result = self.make(host=(48000, 48000)).apply_rate(self.rate(48000))
        self.assertEqual(result["state"], "refused")
        self.assertIn("tug-of-war", result["error"])
        self.assertEqual(self.env.inferno_rate(), 96000)

    def test_mismatched_configuration_is_refused(self):
        self.env.set_inferno(96000, "48000,96000")
        result = self.make().apply_rate(self.rate(96000))
        self.assertEqual(result["state"], "refused")
        self.assertIn("owner.conf runs at 48000 Hz but", result["error"])

    def test_the_request_file_is_consumed(self):
        self.env.set_inferno(48000, "48000,96000")
        self.env.rate_request.write_text(f"rate=96000 source=usb at={int(time.time())}\n")
        result = self.make(host=(96000, 96000)).consume_rate_request()
        self.assertEqual(result["state"], "done", result["error"])
        self.assertFalse(self.env.rate_request.exists())
        self.assertEqual(result["request"]["source"], "usb")
        self.assertIsNone(self.make().consume_rate_request(), "nothing pending")
        self.env.rate_request.write_text("rate=12345 source=usb\n")
        self.assertEqual(self.make().consume_rate_request()["state"], "refused")


    # ---- the inbox, the state directory and the rate-request file (1.9.0)

    def test_kind_rate_from_the_inbox_is_refused(self):
        self.env.set_inferno(48000, "48000,96000")
        request = self.rate(96000, source="usb")
        (self.env.inbox / f"{request['id']}.request").write_text(json.dumps(request))
        result = self.make(host=(96000, 96000)).consume()
        self.assertEqual(result["state"], "refused")
        self.assertIn("only from the rate-request trigger", result["error"])
        self.assertEqual(self.commands(), [])
        self.assertEqual(self.env.inferno_rate(), 48000)
        # and apply() without the trigger refuses it the same way
        result = self.make(host=(96000, 96000)).apply(self.rate(96000))
        self.assertIn("only from the rate-request trigger", result["error"])

    def test_kind_rate_from_the_page_through_the_inbox_moves_and_asks_the_mac(self):
        # The operator's switcher (web 1.23.0): source "page" is the one inbox rate
        # request taken. Nothing waits for the Mac; it is read once and asked to follow.
        self.env.set_inferno(48000, "44100,48000,88200,96000")
        runner = FakeRunner(self.env, host=(48000, 48000), rate_request=True)
        request = self.rate(96000, source="page", requestedBy="page operator")
        (self.env.inbox / f"{request['id']}.request").write_text(json.dumps(request))
        result = self.make(runner=runner).consume()
        self.assertEqual(result["state"], "done", result["error"])
        self.assertEqual(result["rate"], {"from": 48000, "to": 96000, "source": "page"})
        self.assertEqual(self.env.inferno_rate(), 96000)
        self.assertEqual(self.env.conf_values(), {"METERS": "1", "RATE": "96000"})
        self.assertEqual(self.commands(), ["systemctl stop", "systemctl start"])
        writes = [c[-1] for c in runner.calls if c[:1] == ["amixer"] and c[3] == "cset"]
        self.assertEqual(writes, ["96000"])
        self.assertEqual(runner.host, (96000, 96000))
        reads = [c for c in runner.calls if c[:1] == ["amixer"] and c[3] == "cget"]
        self.assertEqual(len(reads), 2, "the Mac's two rates read once, no wait")
        history = json.loads((self.env.state / "rate-history.json").read_text())
        self.assertEqual((history["source"], history["overrode"]), ("page", 48000))
        self.assertEqual(list(self.env.inbox.iterdir()), [])

    def test_a_page_rate_does_not_wait_for_the_mac(self):
        self.env.set_inferno(48000, "48000,96000")
        runner = FakeRunner(self.env, host=(44100, 44100))
        result = self.make(runner=runner).apply(self.rate(96000, source="page"))
        self.assertEqual(result["state"], "done", result["error"])
        # The Mac at another rate is read once (two controls), never polled.
        stop_at = next(i for i, c in enumerate(runner.calls) if c[:2] == ["systemctl", "stop"])
        self.assertEqual(len([c for c in runner.calls[:stop_at] if c[:1] == ["amixer"] and c[3] == "cget"]), 2)
        self.assertEqual(json.loads((self.env.state / "rate-history.json").read_text())["overrode"], 44100)
        # Unreadable or idle host: nothing overridden.
        self.env.set_inferno(96000, "48000,96000")
        self.env.conf.write_text("METERS=1\nRATE=96000\n")
        (self.env.state / "rate-history.json").unlink()
        result = self.make(host=None).apply(self.rate(48000, source="page"))
        self.assertEqual(result["state"], "done", result["error"])
        self.assertNotIn("overrode", json.loads((self.env.state / "rate-history.json").read_text()))

    def test_a_page_rate_keeps_the_guards(self):
        # offered rates, the running rate, and the tug-of-war window all still apply
        self.env.set_inferno(48000, "48000,96000")
        result = self.make().apply(self.rate(88200, source="page"))
        self.assertEqual(result["state"], "refused")
        self.assertIn("not an offered rate", result["error"])
        result = self.make().apply(self.rate(48000, source="page"))
        self.assertEqual(result["state"], "done")
        self.assertIn("nothing restarted", result["steps"][-1]["detail"])
        self.assertEqual(self.commands(), [])
        self.assertEqual(self.make(host=(96000, 96000)).apply(self.rate(96000, source="page"))["state"], "done")
        back = self.make(host=(96000, 96000)).apply(self.rate(48000, source="page"))
        self.assertEqual(back["state"], "refused")
        self.assertIn("tug-of-war", back["error"])
        self.assertEqual(self.env.inferno_rate(), 96000)

    def test_a_page_rate_that_fails_rolls_back_and_sends_the_mac_back(self):
        self.env.set_inferno(48000, "48000,96000")
        before = (self.env.conf.read_text(), self.env.inferno.read_text())
        class NoNetstartOnce(FakeRunner):
            starts = 0
            def run(self, argv, timeout=60.0, env=None):
                if argv[:2] == ["systemctl", "start"]:
                    self.starts += 1
                return super().run(argv, timeout, env)
            def sleep(self, seconds):
                super().sleep(seconds)
                if self.starts == 1 and self.unit == "active" and self.ticks == 3:
                    self.log.append("NETERROR count=1 last=-32 (Broken pipe) t=3.000")

        runner = NoNetstartOnce(self.env, host=(48000, 48000), rate_request=True)
        result = self.make(runner=runner).apply(self.rate(96000, source="page"))
        self.assertEqual(result["state"], "rolled-back", result["error"])
        self.assertEqual((self.env.conf.read_text(), self.env.inferno.read_text()), before)
        writes = [c[-1] for c in runner.calls if c[:1] == ["amixer"] and c[3] == "cset"]
        self.assertEqual(writes, ["96000", "48000"], "the Mac asked to follow, then sent back")

    def test_inbox_rate_with_another_source_or_a_trigger_naming_page_is_refused(self):
        self.env.set_inferno(48000, "48000,96000")
        for source in ("dante", "usb", None, "elsewhere"):
            fields = {} if source is None else {"source": source}
            result = self.make(host=(96000, 96000)).apply(self.request(kind="rate", rate=96000, **fields))
            self.assertEqual(result["state"], "refused", source)
            self.assertIn("only from the rate-request trigger", result["error"])
        result = self.make(host=(96000, 96000)).apply_rate(self.rate(96000, source="page"))
        self.assertEqual(result["state"], "refused")
        self.assertIn("only from the inbox", result["error"])
        self.env.rate_request.write_text("rate=96000 source=page\n")
        self.assertEqual(self.make().consume_rate_request()["state"], "refused")
        self.assertEqual(self.commands(), [])
        self.assertEqual(self.env.inferno_rate(), 48000)

    def test_a_malformed_rate_history_is_empty(self):
        self.env.set_inferno(48000, "48000,96000")
        history = self.env.state / "rate-history.json"
        for text in ("{not json", "[1, 2]", '{"from": 96000, "at": "yesterday"}', '{"overrode": [48000]}'):
            with self.subTest(text=text):
                self.env.conf.write_text("METERS=1\n")
                self.env.set_inferno(48000, "48000,96000")
                self.env.state.mkdir(exist_ok=True)
                history.write_text(text)
                with contextlib.redirect_stderr(io.StringIO()) as err:
                    result = self.make(host=(96000, 96000)).apply_rate(self.rate(96000))
                self.assertEqual(result["state"], "done", result["error"])
                self.assertIn("malformed; treated as empty", err.getvalue())
                self.assertEqual(json.loads(history.read_text())["to"], 96000, "rewritten whole")

    def test_the_rate_request_file_is_read_as_untrusted(self):
        target = self.env.root / "elsewhere"
        target.write_text(f"rate=96000 source=usb at={int(time.time())}\n")
        self.env.set_inferno(48000, "48000,96000")
        os.symlink(target, self.env.rate_request)
        result = self.make(host=(96000, 96000)).consume_rate_request()
        self.assertEqual(result["state"], "refused")
        self.assertIn("cannot be opened as a plain file", result["error"])
        self.assertFalse(os.path.lexists(self.env.rate_request))
        self.assertTrue(target.exists())
        self.assertEqual(self.commands(), [])
        if hasattr(os, "mkfifo"):
            os.mkfifo(self.env.rate_request)
            result = self.make().consume_rate_request()    # would hang without O_NONBLOCK
            self.assertIn("not a regular file", result["error"])
        self.env.rate_request.write_text("rate=96000 source=usb " + "x" * 5000)
        result = self.make().consume_rate_request()
        self.assertIn("larger than 4096 bytes", result["error"])
        self.assertEqual(self.env.inferno_rate(), 48000)

    def test_the_live_push_creates_an_unpredictable_temporary(self):
        self.live_setup()
        runner = self.runner
        names = []
        real_open = os.open
        def spy(path, flags, *args, **kw):
            if Path(path).parent == self.env.run_dir and Path(path).name.startswith(".dsp-live.dsp."):
                names.append(Path(path).name)
                self.assertTrue(flags & os.O_EXCL and flags & os.O_NOFOLLOW and flags & os.O_CREAT)
            return real_open(path, flags, *args, **kw)
        apply_module.os.open = spy
        try:
            result = self.make(runner=runner).apply(self.with_artifact(artifact(0.5), kind="live"))
        finally:
            apply_module.os.open = real_open
        self.assertEqual(result["state"], "done", result["error"])
        self.assertEqual(len(names), 1)
        self.assertNotIn(result["id"], names[0], "not derived from the request id")
        self.assertEqual(sorted(p.name for p in self.env.run_dir.iterdir()), ["dsp-live.dsp", "dsp-live.status"])
        self.assertEqual(self.env.run_dir.joinpath("dsp-live.dsp").stat().st_mode & 0o777, 0o644)

    def test_the_envelope_is_checked_before_a_remove(self):
        self.env.install("room", artifact())
        result = self.make().apply(self.request(kind="remove", slug="room", requestedAt=time.time() - 600))
        self.assertEqual(result["state"], "refused")
        self.assertIn("old", result["error"])
        self.assertTrue((self.env.dsp_dir / "dante-room.dsp").exists())

    def test_drain_takes_one_restart_a_run_and_writes_nothing_into_the_inbox(self):
        self.env.install("room", artifact())
        first = self.request(profile="dante-room", expectedProfile="direct")
        second = self.request(profile="direct", expectedProfile="dante-room")
        for body, age in ((first, 20), (second, 10)):
            path = self.env.inbox / f"{body['id']}.request"
            path.write_text(json.dumps(body))
            os.utime(path, (time.time() - age, time.time() - age))
        results = self.make().drain()
        self.assertEqual([(r["id"], r["state"]) for r in results], [(first["id"], "done")])
        self.assertEqual(self.env.live(), "dante-room")
        results = self.make().drain()
        self.assertEqual([(r["id"], r["state"]) for r in results], [(second["id"], "done")])
        self.assertEqual(self.env.live(), "direct")
        self.assertEqual(list(self.env.inbox.iterdir()), [])


def login_hash(iterations=210000):
    """PasswordFile.hash_password's form (16-byte salt, 32-byte digest); the
    digest need not be a real one for the applier, which never verifies it."""
    b64 = lambda data: base64.b64encode(data).decode()
    return f"pbkdf2_sha256${iterations}${b64(os.urandom(16))}${b64(os.urandom(32))}"


class SystemRunner(FakeRunner):
    """The Dante model plus the clock unit, reboot, and what a bundle asks."""

    def __init__(self, env, partof=True, clock_fails=False, clock_restart_fails=False, reboot_fails=False,
                 journal_lines=3, **options):
        super().__init__(env, **options)
        self.partof = partof                  # the installed endpoint unit is PartOf= the clock's
        self.clock_fails = clock_fails
        self.clock_restart_fails = clock_restart_fails
        self.reboot_fails = reboot_fails
        self.journal_lines = journal_lines
        self.clock_unit = "active"
        self.endpoint_pending = 0
        self.receipt_at_reboot = None

    def sleep(self, seconds):
        super().sleep(seconds)
        if self.clock_unit == "activating":
            self.clock_unit = "failed" if self.clock_fails else "active"
        if self.endpoint_pending:
            self.endpoint_pending -= 1
            if not self.endpoint_pending:
                self.unit = "active"

    def run(self, argv, timeout=60.0, env=None):
        if argv[:3] == ["systemctl", "show", "-p"] and argv[-1] == apply_module.STATIME_UNIT:
            self.calls.append(argv)
            return 0, self.clock_unit
        if argv[:2] == ["systemctl", "restart"]:
            self.calls.append(argv)
            assert argv[2] == apply_module.STATIME_UNIT, argv
            if self.clock_restart_fails:
                return 1, "Job for usb16x16-statime.service failed"
            self.clock_unit = "activating"
            if self.partof:
                # systemd stops the endpoint, restarts the clock, then starts the
                # endpoint again (a new invocation) once the clock is up.
                self.invocation += 1
                self.ticks = 0
                self.log = self.env.start_lines(self.env.live(), netstart=self.never_netstart_for != self.env.live())
                self.unit = "activating"
                self.endpoint_pending = 2
            return 0, ""
        if argv[:2] == ["systemctl", "is-active"]:
            self.calls.append(argv)
            return 0, "\n".join(["active"] * max(1, len(argv) - 2))
        if argv[0] == "journalctl" and "-n" in argv:
            self.calls.append(argv)
            return 0, "\n".join(f"2026-11-17T00:00:{i:02d}+0000 pi {argv[2]}[1]: line {i}" for i in range(self.journal_lines))
        if os.path.basename(argv[0]) == "modinfo":
            self.calls.append(argv)
            return 1, "modinfo: ERROR: Module usb_f_uac2 not found."
        if argv[:2] == ["systemctl", "reboot"]:
            self.calls.append(argv)
            receipts = list((self.env.state / "receipts").glob("*.json"))
            self.receipt_at_reboot = json.loads(receipts[0].read_text()) if receipts else None
            return (1, "Failed to reboot: Access denied") if self.reboot_fails else (0, "")
        return super().run(argv, timeout, env)


class DanteSystemTest(unittest.TestCase):
    """The System actions (1.10.0) on the Dante stack."""

    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.env = Env(self.directory.name)
        root = Path(self.directory.name)
        self.login = root / "etc-usb-aoip" / "web-auth"
        self.login.parent.mkdir()
        self.login_text = ("# usb16x16-web credentials. Generated; do not edit by hand.\n"
                           f"alice:{login_hash()}\nbryan:{login_hash()}\ncarol:{login_hash()}\n").encode()
        self.login.write_bytes(self.login_text)
        os.chmod(self.login, 0o640)
        names = ("DSP_DIR", "OFFLINE_RUNNER", "DANTE_INFERNO_CONF", "DANTE_RATE_REQUEST", "WEB_BINARY", "APPLY_BINARY",
                 "DANTE_TRANSPORT_CONF", "DANTE_STARTCHECK_CONF", "DANTE_STARTCHECK_STATUS", "DANTE_PLUGIN",
                 "DANTE_STATIME", "DANTE_STATIME_CONF", "DANTE_OWNER", "BUNDLE_MAX_BYTES", "read_bounded", "hash_bounded")
        self.saved = {name: getattr(apply_module, name) for name in names}
        (root / "offline").write_text("")
        (root / "web").write_text('#!/usr/bin/env python3\n"""doc"""\nVERSION = "1.8.0"\nVERSION = "9.9.9"\n')
        (root / "apply").write_bytes(b"applier")
        (root / "transport.conf").write_text("PRIME_DROP=28\n")
        (root / "startcheck.conf").write_text("USB16X16_STARTCHECK_MAX=4\n")
        (root / "startcheck-status").write_text("2026-11-17T00:00:00Z ok flows=2 rate=48000\nsecond line\n")
        self.statime_conf = root / "statime.toml"
        self.statime_conf.write_text('loglevel = "warn"\n[[port]]\ninterface = "eth0"\nhardware-clock = "none"\nprotocol-version = "PTPv1"\n')
        apply_module.DSP_DIR = self.env.dsp_dir
        apply_module.OFFLINE_RUNNER = str(root / "offline")
        apply_module.DANTE_INFERNO_CONF = self.env.inferno
        apply_module.DANTE_RATE_REQUEST = self.env.rate_request
        apply_module.WEB_BINARY = root / "web"
        apply_module.APPLY_BINARY = root / "apply"
        apply_module.DANTE_TRANSPORT_CONF = root / "transport.conf"
        apply_module.DANTE_STARTCHECK_CONF = root / "startcheck.conf"
        apply_module.DANTE_STARTCHECK_STATUS = root / "startcheck-status"
        apply_module.DANTE_PLUGIN = root / "missing-plugin.so"
        apply_module.DANTE_STATIME = root / "missing-statime"
        apply_module.DANTE_STATIME_CONF = self.statime_conf
        apply_module.DANTE_OWNER = root / "missing-owner"
        self.counter = 0

    def tearDown(self):
        for name, value in self.saved.items():
            setattr(apply_module, name, value)
        self.directory.cleanup()

    def make(self, **options):
        self.runner = options.pop("runner", None) or SystemRunner(self.env, **options)
        return apply_module.DanteApplier(inbox=self.env.inbox, state_dir=self.env.state, conf_path=self.env.conf,
                                         run_dir=self.env.run_dir, runner=self.runner, start_timeout=20, settle=5,
                                         poll=1, web_auth=self.login)

    def request(self, **fields):
        self.counter += 1
        base = {"id": f"{self.counter:08x}", "requestedAt": time.time(), "requestedBy": "test"}
        base.update(fields)
        return base

    def drop(self, body):
        path = self.env.inbox / f"{body['id']}.request"
        path.write_text(json.dumps(body))
        return path

    def acted(self):
        """Every command that changes something (not the reads)."""
        return [" ".join(c[:3]) for c in self.runner.calls
                if c[0] == "systemctl" and c[1] in ("stop", "start", "restart", "reboot", "poweroff")]

    def on_room(self):
        path = self.env.install("room", artifact())
        self.env.conf.write_text(apply_module.render_owner_conf("1", path, sha(artifact())))

    def all_written(self):
        """Every byte the applier left behind: the state directory and the inbox."""
        found = b""
        for directory in (self.env.state, self.env.inbox):
            for path in directory.rglob("*"):
                if path.is_file():
                    found += path.read_bytes()
        return found

    # ---- reboot

    def test_reboot_stops_the_endpoint_writes_the_receipt_then_reboots(self):
        result = self.make().apply(self.request(kind="reboot"))
        self.assertEqual((result["kind"], result["state"], result["error"]), ("reboot", "done", None))
        self.assertEqual(self.acted(), ["systemctl stop usb16x16-dante.service", "systemctl reboot --no-block"])
        self.assertEqual([s["name"] for s in result["steps"]], ["validating", "stopping", "rebooting"])
        self.assertEqual(self.runner.receipt_at_reboot["state"], "done", "the receipt is on disk before the reboot")
        self.assertEqual(result["profile"], "direct")

    def test_a_reboot_that_fails_is_a_failed_receipt(self):
        result = self.make(reboot_fails=True).apply(self.request(kind="reboot"))
        self.assertEqual(result["state"], "failed")
        self.assertIn("systemctl reboot exited 1", result["error"])

    def test_reboot_takes_the_envelope_checks(self):
        for fields, message in ((dict(requestedAt=time.time() - 600), "old"), (dict(id="nothex"), "request id")):
            result = self.make().apply(self.request(kind="reboot", **fields))
            self.assertEqual(result["state"], "refused")
            self.assertIn(message, result["error"])
            self.assertEqual(self.acted(), [])

    def test_reboot_with_an_unreadable_owner_conf_still_reboots(self):
        applier = self.make()
        self.env.conf.unlink()
        result = applier.apply(self.request(kind="reboot"))
        self.assertEqual(result["state"], "done")
        self.assertIsNone(result["profile"])

    # ---- restart-audio

    def test_restart_audio_restarts_on_the_configuration_as_it_is(self):
        self.on_room()
        before = self.env.conf.read_bytes()
        inode = self.env.conf.stat().st_ino
        result = self.make().apply(self.request(kind="restart-audio"))
        self.assertEqual((result["state"], result["error"]), ("done", None))
        self.assertEqual([s["name"] for s in result["steps"]], ["validating", "stopping", "starting", "verifying", "settling"])
        self.assertEqual(self.acted(), ["systemctl stop usb16x16-dante.service", "systemctl start usb16x16-dante.service"])
        self.assertEqual(self.env.conf.read_bytes(), before)
        self.assertEqual(self.env.conf.stat().st_ino, inode, "owner.conf is not even rewritten")
        self.assertEqual(result["profile"], "dante-room")
        self.assertIn("dante-room", result["startLines"])
        self.assertTrue(any(c[0] == apply_module.DANTE_START for c in self.runner.calls), "the wrapper checks it first")

    def test_restart_audio_with_a_bad_start_is_failed_and_nothing_is_rolled_back(self):
        self.on_room()
        before = self.env.conf.read_bytes()
        result = self.make(fail_start_for="dante-room").apply(self.request(kind="restart-audio"))
        self.assertEqual(result["state"], "failed")
        self.assertIn("usb16x16-dante.service is failed", result["error"])
        self.assertEqual(self.acted(), ["systemctl stop usb16x16-dante.service", "systemctl start usb16x16-dante.service"])
        self.assertEqual(result["steps"][-1]["name"], "verifying")
        self.assertFalse(result["steps"][-1]["ok"])
        self.assertEqual(self.env.conf.read_bytes(), before)

    def test_restart_audio_with_a_fatal_line_in_the_settle_is_failed(self):
        result = self.make(fatal_after_start_for="direct").apply(self.request(kind="restart-audio"))
        self.assertEqual(result["state"], "failed")
        self.assertIn("NETERROR", result["error"])

    def test_restart_audio_refuses_a_configuration_that_cannot_start(self):
        self.env.conf.write_text(f"METERS=1\nDSP_PRESET={self.env.dsp_dir}/dante-gone.dsp\nDSP_SHA256={'0' * 64}\nDSP_LIVE=1\n")
        result = self.make().apply(self.request(kind="restart-audio"))
        self.assertEqual(result["state"], "refused")
        self.assertIn("rejects the configuration", result["error"])
        self.assertEqual(self.acted(), [], "audio is untouched")

    def test_restart_audio_refuses_an_unsettled_unit(self):
        runner = SystemRunner(self.env)
        runner.unit = "activating"
        result = self.make(runner=runner).apply(self.request(kind="restart-audio"))
        self.assertEqual(result["state"], "refused")
        self.assertIn("settled", result["error"])
        self.assertEqual(self.acted(), [])

    # ---- restart-clock

    def test_restart_clock_with_the_endpoint_restarted_by_partof(self):
        self.on_room()
        before = self.env.conf.read_bytes()
        result = self.make().apply(self.request(kind="restart-clock"))
        self.assertEqual((result["state"], result["error"]), ("done", None))
        self.assertEqual(self.acted(), ["systemctl restart usb16x16-statime.service"])
        self.assertEqual([s["name"] for s in result["steps"]], ["validating", "restarting-clock", "verifying", "settling"])
        self.assertTrue(result["endpointRestarted"])
        self.assertIn("restarted with the clock", result["steps"][2]["detail"])
        self.assertEqual(self.env.conf.read_bytes(), before)

    def test_restart_clock_with_an_endpoint_that_kept_running(self):
        result = self.make(partof=False).apply(self.request(kind="restart-clock"))
        self.assertEqual((result["state"], result["error"]), ("done", None))
        self.assertFalse(result["endpointRestarted"])
        self.assertIn("kept its start", result["steps"][2]["detail"])

    def test_restart_clock_that_does_not_come_back_is_failed(self):
        result = self.make(clock_fails=True).apply(self.request(kind="restart-clock"))
        self.assertEqual(result["state"], "failed")
        self.assertIn("usb16x16-statime.service is failed", result["error"])
        result = self.make(clock_restart_fails=True).apply(self.request(kind="restart-clock"))
        self.assertEqual(result["state"], "failed")
        self.assertIn("clock restart failed", result["error"])

    def test_restart_clock_with_an_endpoint_that_does_not_come_up_is_failed(self):
        result = self.make(never_netstart_for="direct").apply(self.request(kind="restart-clock"))
        self.assertEqual(result["state"], "failed")
        self.assertIn("both streams", result["error"])

    # ---- ptp-timestamps

    def test_ptp_timestamps_switches_mode_and_restarts_clock(self):
        applier = self.make()
        applier.has_phc = lambda iface: iface == "eth0"
        result = applier.apply(self.request(kind="ptp-timestamps", mode="hardware"))
        self.assertEqual((result["kind"], result["state"], result["error"]), ("ptp-timestamps", "done", None))
        self.assertEqual(result["ptpTimestamps"], {"previous": "software", "mode": "hardware", "interface": "eth0"})
        self.assertIn('hardware-clock = "required"\n', self.statime_conf.read_text())
        self.assertEqual(self.acted(), ["systemctl restart usb16x16-statime.service"])
        # Switch to auto and back to software.
        result = applier.apply(self.request(kind="ptp-timestamps", mode="auto"))
        self.assertEqual(result["state"], "done")
        self.assertIn('hardware-clock = "auto"\n', self.statime_conf.read_text())
        result = applier.apply(self.request(kind="ptp-timestamps", mode="software"))
        self.assertEqual(result["state"], "done")
        self.assertIn('hardware-clock = "none"\n', self.statime_conf.read_text())

    def test_ptp_timestamps_refusals(self):
        applier = self.make()
        applier.has_phc = lambda iface: False
        for req, msg in (
            (self.request(kind="ptp-timestamps", mode="bogus"), "mode must be one of"),
            (self.request(kind="ptp-timestamps", mode="software"), "already set to software"),
            (self.request(kind="ptp-timestamps", mode="hardware"), "no PTP hardware clock"),
        ):
            result = applier.apply(req)
            self.assertEqual(result["state"], "refused")
            self.assertIn(msg, result["error"])
        self.assertIn('hardware-clock = "none"\n', self.statime_conf.read_text())
        self.assertEqual(self.acted(), [])

    def test_ptp_timestamps_rolls_back_when_clock_fails(self):
        applier = self.make()
        applier.has_phc = lambda iface: True
        calls = {"n": 0}
        real_run = self.runner.run
        def fail_first_restart(argv, **kwargs):
            if argv[:3] == ["systemctl", "restart", "usb16x16-statime.service"]:
                calls["n"] += 1
                if calls["n"] == 1:
                    return 1, "statime failed to open /dev/ptp0"
            return real_run(argv, **kwargs)
        self.runner.run = fail_first_restart
        result = applier.apply(self.request(kind="ptp-timestamps", mode="hardware"))
        self.assertEqual(result["state"], "rolled-back")
        self.assertIn("clock restart failed", result["error"])
        self.assertIn('hardware-clock = "none"\n', self.statime_conf.read_text())

    # ---- password

    def password(self, user="bryan", stored=None, **fields):
        stored = stored or login_hash()
        return self.request(kind="password", user=user, hash=stored, **fields), stored

    def test_password_replaces_one_line_and_keeps_the_rest_byte_for_byte(self):
        body, stored = self.password()
        self.drop(body)
        result = self.make().consume()
        self.assertEqual((result["kind"], result["state"], result["error"]), ("password", "done", None))
        self.assertEqual(result["user"], "bryan")
        self.assertEqual(result["request"]["user"], "bryan")
        old = self.login_text.split(b"\n")
        new = self.login.read_bytes().split(b"\n")
        self.assertEqual(len(new), len(old))
        self.assertEqual(new[2], f"bryan:{stored}".encode())
        self.assertEqual([line for i, line in enumerate(new) if i != 2], [line for i, line in enumerate(old) if i != 2])
        self.assertEqual(self.login.stat().st_mode & 0o777, 0o640, "the mode is kept")
        self.assertEqual([s["name"] for s in result["steps"]], ["validating", "writing"])
        self.assertEqual(self.acted(), [], "nothing is restarted")
        self.assertEqual(list(self.env.inbox.iterdir()), [])
        self.assertNotIn(stored.encode(), self.all_written())
        self.assertNotIn(stored, json.dumps(result))
        self.assertEqual([p.name for p in self.login.parent.iterdir()], ["web-auth"], "no temporary is left")

    def test_password_mode_is_never_wider_than_owner_and_group(self):
        os.chmod(self.login, 0o644)
        body, _ = self.password()
        result = self.make().apply(body)
        self.assertEqual(result["state"], "done")
        self.assertEqual(self.login.stat().st_mode & 0o777, 0o640)

    def test_password_refusals_leave_the_file_alone_and_never_echo_the_hash(self):
        good = login_hash()
        scheme, iterations, salt, digest = good.split("$")
        cases = [
            (dict(stored="plain-text-password"), "pbkdf2_sha256 hash"),
            (dict(stored=good + "\n"), "pbkdf2_sha256 hash"),
            (dict(stored=f"pbkdf2_sha1${iterations}${salt}${digest}"), "pbkdf2_sha256 hash"),
            (dict(stored=f"{scheme}${iterations}${salt[:-3]}=${digest}"), "pbkdf2_sha256 hash"),
            (dict(stored=f"{scheme}${iterations}${salt}${digest[:-1]}"), "pbkdf2_sha256 hash"),
            (dict(stored=f"{scheme}$12345${salt}${digest}"), "pbkdf2_sha256 hash"),
            (dict(stored=f"{scheme}$100000${salt}${digest}"), "iteration count"),
            (dict(stored=f"{scheme}$20000000${salt}${digest}"), "iteration count"),
            (dict(user="dave"), "has no login"),
            (dict(user="../alice"), "user must be"),
            (dict(user="bryan\n"), "user must be"),
            (dict(user="a" * 65), "user must be"),
            (dict(user=""), "user must be"),
            (dict(user=["bryan"]), "user must be"),
        ]
        for fields, message in cases:
            with self.subTest(fields=fields):
                stored = fields.pop("stored", good)
                body = self.request(kind="password", hash=stored, user=fields.pop("user", "bryan"))
                result = self.make().apply(body)
                self.assertEqual(result["state"], "refused")
                self.assertIn(message, result["error"])
                self.assertEqual(self.login.read_bytes(), self.login_text)
                self.assertNotIn(stored, json.dumps(result))
                self.assertNotIn(good.encode(), self.all_written())

    def test_password_refuses_a_symlinked_or_linked_login_file(self):
        real = self.login.with_name("real-auth")
        os.replace(self.login, real)
        os.symlink(real, self.login)
        body, stored = self.password()
        result = self.make().apply(body)
        self.assertEqual(result["state"], "refused")
        self.assertIn("plain file", result["error"])
        self.assertEqual(real.read_bytes(), self.login_text)
        self.assertTrue(self.login.is_symlink())
        self.login.unlink()
        os.link(real, self.login)
        body, stored = self.password()
        result = self.make().apply(body)
        self.assertEqual(result["state"], "refused")
        self.assertIn("links", result["error"])
        self.assertEqual(real.read_bytes(), self.login_text)

    def test_password_with_no_login_file_adds_nothing(self):
        self.login.unlink()
        body, _ = self.password()
        result = self.make().apply(body)
        self.assertEqual(result["state"], "refused")
        self.assertIn("never adds", result["error"])
        self.assertFalse(self.login.exists())

    # ---- bundle

    def bundle_of(self, result):
        return json.loads((self.env.state / "bundles" / result["bundle"]["file"]).read_bytes())

    def test_bundle_writes_one_document_and_restarts_nothing(self):
        self.on_room()
        # The operation before this one: current.json goes into the bundle as it was.
        first = self.make().apply(self.request(kind="password", user="alice", hash=login_hash()))
        result = self.make().apply(self.request(kind="bundle"))
        self.assertEqual((result["kind"], result["state"], result["error"]), ("bundle", "done", None))
        self.assertEqual(result["bundle"]["file"], f"{result['id']}.json")
        path = self.env.state / "bundles" / result["bundle"]["file"]
        self.assertEqual(result["bundle"]["bytes"], path.stat().st_size)
        self.assertEqual(path.stat().st_mode & 0o777, 0o640)
        self.assertEqual((self.env.state / "bundles").stat().st_mode & 0o777, 0o750)
        self.assertEqual(self.acted(), [])
        document = self.bundle_of(result)
        self.assertEqual(document["format"], "usb-aoip-support/1")
        self.assertEqual(document["stack"], "dante")
        self.assertEqual(document["versions"], {"applier": apply_module.VERSION, "web": "1.8.0"})
        self.assertEqual(document["running"], {"profile": "dante-room", "rate": 48000})
        self.assertEqual(document["startCheck"], "2026-11-17T00:00:00Z ok flows=2 rate=48000")
        self.assertEqual(sorted(document["config"]), ["asound-inferno-owner.conf", "owner.conf", "startcheck.conf", "statime.toml", "transport.conf"])
        self.assertEqual(document["config"]["transport.conf"], "PRIME_DROP=28\n")
        self.assertEqual(document["hashes"][str(apply_module.APPLY_BINARY)], sha(b"applier"))
        self.assertIsNone(document["hashes"][str(apply_module.DANTE_OWNER)])
        self.assertIsNone(document["hashes"]["usb_f_uac2"])
        units = ["usb16x16-dante", "usb16x16-statime", "usb16x16-dante-startcheck", "usb16x16-dante-rate",
                 "usb16x16-apply", "usb16x16-web", "usb-16x16"]
        self.assertEqual(list(document["units"]), units)
        self.assertEqual(list(document["logs"]), units)
        self.assertIn(["journalctl", "-u", "usb16x16-statime", "-n", "400", "--no-pager", "-o", "short-iso"], self.runner.calls)
        self.assertEqual(document["apply"]["current"]["id"], first["id"])
        self.assertEqual([r["id"] for r in document["apply"]["receipts"]], [first["id"]])
        self.assertIsNone(document["truncated"])
        self.assertEqual(set(document["system"]), {"uname", "uptime", "temperature"})

    def test_bundles_are_pruned_to_the_newest_two(self):
        directory = self.env.state / "bundles"
        self.make().ensure_state()
        directory.mkdir(mode=0o750)
        for index, age in enumerate((300, 200, 100)):
            old = directory / f"{index:08x}aa.json"
            old.write_text("{}")
            os.utime(old, (time.time() - age, time.time() - age))
        result = self.make().apply(self.request(kind="bundle"))
        self.assertEqual(sorted(p.name for p in directory.iterdir()), sorted(["00000002aa.json", result["bundle"]["file"]]))

    def test_a_bundle_never_reads_the_login_file_or_key_material(self):
        stored = login_hash()
        self.make().apply(self.request(kind="password", user="bryan", hash=stored))
        # Every configuration path a bundle reads pointed at a secret, one way or another.
        link = Path(self.directory.name) / "startcheck-link.conf"
        os.symlink(self.login, link)
        apply_module.DANTE_TRANSPORT_CONF = self.login
        apply_module.DANTE_STARTCHECK_CONF = link
        apply_module.DANTE_PLUGIN = Path(self.directory.name) / "server.pem"
        apply_module.DANTE_PLUGIN.write_text("-----BEGIN PRIVATE KEY-----\n")
        opened = []
        record = lambda real: lambda path, cap: (opened.append(os.path.realpath(path)), real(path, cap))[1]
        apply_module.read_bounded = record(self.saved["read_bounded"])
        apply_module.hash_bounded = record(self.saved["hash_bounded"])
        result = self.make().apply(self.request(kind="bundle"))
        self.assertEqual(result["state"], "done")
        self.assertNotIn(os.path.realpath(self.login), opened)
        self.assertNotIn(os.path.realpath(apply_module.DANTE_PLUGIN), opened)
        self.assertTrue(opened, "the recorder saw the bundle's reads")
        data = (self.env.state / "bundles" / result["bundle"]["file"]).read_bytes()
        self.assertNotIn(stored.encode(), data)
        self.assertNotIn(b"PRIVATE KEY", data)
        for line in self.login_text.split(b"\n")[1:-1]:
            self.assertNotIn(line.split(b":")[1], data)
        document = json.loads(data)
        self.assertIsNone(document["config"]["web-auth"])
        self.assertIsNone(document["config"]["startcheck-link.conf"])
        self.assertEqual(sorted(document["withheld"]), sorted([str(self.login), str(link), str(apply_module.DANTE_PLUGIN)]))

    def test_the_secret_rule(self):
        login = Path("/elsewhere/web-auth")
        for path, secret in (("/etc/usb-aoip/web.env", True), ("/etc/usb-aoip", True), ("/etc/usb-aoip/tls/unit.key", True),
                             ("/srv/cert.pem", True), ("/elsewhere/web-auth", True), ("/etc/usb-aoip-other/x", False),
                             ("/etc/usb16x16/dante/owner.conf", False)):
            self.assertEqual(apply_module.is_secret(Path(path), login), secret, path)

    def test_a_bundle_over_the_cap_loses_journal_lines_oldest_first(self):
        apply_module.BUNDLE_MAX_BYTES = 60000
        result = self.make(journal_lines=400).apply(self.request(kind="bundle"))
        self.assertEqual(result["state"], "done")
        self.assertLessEqual(result["bundle"]["bytes"], 60000)
        document = self.bundle_of(result)
        self.assertGreater(document["truncated"]["droppedLines"], 0)
        lines = document["logs"]["usb16x16-dante"]
        self.assertTrue(lines and lines[-1].endswith("line 399"), "the newest lines are the ones kept")

    # ---- the drain and --check

    def test_a_drain_continues_after_a_bundle_or_a_password_and_stops_after_a_restart(self):
        bodies = [self.request(kind="bundle"), self.password()[0], self.request(kind="restart-audio"),
                  self.request(kind="bundle")]
        for age, body in zip((40, 30, 20, 10), bodies):
            path = self.drop(body)
            os.utime(path, (time.time() - age, time.time() - age))
        results = self.make().drain()
        self.assertEqual([(r["kind"], r["state"]) for r in results],
                         [("bundle", "done"), ("password", "done"), ("restart-audio", "done")])
        self.assertEqual([r["kind"] for r in self.make().drain()], ["bundle"])

    def test_check_judges_a_system_request_without_acting(self):
        applier = self.make()
        self.assertIn("would replace the login line for bryan", applier.check_system(self.password()[0]))
        self.assertIn("would restart-clock on direct", applier.check_system(self.request(kind="restart-clock")))
        with self.assertRaises(apply_module.Refused):
            applier.check_system(self.request(kind="password", user="bryan", hash="x"))
        self.assertEqual(self.acted(), [])
        self.assertEqual(self.login.read_bytes(), self.login_text)


class FakeRunnerNoConf:
    clock = time.time()
    calls = []
    def now(self): return self.clock
    def sleep(self, seconds): self.clock += seconds
    def run(self, argv, timeout=60.0, env=None):
        return 0, "active"


class Phase1ApplierTests(unittest.TestCase):
    """Phase 1 applier optimizations: preset_row, memoization, identity cache, fsync, batching, receipt pruning."""

    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.env = Env(self.directory.name)
        self.saved_dsp_dir = apply_module.DSP_DIR
        self.saved_owner = apply_module.DANTE_OWNER
        self.saved_start = apply_module.DANTE_START
        self.saved_offline = apply_module.OFFLINE_RUNNER
        apply_module.DSP_DIR = self.env.dsp_dir
        self.offline = Path(self.directory.name) / "offline"
        self.offline.write_text("")
        apply_module.OFFLINE_RUNNER = str(self.offline)
        self.owner_bin = Path(self.directory.name) / "owner"
        self.owner_bin.write_bytes(b"owner-bin-v1\n" + apply_module.MONITOR_LOADER_MARK)
        self.start_bin = Path(self.directory.name) / "start"
        self.start_bin.write_text("#!/bin/sh\n")
        apply_module.DANTE_OWNER = self.owner_bin
        apply_module.DANTE_START = str(self.start_bin)
        self.runner = FakeRunner(self.env)

    def tearDown(self):
        apply_module.DSP_DIR = self.saved_dsp_dir
        apply_module.DANTE_OWNER = self.saved_owner
        apply_module.DANTE_START = self.saved_start
        apply_module.OFFLINE_RUNNER = self.saved_offline
        self.directory.cleanup()

    def make(self, state_dir=None):
        return apply_module.DanteApplier(
            inbox=self.env.inbox, state_dir=state_dir or self.env.state, conf_path=self.env.conf,
            run_dir=self.env.run_dir, runner=self.runner, start_timeout=20, settle=2, poll=1,
        )

    def test_live_poll_interval_and_detect_stack_env(self):
        self.assertEqual(apply_module.LIVE_POLL_S, 0.05)

        class NeverRun:
            def run(self, argv, timeout=10):
                raise AssertionError(f"unexpected subprocess: {argv}")

        with mock.patch.dict(os.environ, {"USB16X16_STACK": "dante"}):
            self.assertEqual(apply_module.detect_stack(NeverRun()), "dante")
        with mock.patch.dict(os.environ, {"USB16X16_STACK": "aes67"}):
            self.assertEqual(apply_module.detect_stack(NeverRun()), "aes67")

    def test_preset_row_and_live_target_skip_table_and_other_presets(self):
        room = self.env.install("room", artifact())
        other = self.env.install("other", artifact(name="Other"))
        self.env.conf.write_text(apply_module.render_owner_conf("1", room, sha(artifact())))
        applier = self.make()
        applier.ensure_state()

        self.assertEqual(applier.preset_row("direct"),
                         {"name": "direct", "dspPreset": None, "dspSha256": None, "dspLive": False})
        self.assertIsNone(applier.preset_row("dante-missing"))
        self.assertIsNone(applier.preset_row("invalid!name"))

        hashed_paths = []
        orig_sha = apply_module.sha256_of
        with mock.patch.object(apply_module, "sha256_of",
                               side_effect=lambda p: (hashed_paths.append(p), orig_sha(p))[1]), \
                mock.patch.object(applier, "table", side_effect=AssertionError("table() must not be called")):
            row = applier.live_target({"expectedProfile": "dante-room"}, applier.conf())
        self.assertEqual(row["name"], "dante-room")
        self.assertIn(room, hashed_paths)
        self.assertNotIn(other, hashed_paths)

    def test_binary_knows_monitor_is_memoized(self):
        apply_module._BINARY_MONITOR_CACHE.clear()
        with mock.patch("builtins.open", wraps=open) as mocked_open:
            self.assertTrue(apply_module.binary_knows_monitor(self.owner_bin))
            self.assertTrue(apply_module.binary_knows_monitor(self.owner_bin))
            self.assertEqual(mocked_open.call_count, 1)

            # Updating the binary invalidates the memoized result.
            info = self.owner_bin.stat()
            self.owner_bin.write_bytes(b"old-owner-without-mark")
            os.utime(self.owner_bin, ns=(info.st_atime_ns, info.st_mtime_ns + 1_000_000))
            self.assertFalse(apply_module.binary_knows_monitor(self.owner_bin))
            self.assertEqual(mocked_open.call_count, 2)

    def test_identity_cache_reuses_hash_invalidates_and_ignores_corrupt_or_unwritable(self):
        applier = self.make()
        applier.ensure_state()
        hashed = []
        orig_sha = apply_module.sha256_of
        with mock.patch.object(apply_module, "sha256_of",
                               side_effect=lambda p: (hashed.append(p), orig_sha(p))[1]):
            id1 = applier.identity()
            self.assertEqual(id1["ownerSha256"], sha(self.owner_bin.read_bytes()))
            self.assertTrue((self.env.state / "identity-cache.json").is_file())
            self.assertEqual(hashed.count(self.owner_bin), 1)

            # Second applier reads from identity-cache.json without re-hashing DANTE_OWNER.
            id2 = self.make().identity()
            self.assertEqual(id2, id1)
            self.assertEqual(hashed.count(self.owner_bin), 1)

            # Modified binary invalidates cache entry.
            info = self.owner_bin.stat()
            self.owner_bin.write_bytes(b"owner-bin-v2-modified")
            os.utime(self.owner_bin, ns=(info.st_atime_ns, info.st_mtime_ns + 1_000_000))
            id3 = self.make().identity()
            self.assertEqual(id3["ownerSha256"], sha(b"owner-bin-v2-modified"))
            self.assertEqual(hashed.count(self.owner_bin), 2)

        # Corrupt cache file is gracefully ignored.
        (self.env.state / "identity-cache.json").write_text("{corrupt json")
        id4 = self.make().identity()
        self.assertEqual(id4["ownerSha256"], sha(b"owner-bin-v2-modified"))

        # Unwritable/missing state_dir is gracefully ignored.
        missing_state = Path(self.directory.name) / "nonexistent-state"
        id5 = self.make(state_dir=missing_state).identity()
        self.assertEqual(id5["ownerSha256"], sha(b"owner-bin-v2-modified"))

    def test_step_skips_fsync_while_finish_fsyncs(self):
        applier = self.make()
        applier.ensure_state()
        applier.state = {"id": "00000001", "steps": []}
        fsync_calls = []
        with mock.patch.object(apply_module.os, "fsync", side_effect=lambda fd: fsync_calls.append(fd)):
            applier.step("validating", "intermediate")
            self.assertEqual(len(fsync_calls), 0, "step() skips fsync")
            applier.finish("done")
            self.assertEqual(len(fsync_calls), 2, "finish() fsyncs current.json and receipt")

    def test_verify_batches_unit_status_and_reuses_final_log(self):
        applier = self.make()
        applier.ensure_state()
        applier.state = {"id": "00000002", "steps": []}
        self.runner.unit = "active"
        self.runner.invocation = 1
        self.runner.log = self.env.start_lines("direct", netstart=True)
        self.runner.calls.clear()
        reason = applier.verify({"name": "direct", "dspPreset": None})
        self.assertIsNone(reason)
        show_calls = [c for c in self.runner.calls if c[:2] == ["systemctl", "show"]]
        self.assertTrue(show_calls)
        for call in show_calls:
            self.assertEqual(call, ["systemctl", "show", "-p", "ActiveState,InvocationID", apply_module.DANTE_UNIT])
        # verify() did 1 initial check_owner + 2 settle check_owners = 3 journalctl calls (no 4th redundant call).
        journal_calls = [c for c in self.runner.calls if c[0] == "journalctl"]
        self.assertEqual(len(journal_calls), 3)
        self.assertTrue(applier.state["startLines"]["direct"])

    def test_collect_bundle_batches_systemctl_is_active(self):
        applier = self.make()
        applier.ensure_state()
        sys_runner = SystemRunner(self.env)
        applier.runner = sys_runner
        doc = applier.collect_bundle(None)
        is_active_calls = [c for c in sys_runner.calls if c[:2] == ["systemctl", "is-active"]]
        self.assertEqual(len(is_active_calls), 1)
        self.assertEqual(tuple(is_active_calls[0][2:]), applier.bundle_units())
        self.assertEqual(set(doc["units"]), set(applier.bundle_units()))

    def test_prune_receipts_keeps_at_least_100_and_prunes_older_than_24h(self):
        applier = self.make()
        applier.ensure_state()
        now = 1_700_000_000.0
        # Create 110 receipts: newest 105 within 24h? Wait: create 105 old (>24h) + 5 recent (<24h) = 110 total.
        # Keep newest 100 (the 5 recent + 95 newest old), prune the 10 oldest (>24h and outside top 100).
        for i in range(110):
            p = applier.receipt_dir / f"{i:08x}.json"
            p.write_text("{}")
            age = 10.0 if i >= 105 else (90000.0 + (105 - i))
            os.utime(p, (now - age, now - age))
        removed = applier.prune_receipts(now=now)
        self.assertEqual(len(removed), 10)
        remaining = list(applier.receipt_dir.iterdir())
        self.assertEqual(len(remaining), 100)
        for i in range(10):
            self.assertFalse((applier.receipt_dir / f"{i:08x}.json").exists())
        for i in range(10, 110):
            self.assertTrue((applier.receipt_dir / f"{i:08x}.json").exists())

        # Also check sweep_inbox invokes prune_receipts.
        old_extra = applier.receipt_dir / "00000000.json"
        old_extra.write_text("{}")
        os.utime(old_extra, (now - 100000.0, now - 100000.0))
        applier.sweep_inbox(now=now)
        self.assertFalse(old_extra.exists())


if __name__ == "__main__":
    unittest.main()
