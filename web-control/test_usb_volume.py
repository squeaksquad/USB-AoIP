"""Offline USB volume tests using the real monitor patch and state file."""
import unittest
from unittest.mock import Mock, patch

import test_monitor as monitor
import usb_volume


class USBVolumeTests(monitor.MonitorServerCase):
    def setUp(self):
        super().setUp()
        self.store = self.web.Handler.monitor
        self.write_status(monitor.status_text(
            sets=(("mains", "speakers", "full"), ("alt", "speakers", "full"),
                  ("phones", "headphones", "full")), seq="0"))
        with patch.object(usb_volume, 'run') as run:
            self.web.usb_volume_worker(None, self.store, self.web.Handler.collector)
        _, self.snapshot, self.apply, _ = run.call_args.args
        self.status = self.snapshot()
        self.link = usb_volume.Link()
        self.device = Mock()
        self.device.connected.return_value = True
        self.device.read.return_value = (0, False)
        self.sync(0)
        self.device.write.assert_not_called()
        self.sync(2)
        self.device.write.assert_called_once_with((0, False), (-30, False))
        self.device.write.reset_mock()
        self.device.read.return_value = (-30, False)

    def sync(self, now):
        self.link.sync(self.device, self.status, lambda body: self.apply(body, self.status), now)

    def test_host_and_limit(self):
        self.device.read.return_value = (0, True)
        with patch.object(self.web, 'read_monitor_limits', return_value={'maxDb': -12, 'srcMaxDb': 0}):
            self.sync(3)
        rows = self.store.state['sets']
        for name in ('mains', 'alt'):
            self.assertEqual(rows[name]['levelDb'], -12)
            self.assertTrue(rows[name]['mute'])
            self.assertFalse(rows[name]['dim'])
        self.assertFalse(rows['phones']['mute'])
        self.assertEqual(rows['phones']['levelDb'], -30)
        self.device.write.assert_called_once_with((0, True), (-12, True))
        self.assertEqual(self.snapshot()['state'], 'pending')
        with self.assertRaises(self.web.MonitorRefusal):
            self.apply({'sets': ['mains'], 'mute': False}, self.status)

    def test_floor(self):
        self.device.read.return_value = (-100, False)
        self.sync(4)
        self.assertEqual(self.store.state['sets']['mains']['levelDb'], -96)
        self.device.write.assert_called_once_with((-100, False), (-96, False))

    def test_room_feedback_no_echo(self):
        self.status['active'] = 'alt'
        self.status['sets'][1].update(levelDb=-22.3, dim=True)
        for row in self.status['sets'][:2]:
            row['mute'] = True
        self.sync(3)
        self.device.write.assert_called_once_with((-30, False), (-23, True))
        self.device.read.return_value = (-23, True)
        self.sync(6)
        self.assertEqual(self.store.seq, 0)
        self.device.write.assert_called_once()

    def test_reconnect(self):
        self.device.connected.return_value = False
        self.sync(4)
        self.device.connected.return_value = True
        self.device.read.return_value = (0, False)
        self.status['sets'][0]['mute'] = self.status['sets'][1]['mute'] = True
        self.sync(5)
        self.sync(6)
        self.device.write.assert_not_called()
        self.sync(7)
        self.device.write.assert_called_once_with((0, False), (-30, True))
        self.assertEqual(self.store.seq, 0)

    def test_simultaneous_room_edit_wins(self):
        self.device.read.return_value = (0, False)
        self.status['sets'][0]['levelDb'] = -48
        self.sync(3)
        self.device.write.assert_called_once_with((0, False), (-48, False))
        self.assertEqual(self.store.seq, 0)

    def test_mute_only_preserves_levels_and_dim(self):
        self.status['sets'][1].update(levelDb=-42.5, dim=True)
        self.device.read.return_value = (-30, True)
        self.sync(3)
        alt = self.store.state['sets']['alt']
        self.assertEqual(alt['levelDb'], -42.5)
        self.assertTrue(alt['dim'])
        self.assertTrue(alt['mute'])
        self.device.write.assert_not_called()


class MixerTests(unittest.TestCase):
    def test_capture_mapping(self):
        mixer = usb_volume.Gadget.__new__(usb_volume.Gadget)
        mixer.lib = lib = Mock()
        mixer.ctl = object()
        mixer.values = ['volume', 'switch']
        lib.snd_ctl_elem_read.return_value = lib.snd_ctl_elem_write.return_value = 0
        lib.snd_ctl_elem_value_get_integer.return_value = 68
        lib.snd_ctl_elem_value_get_boolean.return_value = 0
        self.assertEqual(mixer.read(), (-32, True))
        mixer.write((-32, True), (-40, False))
        self.assertEqual(lib.snd_ctl_elem_value_set_integer.call_args.args[2].value, 60)
        lib.snd_ctl_elem_value_set_boolean.assert_called_once_with('switch', 0, 1)
        lib.snd_ctl_elem_read.return_value = -19
        with self.assertRaises(OSError):
            mixer.read()
