import json
import sys
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_web as base


class DiscoveryTests(base.ServerCase):
    def scan(self, body=b'{}', auth=True):
        return self.call('POST', '/api/dante/discover', headers=base.CHANGE, body=body, auth=auth)

    def test_operator_only_and_no_target(self):
        self.web.Handler.open_monitor = True
        self.web._stack['name'] = 'dante'
        with patch.object(self.web, 'scan_dante') as scan:
            self.assertEqual(self.scan(auth=False)[0], 401)
            self.assertEqual(self.scan(b'{"target":"other"}')[0], 400)
            with self.web._discovery_lock:
                self.assertEqual(self.scan()[0], 409)
            self.web._stack['name'] = 'aes67'
            self.assertEqual(self.scan()[0], 409)
            scan.assert_not_called()

    def test_error_then_success(self):
        self.web._stack['name'] = 'dante'
        with patch.object(self.web, 'scan_dante', side_effect=[OSError('offline'), {'devices': []}]):
            self.assertEqual(self.scan()[0], 503)
            code, _, data = self.scan()
            self.assertEqual(code, 200)
            self.assertEqual(json.loads(data)['devices'], [])

    def test_sync_denied_even_for_operator_when_disabled(self):
        self.web._stack['name'] = 'dante'
        self.web.Handler.open_monitor = True
        with patch.dict(self.web.os.environ, {"USB_AOIP_DANTE_CLOCK": "madi"}), patch.object(self.web, 'sync_dante') as sync:
            for auth, expected in [(False, 401), (True, 403)]:
                status, _, _ = self.call('POST', '/api/dante/sync', headers=base.CHANGE, body=b'{}', auth=auth)
                self.assertEqual(status, expected)
            sync.assert_not_called()

    def test_enabled_sync_with_simulated_sender(self):
        self.web._stack['name'] = 'dante'
        leader = "0200000000010000"
        body = {"leader": leader, "rate": 48000, "devices": [leader]}
        state = {"mode": {"running": True}, "profile": {"rate": 48000}, "clock": {"state": "locked"}}
        device = {"id": leader, "ip": "192.0.2.2", "rate": 44100, "local": False}
        local = {"id": "local", "ip": "192.0.2.1", "rate": 48000, "local": True}
        scan = {"address": local["ip"], "leader": leader, "devices": [device, local]}
        after = {**scan, "devices": [{**device, "rate": 48000}, local]}
        _, module = self.web.discovery_modules()
        with patch.dict(self.web.os.environ, {"USB_AOIP_DANTE_CLOCK": "dante", "USB_AOIP_DANTE_MANAGED": leader}), \
                patch.object(self.web, 'scan_dante', side_effect=[scan, after]), \
                patch.object(self.web, 'read_port_state', return_value=("Slave", leader + "0001", 0)), \
                patch.object(self.web.Handler.collector, 'snapshot', return_value=state), \
                patch.object(module, 'send_rate') as send:
            code, _, data = self.call('POST', '/api/dante/sync', headers=base.CHANGE, body=json.dumps(body).encode())
            self.assertEqual(code, 200, data)
            self.assertEqual(json.loads(data)["results"][0]["status"], "verified")
            send.assert_called_once_with(self.web.AOIP_INTERFACE, local["ip"], device["ip"], 48000)

    def test_sync_waits_out_brief_ptp_flap(self):
        self.web._stack['name'] = 'dante'
        leader = "0200000000010000"
        body = {"leader": leader, "rate": 48000, "devices": [leader]}
        state = {"mode": {"running": True}, "profile": {"rate": 48000}, "clock": {"state": "locked"}}
        device = {"id": leader, "ip": "192.0.2.2", "rate": 44100, "local": False}
        local = {"id": "local", "ip": "192.0.2.1", "rate": 48000, "local": True}
        scan = {"address": local["ip"], "leader": leader, "devices": [device, local]}
        after = {**scan, "devices": [{**device, "rate": 48000}, local]}
        slave = ("Slave", leader + "0001", 0)
        ports = [slave, ("Listening", "", 0), slave]
        _, module = self.web.discovery_modules()
        with patch.dict(self.web.os.environ, {"USB_AOIP_DANTE_CLOCK": "dante", "USB_AOIP_DANTE_MANAGED": leader}), \
                patch.object(self.web, 'scan_dante', side_effect=[scan, after]), \
                patch.object(self.web, 'read_port_state', side_effect=ports), \
                patch.object(self.web.Handler.collector, 'snapshot', return_value=state), \
                patch.object(module.time, 'sleep') as sleep, \
                patch.object(module, 'send_rate'):
            result = self.web.sync_dante(body, self.web.Handler.collector)
            self.assertTrue(result["ok"], result)
            sleep.assert_called_once()

    def test_follow_only_new_usb_receipt_once(self):
        from unittest.mock import Mock
        import time
        stop = Mock()
        stop.wait.side_effect = [False, False, False, False, True]
        def state(ident, source):
            return {"current": {"id": ident, "kind": "rate", "state": "done",
                                "finishedAt": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
                                "rate": {"from": 48000, "to": 96000, "source": source}}}
        receipts = [state("old", "usb"), state("other", "dante"), state("new", "usb"), state("new", "usb")]
        config = {"managed": ["leader", "second"]}
        with patch.object(self.web, "apply_state", side_effect=receipts), patch.object(self.web, "sync_dante") as sync:
            self.web.follow_usb(stop, None, config, "old")
            sync.assert_called_once_with({"leader": "leader", "devices": config["managed"], "rate": 96000}, None)

    def test_follow_off_passes_receipts_over(self):
        from unittest.mock import Mock
        import time
        stop = Mock()
        stop.wait.side_effect = [False, False, False, True]
        def state(ident):
            return {"current": {"id": ident, "kind": "rate", "state": "done",
                                "finishedAt": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
                                "rate": {"from": 48000, "to": 96000, "source": "usb"}}}
        enabled = Mock(side_effect=[False, True, True])
        config = {"managed": ["leader"]}
        with patch.object(self.web, "apply_state", side_effect=[state("a"), state("a"), state("b")]), \
                patch.object(self.web, "sync_dante") as sync:
            self.web.follow_usb(stop, None, config, "old", enabled)
            sync.assert_called_once()   # b only: a was made while it was off

    def test_follow_switch(self):
        import tempfile
        from pathlib import Path
        self.web._stack['name'] = 'dante'
        leader = "0200000000010000"
        env = {"USB_AOIP_DANTE_CLOCK": "dante", "USB_AOIP_DANTE_MANAGED": leader, "USB_AOIP_DANTE_FOLLOW_USB": "1"}
        def post(body, auth=True):
            code, _, data = self.call('POST', '/api/dante/follow', headers=base.CHANGE, body=json.dumps(body).encode(), auth=auth)
            return code, data
        def health(auth=True):
            return json.loads(self.call('GET', '/api/health', auth=auth)[2]).get("danteFollow")
        with tempfile.TemporaryDirectory() as d, patch.dict(self.web.os.environ, env):
            path = Path(d) / "dante-follow.json"
            with patch.object(self.web.Handler, 'follow', self.web.DanteFollow(path)):
                self.assertEqual(health(), {"available": True, "on": True, "reason": ""})   # web.env, no file yet
                self.assertEqual(post({"enabled": False}, auth=False)[0], 401)
                for bad in ({}, {"enabled": 0}, {"enabled": True, "devices": []}):
                    self.assertEqual(post(bad)[0], 400)
                self.assertEqual(post({"enabled": False})[0], 200)
                self.assertFalse(health()["on"])                       # at once, past the health cache
                self.assertFalse(self.web.DanteFollow(path).policy()["follow"])   # kept, over web.env
                self.web.Handler.open_monitor = True
                self.assertIsNone(health(auth=False))                  # not the monitor role's
                with patch.dict(self.web.os.environ, {"USB_AOIP_DANTE_CLOCK": "madi"}):
                    self.assertEqual(post({"enabled": True})[0], 409)  # the page cannot arm the sender
                self.assertEqual(post({"enabled": True})[0], 200)
                self.assertTrue(health()["on"])
                self.web._stack['name'] = 'aes67'
                self.assertIsNone(health())
                self.assertEqual(post({"enabled": True})[0], 409)
            path.write_text("nonsense")
            self.assertFalse(self.web.DanteFollow(path).policy()["follow"])

    def test_follow_a_page_receipt_too(self):
        from unittest.mock import Mock
        import time
        stop = Mock()
        stop.wait.side_effect = [False, False, False, True]
        def state(ident, source, to):
            return {"current": {"id": ident, "kind": "rate", "state": "done",
                                "finishedAt": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
                                "rate": {"from": 48000, "to": to, "source": source}}}
        receipts = [state("echo", "dante", 96000), state("page1", "page", 88200), state("page1", "page", 88200)]
        config = {"managed": ["leader", "second"]}
        with patch.object(self.web, "apply_state", side_effect=receipts), patch.object(self.web, "sync_dante") as sync:
            self.web.follow_usb(stop, None, config, "old")
            sync.assert_called_once_with({"leader": "leader", "devices": config["managed"], "rate": 88200}, None)
