"""VSN1R MIO profile adapter. Raw MIDI only, no PCM or network access."""
import logging
import os
import select
import time
from pathlib import Path


DIM_HOLD_SECONDS = 3.0


def messages():
    """Incremental MIDI parser including running status and interleaved clock."""
    status = None
    data = []
    while True:
        byte = yield
        if byte >= 248:
            continue
        if byte >= 128:
            status = byte if byte in (128, 144, 176, 177) else None
            data = []
        elif status:
            data.append(byte)
            if len(data) == 2:
                yield (status, *data)
                data = []


def decode(parser, block):
    for byte in block:
        event = parser.send(byte)
        if event:
            next(parser)
            yield event


def cc(number, value):
    return bytes((176, number, value))


def short_code(label, width=4):
    text = ''.join(c for c in label if ' ' <= c <= '~')[:18]
    words = text.split()
    return (''.join(w[0] for w in words) if len(words) > 1 else text).upper()[:width]


def names(rows, base):
    result = bytearray()
    for index, label in enumerate(rows):
        text = ''.join(c for c in label if ' ' <= c <= '~')[:18]
        short = short_code(label, 3 if base else 4)
        for slot, value in ((base + index, text), (base + index + 16, short)):
            result.extend(cc(80, slot))
            for char in value:
                result.extend(cc(81, ord(char)))
            result.extend(cc(81, 0))
    return bytes(result)


def slots(items, config, count):
    return [key if key in items else None for key in
            (config if config else (list(items) + [None] * count)[:count])]


class Surface:
    def __init__(self, effective, topology, config):
        speakers = {s['id']: (s.get('label') or '').strip() or s['id'].replace('-', ' ').title()
                    for s in topology['sets'] if s['kind'] == 'speakers'}
        active = effective['active']
        if active == 'all' and len(speakers) == 1:
            active = next(iter(speakers))
        self.target = active if active in speakers else None
        self.row = effective['sets'].get(self.target)
        sources = {s['id']: s['label'] or s['id'] for s in topology.get('sources', [])
                   if active in s['offer']}
        self.inputs = slots(sources, config.get('sources'), 4)
        self.outputs = slots(speakers, config.get('outputs'), 3)
        selected_map = effective.get('sel', {}).get(active, {})
        ordered = [s for s in self.inputs if s and s in selected_map]
        ordered += [s for s in selected_map if s not in ordered]
        self.selected = ordered
        self.sum_mode = bool((self.row or {}).get('sum'))
        self.source = ordered[0] if len(ordered) == 1 and not self.sum_mode else None
        if self.sum_mode or len(ordered) > 1:
            self.extra_source = 'SUM'
        elif self.source and self.source not in self.inputs:
            self.extra_source = sources.get(self.source, self.source)
        else:
            self.extra_source = ''
        self.labels = ([sources.get(i, '') for i in self.inputs] + [self.extra_source],
                       [speakers.get(i, '') for i in self.outputs])

    def feedback(self):
        row = self.row or {}
        db = row.get('levelDb', 0)
        tenths = round(abs(db) * 10)
        if self.source and self.source in self.inputs:
            source_index = self.inputs.index(self.source)
        elif self.extra_source:
            source_index = 4
        else:
            source_index = 127
        source_mask = sum(1 << i for i, s in enumerate(self.inputs) if s and s in self.selected)
        values = {73: tenths // 10, 74: tenths % 10, 75: int(db >= 0),
                  78: 127 * (row.get('fold') == 'mono'), 79: 127 * bool(row),
                  70: source_index, 83: source_mask,
                  71: self.outputs.index(self.target) if self.target and self.target in self.outputs else 127,
                  76: 127 * bool(row.get('mute')), 77: 127 * bool(row.get('dim')),
                  72: max(0, min(127, round((db + 96) * 127 / 96))) if row else 0}
        if row:
            values[82] = round(db) + 97
        return values

    def toggle_sum(self):
        if not self.row or 'sum' not in self.row:
            return None
        return {'set': self.target, 'sum': not self.row['sum']}

    def change(self, event):
        status, key, value = event
        if status == 144 and value and 36 <= key <= 38:
            output = self.outputs[key - 36]
            return {'active': output} if output else None
        if not self.row:
            return None
        patch = {'set': self.target}
        if status == 176 and key == 40:
            # Reject a stale absolute position after power-up or a set change.
            if value - 97 - self.row['levelDb'] > 6:
                return None
            patch['levelDb'] = max(-96, min(0, value - 97))
        elif status == 144 and value and key == 39:
            patch['dim'] = not self.row['dim']
        elif status == 144 and value and 32 <= key <= 35 and self.inputs[key - 32]:
            src = self.inputs[key - 32]
            if self.row.get('sum'):
                patch['select'] = {src: src not in self.selected}
            else:
                patch['source'] = src
        elif status == 177 and key == 40 and value in (0, 1):
            patch['mute'] = not self.row['mute']
        else:
            return None
        return patch


def devices():
    for port in Path('/sys/class/sound').glob('midiC*D0'):
        card = port.name.split('C')[1].split('D')[0]
        product = Path('/sys/class/sound/card' + card + '/device/../product')
        try:
            if (product.read_text().strip() == 'Grid' and
                    (product.parent / 'idVendor').read_text().strip() == '303a' and
                    (product.parent / 'idProduct').read_text().strip() == '8123'):
                yield Path('/dev/snd') / port.name
        except OSError:
            continue


def session(fd, stop, snapshot, apply, trace=False, enabled=lambda: True, dim_hold=DIM_HOLD_SECONDS):
    parser = messages()
    next(parser)
    previous = {}
    labels = None
    refresh = rename = echo = 0
    surface = None
    dim_down = None
    dim_held = False
    while not stop.is_set() and enabled():
        readable, _, _ = select.select([fd], [], [], 0.08)
        events = []
        if readable:
            block = os.read(fd, 1024)
            if not block:
                return
            events = list(decode(parser, block))
            if trace:
                print('MIDI', list(block), flush=True)
        current = snapshot()
        now = time.monotonic()
        if current is None:
            if surface is not None or now >= refresh:
                os.write(fd, cc(79, 0) + cc(72, 0))
                refresh = now + 1
            previous, labels, surface = {}, None, None
            dim_down, dim_held = None, False
            continue
        if not surface or surface.target != current.target:
            echo = 0
            previous.clear()
            dim_down, dim_held = None, False
        else:
            same_labels = surface.labels == current.labels
            # Coalesce an encoder burst, keeping button presses in order.
            for i, event in enumerate(events):
                if event[:2] == (176, 40) and i + 1 < len(events) and events[i+1][:2] == event[:2]:
                    continue
                status, key, value = event
                if key == 39 and status in (128, 144):
                    if status == 144 and value:
                        if same_labels and current.row and dim_down is None:
                            dim_down = now
                            dim_held = False
                    elif dim_down is not None:
                        held = dim_held
                        elapsed = now - dim_down
                        dim_down, dim_held = None, False
                        if not held and not trace:
                            patch = (current.toggle_sum() if elapsed >= dim_hold
                                     else current.change((144, 39, 1)))
                            if patch:
                                apply(patch)
                    continue
                if not same_labels:
                    continue
                patch = current.change(event)
                if patch and not trace:
                    apply(patch)
                    if 'levelDb' in patch:
                        echo = now + 0.35
                    if 'active' in patch:
                        dim_down, dim_held = None, False
                        break
        if dim_down is not None and not dim_held and now - dim_down >= dim_hold:
            dim_held = True
            patch = current.toggle_sum()
            if patch and not trace:
                apply(patch)
        surface = current
        packet = bytearray()
        if labels != current.labels or now >= rename:
            labels = current.labels
            packet.extend(names(labels[0], 0) + names(labels[1], 8))
            rename = now + 30
            refresh = 0
        values = current.feedback()
        for key, value in values.items():
            if key == 82 and now < echo:
                previous.pop(key, None)
                continue
            if now >= refresh or previous.get(key) != value or (key == 72 and packet):
                packet.extend(cc(key, value))
                previous[key] = value
                if key == 70:
                    previous.pop(83, None)
        if now >= refresh:
            refresh = now + 1
        if packet and os.write(fd, packet) != len(packet):
            raise OSError('short Grid write')


def run(stop, snapshot, apply, enabled):
    while not stop.is_set():
        try:
            if not enabled():
                stop.wait(2)
                continue
            for device in devices():
                fd = os.open(device, os.O_RDWR | os.O_NONBLOCK)
                try:
                    session(fd, stop, snapshot, apply, enabled=enabled)
                finally:
                    os.close(fd)
                break
        except Exception:
            logging.exception('Grid disconnected or unavailable')
        stop.wait(2)
