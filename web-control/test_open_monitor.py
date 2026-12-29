"""Tests for open monitor access (usb16x16-web 1.10.0, --open-monitor): which
routes a request without credentials reaches, that every other route still
answers it with the Basic challenge, that the cross-site checks and a wrong
password are unchanged, GET /signin, and health's access block.
Run from the repo root: python3 -m unittest web-control/test_open_monitor.py"""
import json
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_web as base               # noqa: E402  (modules, so their TestCases are not collected twice)
import test_monitor as monitor_tests  # noqa: E402

CHANGE = base.CHANGE

# What an unsigned request may reach with the flag on: (method, path).
OPEN = (
    ("GET", "/"), ("HEAD", "/"), ("GET", "/index.html"),
    ("GET", "/api/health"), ("HEAD", "/api/health"),
    ("GET", "/api/meters"), ("GET", "/api/monitor"), ("HEAD", "/api/monitor"),
    ("HEAD", "/api/monitor/events"), ("POST", "/api/monitor"),
)
# GET /api/monitor/events is open too; it is a stream, so tested on its own below.

# Every other route in do_GET, do_POST, do_PUT and do_DELETE, and some that
# are not routes at all.
GATED = (
    ("GET", "/api/apply/status"), ("HEAD", "/api/apply/status"),
    ("GET", "/api/logs"), ("GET", "/api/logs?service=all"),
    ("GET", "/api/support/x"), ("GET", "/api/presets"), ("GET", "/api/presets/Room"),
    ("GET", "/api/nothing"), ("GET", "/api/"), ("GET", "/signin"), ("HEAD", "/signin"),
    ("POST", "/api/apply/profile"), ("POST", "/api/apply/preset"), ("POST", "/api/apply/live"),
    ("POST", "/api/apply/commit"), ("POST", "/api/apply/shutdown"), ("POST", "/api/apply/reboot"),
    ("POST", "/api/apply/restart-audio"), ("POST", "/api/apply/restart-clock"),
    ("POST", "/api/apply/ptp-timestamps"),
    ("POST", "/api/apply/bundle"), ("POST", "/api/apply/password"),
    ("POST", "/api/apply/dante-tx"), ("POST", "/api/dante/follow"), ("POST", "/api/apply/rate"),
    ("POST", "/api/apply/monitor-limits"), ("POST", "/api/apply/monitor-reference"),
    ("POST", "/api/nothing"), ("POST", "/"), ("POST", "/api/meters"), ("POST", "/api/health"),
    ("PUT", "/api/presets/Room"), ("PUT", "/api/monitor"), ("PUT", "/"),
    ("DELETE", "/api/presets/Room"), ("DELETE", "/api/apply/preset/room"), ("DELETE", "/api/monitor"),
)


class OpenMonitorCase(monitor_tests.MonitorServerCase):
    open_monitor = True

    def setUp(self):
        super().setUp()
        self.web.Handler.open_monitor = self.open_monitor
        self.web.Handler.collector._snapshot["control"]["monitor"] = {"available": True}

    def anonymous(self, method, path):
        body = b"{}" if method in ("POST", "PUT", "DELETE") else None
        status, response, _ = self.call(method, path, headers=CHANGE if body else None, body=body, auth=False)
        return status, response

    def health(self, auth):
        status, _, data = self.call("GET", "/api/health", auth=auth)
        self.assertEqual(status, 200)
        return json.loads(data)


class FlagOffTests(OpenMonitorCase):
    """Without the flag nothing changes: every route asks an unsigned request to sign in."""
    open_monitor = False

    def test_every_route_challenges_an_unsigned_request(self):
        for method, path in OPEN + GATED:
            with self.subTest(method=method, path=path):
                status, response = self.anonymous(method, path)
                self.assertEqual(status, 401)
                self.assertIn("Basic", response.getheader("WWW-Authenticate") or "")
        self.assertFalse((self.run_dir / "state").exists(), "no knob move got through")

    def test_the_event_stream_challenges_an_unsigned_request(self):
        status, response, _ = self.call("GET", "/api/monitor/events", auth=False)
        self.assertEqual(status, 401)
        self.assertIn("Basic", response.getheader("WWW-Authenticate") or "")
        self.assertEqual(self.events.streams, 0)

    def test_signin_exists_without_the_flag(self):
        status, response, _ = self.call("GET", "/signin")
        self.assertEqual((status, response.getheader("Location")), (303, "/"))

    def test_health_says_operator_and_closed(self):
        self.assertEqual(self.health(True)["access"], {"role": "operator", "openMonitor": False})


class FlagOnTests(OpenMonitorCase):
    def test_the_event_stream_answers_an_unsigned_request(self):
        response = self.open_events(auth=False)
        self.assertEqual(response.status, 200)
        name, data = self.read_event(response)
        self.assertEqual(name, "monitor")
        self.assertTrue(json.loads(data)["available"])

    def test_the_open_routes_answer_an_unsigned_request(self):
        for method, path in OPEN:
            with self.subTest(method=method, path=path):
                status, _ = self.anonymous(method, path)
                self.assertNotIn(status, (401, 403, 429))
                self.assertLess(status, 500)

    def test_a_knob_move_works_unsigned(self):
        status, answer = self.post({"set": "mains", "levelDb": -40}, auth=False)
        self.assertEqual(status, 200, answer)
        self.assertEqual(self.run_state()[1]["sets"]["mains"]["levelDb"], -40.0)

    def test_everything_else_challenges_an_unsigned_request(self):
        for method, path in GATED:
            with self.subTest(method=method, path=path):
                status, response = self.anonymous(method, path)
                self.assertEqual(status, 401)
                self.assertIn("Basic", response.getheader("WWW-Authenticate") or "")
        self.assertEqual(self.requests(), [], "nothing reached the applier's inbox")
        self.assertFalse((self.presets_dir / "Room.json").exists())

    def test_the_rate_switcher_is_operator_only(self):
        # A real rate body, with the cross-site header, still needs a login.
        self.web.Handler.collector._snapshot["audio"] = {"sampleRate": 48000, "offeredRates": [48000, 96000]}
        status, response, _ = self.call("POST", "/api/apply/rate", headers=CHANGE,
                                        body=json.dumps({"rate": 96000}).encode(), auth=False)
        self.assertEqual(status, 401)
        self.assertIn("Basic", response.getheader("WWW-Authenticate") or "")
        self.assertEqual(self.requests(), [], "nothing reached the applier's inbox")

    def test_the_gated_routes_still_answer_a_signed_in_request(self):
        for path in ("/api/apply/status", "/api/presets"):
            status, _, _ = self.call("GET", path)
            self.assertEqual(status, 200, path)

    def test_the_cross_site_checks_still_guard_the_knob_route(self):
        for headers in ({"Content-Type": "application/json"},
                        {**CHANGE, "Origin": "http://evil.example"},
                        {"X-USB-AoIP": "1", "Content-Type": "text/plain"}):
            with self.subTest(headers=headers):
                status, answer = self.post({"active": "mains"}, headers=headers, auth=False)
                self.assertEqual(status, 403, answer)
        self.assertFalse((self.run_dir / "state").exists())

    def test_a_wrong_password_is_not_taken_for_none(self):
        for method, path in (("GET", "/api/health"), ("GET", "/"), ("POST", "/api/monitor")):
            with self.subTest(method=method, path=path):
                body = b"{}" if method == "POST" else None
                status, response, _ = self.call(method, path, headers={**self.basic("wrong"), **CHANGE},
                                                body=body, auth=False)
                self.assertEqual(status, 401)
                self.assertIn("Basic", response.getheader("WWW-Authenticate") or "")
        for header in ("", "Bearer x", "Basic !!!"):
            with self.subTest(header=header):
                status, _, _ = self.call("GET", "/api/health", headers={"Authorization": header}, auth=False)
                self.assertEqual(status, 401)

    def test_signin_challenges_unsigned_and_sends_a_signed_in_browser_home(self):
        status, response, _ = self.call("GET", "/signin", auth=False, headers={"Accept": "text/html"})
        self.assertEqual(status, 401)
        self.assertIn("Basic", response.getheader("WWW-Authenticate"))
        status, response, data = self.call("GET", "/signin")
        self.assertEqual((status, response.getheader("Location"), data), (303, "/", b""))

    def test_health_names_the_role_per_request_and_leaves_the_snapshot_alone(self):
        self.assertEqual(self.health(False)["access"], {"role": "monitor", "openMonitor": True})
        self.assertEqual(self.health(True)["access"], {"role": "operator", "openMonitor": True})
        self.assertNotIn("access", self.web.Handler.collector.snapshot())

    def test_one_connection_is_judged_request_by_request(self):
        # Keep-alive reuses the handler: the role must not carry over.
        connection = self.connection()
        status, _, data = self.call("GET", "/api/health", connection=connection)
        self.assertEqual(json.loads(data)["access"]["role"], "operator")
        status, _, data = self.call("GET", "/api/health", auth=False, connection=connection)
        self.assertEqual(json.loads(data)["access"]["role"], "monitor")
        status, _, _ = self.call("GET", "/api/presets", auth=False, connection=connection)
        self.assertEqual(status, 401)
        connection.close()


class SourcesUnsignedTests(OpenMonitorCase):
    """A version 2 owner: the Control Room's source knobs are knob moves like
    any other, open to an unsigned request; the limits on them are not."""

    def setUp(self):
        super().setUp()
        self.write_status(monitor_tests.v2_status())

    def test_the_monitor_read_shows_the_sources_unsigned(self):
        status, _, data = self.call("GET", "/api/monitor", auth=False)
        answer = json.loads(data)
        self.assertEqual((status, answer["version"]), (200, 2))
        self.assertEqual([s["id"] for s in answer["topology"]["sources"]], ["usb", "stage", "talkback"])
        self.assertEqual(answer["effective"]["sel"]["phones"], {"usb": -6.0, "talkback": 3.0})

    def test_source_moves_work_unsigned(self):
        for body in ({"set": "nearfield", "sum": True, "select": {"stage": True}},
                     {"set": "mains", "source": "stage"},
                     {"set": "phones", "sum": True, "follow": False, "select": {"talkback": True}, "cueDb": {"talkback": -6.0}},
                     {"srcTrimDb": {"stage": -2.0}}):
            with self.subTest(body=body):
                status, answer = self.post(body, auth=False)
                self.assertEqual(status, 200, answer)
        _, state = self.run_state()
        self.assertEqual(state["sel"]["mains"], {"stage": 0.0})
        self.assertEqual(state["sel"]["phones"], {"usb": 0.0, "talkback": -6.0})
        self.assertEqual(state["sources"]["stage"], {"trimDb": -2.0})

    def test_the_source_limit_is_not_open(self):
        status, response = self.anonymous("POST", "/api/apply/monitor-limits")
        self.assertEqual(status, 401)
        status, _ = self.post({"srcMaxDb": 3.0}, route="/api/apply/monitor-limits", auth=False)
        self.assertEqual(status, 401)
        self.assertEqual(self.requests(), [])


class NoAuthTests(OpenMonitorCase):
    """--no-auth (development): everyone is the operator, flag or not."""

    def setUp(self):
        super().setUp()
        self.web.Handler.auth = None

    def test_role_is_operator(self):
        self.assertEqual(self.health(False)["access"], {"role": "operator", "openMonitor": True})
        status, _ = self.anonymous("GET", "/api/presets")
        self.assertEqual(status, 200)


if __name__ == "__main__":
    unittest.main()
