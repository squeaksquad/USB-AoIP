"""Two-way USB host output controls for Control Room Main. No PCM access."""
import ctypes as c
import math
import select
import sys
import time
from pathlib import Path


class Gadget:
    """ALSA Capture is USB OUT. Use the control device only, never the PCM."""
    def __init__(self):
        root = Path('/sys/kernel/config/usb_gadget/usb-aoip')
        function = root / 'functions/uac2.usb0'
        scale = tuple(int((function / ('c_volume_' + key)).read_text())
                      for key in ('min', 'max', 'res'))
        if scale != (-25600, 0, 256):
            raise OSError(f'unexpected USB volume scale {scale}')
        self.state = Path('/sys/class/udc', (root / 'UDC').read_text().strip(), 'state').open('rb', buffering=0)
        self.events = select.poll()
        self.events.register(self.state, select.POLLPRI)
        self.lib = lib = c.CDLL('libasound.so.2')
        self.ctl = c.c_void_p()
        self.values = []
        try:
            self.check(lib.snd_ctl_open(c.byref(self.ctl), b'hw:UAC2Gadget', 0))
            for name in (b'PCM Capture Volume', b'PCM Capture Switch'):
                value = c.c_void_p()
                self.check(lib.snd_ctl_elem_value_malloc(c.byref(value)))
                self.values.append(value)
                lib.snd_ctl_elem_value_set_interface(value, 2)  # SND_CTL_ELEM_IFACE_MIXER
                lib.snd_ctl_elem_value_set_name(value, name)
            lib.snd_ctl_elem_value_get_integer.restype = c.c_long
        except Exception:
            self.close()
            raise

    def check(self, result):
        if result < 0:
            raise OSError(-result, 'USB gadget mixer unavailable')

    def close(self):
        for value in self.values:
            self.lib.snd_ctl_elem_value_free(value)
        if self.ctl:
            self.lib.snd_ctl_close(self.ctl)
        self.state.close()

    def connected(self):
        # A sysfs notification also catches a disconnect/reconnect between reads.
        changed = self.events.poll(0)
        self.state.seek(0)
        return self.state.read().strip() == b'configured' and not changed

    def read(self):
        volume, switch = self.values
        for value in self.values:
            self.check(self.lib.snd_ctl_elem_read(self.ctl, value))
        return (self.lib.snd_ctl_elem_value_get_integer(volume, 0) - 100,
                not self.lib.snd_ctl_elem_value_get_boolean(switch, 0))

    def write(self, before, after):
        volume, switch = self.values
        if before[0] != after[0]:
            self.lib.snd_ctl_elem_value_set_integer(volume, 0, c.c_long(after[0] + 100))
            self.check(self.lib.snd_ctl_elem_write(self.ctl, volume))
        if before[1] != after[1]:
            self.lib.snd_ctl_elem_value_set_boolean(switch, 0, int(not after[1]))
            self.check(self.lib.snd_ctl_elem_write(self.ctl, switch))


class Link:
    def __init__(self):
        self.previous = self.target = None
        self.ready = 0

    def sync(self, device, status, apply, now):
        speakers = [s for s in status['sets'] if s['kind'] == 'speakers']
        ids = [s['id'] for s in speakers]
        if not ids or not device.connected():
            self.target = None
            return
        anchor = status['active'] if status['active'] in ids else ids[0]
        target = (ids, anchor)
        if self.target != target:
            if self.target is None:
                self.ready = now + 2
            self.target = target
            self.previous = None
        if now < self.ready:
            return
        host = device.read()
        rows = {s['id']: s for s in speakers}
        room = (rows[anchor]['levelDb'], all(s['mute'] for s in speakers))
        patch = {}
        if self.previous is not None:
            old_host, old_room = self.previous
            # Resolve simultaneous edits per field in favour of Control Room.
            if host[0] != old_host[0] and room[0] == old_room[0]:
                patch['levelDb'] = max(-96, host[0])
            if host[1] != old_host[1] and room[1] == old_room[1]:
                patch['mute'] = host[1]
        if patch:
            state = apply({'sets': ids, **patch})
            rows = state['sets']
            room = (rows[anchor]['levelDb'], all(rows[i]['mute'] for i in ids))
        # Round toward quieter. Never feed this quantization back to the owner.
        desired = (math.floor(room[0]), room[1])
        if desired != host:
            device.write(host, desired)
        self.previous = desired, room


def run(stop, snapshot, apply, refusal):
    while not stop.is_set():
        device = None
        try:
            device = Gadget()
            link = Link()
            while not stop.wait(0.05):
                status = snapshot()
                if status is None:
                    link = Link()
                    stop.wait(0.45)
                elif status['state'] == 'pending':
                    if not device.connected():
                        link = Link()
                elif status['state'] == 'applied':
                    link.sync(device, status, lambda body: apply(body, status), time.monotonic())
                else:
                    link = Link()
        except (OSError, ValueError, refusal) as error:
            print(f'USB volume: {error}', file=sys.stderr, flush=True)
        finally:
            if device:
                device.close()
        stop.wait(5)
