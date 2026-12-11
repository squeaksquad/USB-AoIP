// Control Room sources (preset model v4): what the monitor can listen to. A
// source is a run of channels of one physical input (the computer's USB
// playback or the Dante receive side) laid onto the 16-wide programme the rest
// of the preset works in. Pure: no hardware, no other module of the page.

import { STRIP_TAPS, validateStripSchema } from './strip.mjs';

/** Programme slots by index. The same order as PROGRAMME in the compiler's
 *  bridge-artifact.mjs (sources.test.mjs holds the two together). */
export const PROGRAMME = Object.freeze(['L', 'R', 'C', 'LFE', 'Ls', 'Rs', 'Lrs', 'Rrs',
  'Ltf', 'Rtf', 'Ltr', 'Rtr', 'Lw', 'Rw', 'Ltm', 'Rtm']);

export const SOURCE_LIMITS = Object.freeze({sources: 12, levelDb: [-60, 12], label: 64});
export const SOURCE_ID = /^[a-z][a-z0-9-]{0,31}$/;
export const SOURCE_DOMAINS = Object.freeze(['usb', 'dante']);
export { STRIP_TAPS };

const identity = slots => slots.map((dest, input) => [input, dest, 1]);
const layout = (label, rows) => Object.freeze({
  label, width: Math.max(...rows.map(row => row[0])) + 1,
  rows: Object.freeze(rows.map(([input, dest, gain]) => Object.freeze({input, dest, gain}))),
});
const range = (from, to) => Array.from({length: to - from + 1}, (_, i) => from + i);

/**
 * The standard layouts: {label, width, rows}. A row {input, dest, gain} sends
 * the source's channel `input` (0 is its first) to programme slot `dest` at
 * the linear gain `gain`. Rows come in channel order.
 *   1.0     mono on L and R, each 3.01 dB down, so a stereo set hears it
 *   1.0-c   mono on C
 *   5.1.4   5.1, then the four tops (the programme's Lrs and Rrs stay empty)
 *   9.1.6   Pro Tools' Dolby order: L R C LFE Lss Rss Lrs Rrs Lw Rw Ltf Rtf Ltm Rtm Ltr Rtr
 *   others  the programme's own order from L
 */
export const SOURCE_LAYOUTS = Object.freeze({
  '1.0': layout('Mono (L+R)', [[0, 0, Math.SQRT1_2], [0, 1, Math.SQRT1_2]]),
  '1.0-c': layout('Mono (C)', [[0, 2, 1]]),
  '2.0': layout('Stereo', identity(range(0, 1))),
  '5.1': layout('5.1', identity(range(0, 5))),
  '7.1': layout('7.1', identity(range(0, 7))),
  '5.1.4': layout('5.1.4', identity([...range(0, 5), ...range(8, 11)])),
  '7.1.4': layout('7.1.4', identity(range(0, 11))),
  '9.1.4': layout('9.1.4', identity(range(0, 13))),
  '9.1.6': layout('9.1.6', identity([...range(0, 7), 12, 13, 8, 9, 14, 15, 10, 11])),
  '16': layout('16 channels', identity(range(0, 15))),
});

/** The standard layouts in the order a list shows them (an object puts the key '16' first). */
export const SOURCE_LAYOUT_IDS = Object.freeze(['1.0', '1.0-c', '2.0', '5.1', '7.1', '5.1.4', '7.1.4', '9.1.4', '9.1.6', '16']);

/** The layout name a source with a `map` of its own may carry instead of a standard one. */
export const CUSTOM_LAYOUT = 'custom';

/** The physical widths: USB playback channels, Dante receive and transmit channels. */
export function defaultIo() {
  return {usb: 16, danteRx: 16, danteTx: 16};
}

/** The one source every preset had before v4: all sixteen USB channels, as they are. */
export function defaultSources() {
  return [{id: 'usb', label: 'Computer', from: 'usb', first: 0, width: 16, layout: '16', map: null, levelDb: 0, offered: null, strip: null}];
}

/**
 * True when the sources are that one default and nothing else, whatever its
 * label: the compiler then writes the monitor section it wrote before sources
 * existed, byte for byte.
 */
export function isDefaultUsbOnlySources(sources) {
  if (!Array.isArray(sources) || sources.length !== 1) return false;
  const s = sources[0];
  return Boolean(s) && s.id === 'usb' && s.from === 'usb' && s.first === 0 && s.width === 16 && s.layout === '16'
    && s.map === null && s.levelDb === 0 && s.offered === null && s.strip === null;
}

/** How many channels the source's side of the device has. */
export function domainWidth(from, io) {
  return from === 'usb' ? io.usb : io.danteRx;
}

/**
 * The source's mix rows, in channel order: [{dest, input, gain}], `input` the
 * channel within the source's side of the device (its `first` added), `dest`
 * the programme slot, `gain` linear with the source's level in it. A `map`
 * of the source's own replaces the layout's. With `io`, a source that does
 * not fit its side is refused.
 */
export function sourceRows(source, io = null) {
  if (io && source.first + source.width > domainWidth(source.from, io)) throw new Error(`${source.label}: its channels are beyond the ${source.from === 'usb' ? 'computer' : 'Dante'} inputs`);
  const level = 10 ** (source.levelDb / 20);
  if (source.map !== null && source.map !== undefined) {
    return source.map.flatMap((pairs, channel) => pairs.map(([dest, gainDb]) => ({dest, input: source.first + channel, gain: 10 ** (gainDb / 20) * level})));
  }
  const standard = SOURCE_LAYOUTS[source.layout];
  if (!standard) throw new Error(`Unknown source layout ${source.layout}`);
  return standard.rows.map(row => ({dest: row.dest, input: source.first + row.input, gain: row.gain * level}));
}

/** The USB return's width: the sixteen channels the computer records ("To the computer"). */
export const USB_RETURN_CHANNELS = 16;
export const DANTE_TX_CHANNELS = 16;

/** The USB return as it always was: USB n carries Dante receive channel n. */
export function identityReturn() {
  return Array.from({length: USB_RETURN_CHANNELS}, (_, i) => i);
}

/** Dante outputs as they always were: logical output n goes to Dante transmit channel n. */
export function identityDanteOut() {
  return Array.from({length: DANTE_TX_CHANNELS}, (_, i) => i);
}

/** Whether a USB return map is the identity (a missing map is). */
export function isIdentityReturn(map) {
  if (map === undefined || map === null) return true;
  return Array.isArray(map) && map.length === USB_RETURN_CHANNELS && map.every((v, i) => v === i);
}

/** Whether a Dante outputs map is the identity (a missing map is). */
export function isIdentityDanteOut(map) {
  if (map === undefined || map === null) return true;
  return Array.isArray(map) && map.length === DANTE_TX_CHANNELS && map.every((v, i) => v === i);
}

/** The USB return in force for an io block: its map, or the identity when it has none. */
export const usbReturnOf = io => (Array.isArray(io?.usbReturn) ? io.usbReturn : identityReturn());

/** The Dante outputs map in force for an io block: its map, or the identity when it has none. */
export const danteOutOf = io => (Array.isArray(io?.danteOut) ? io.danteOut : identityDanteOut());

/**
 * Remap a physical dante-playback meter bank through the Dante outputs map
 * (`io.danteOut`) so logical output `i` always shows its assigned Dante TX channel.
 */
export function outputMeters(bank, danteOut) {
  if (!Array.isArray(bank)) return null;
  if (isIdentityDanteOut(danteOut)) return bank.slice(0, DANTE_TX_CHANNELS);
  return Array.from({length: DANTE_TX_CHANNELS}, (_, i) => {
    const ch = danteOut[i];
    return Number.isInteger(ch) && ch >= 0 ? (bank[ch] ?? null) : null;
  });
}

/**
 * An io block made whole, in place, and returned: a missing usbReturn becomes
 * the identity; -1 (the owner's file's "off") becomes null; an entry at or
 * beyond io.danteRx / io.danteTx becomes null (the side it named is gone), and
 * duplicate danteOut targets become null. Entries that are not whole numbers
 * are left for validateIo to refuse.
 */
export function normalizeIo(io) {
  if (!io || typeof io !== 'object' || Array.isArray(io)) return io;
  if (io.usbReturn === undefined || io.usbReturn === null) {
    io.usbReturn = identityReturn();
  } else if (Array.isArray(io.usbReturn)) {
    const rxWidth = Number.isInteger(io.danteRx) ? io.danteRx : 16;
    io.usbReturn = io.usbReturn.map(v => (v === -1 || (Number.isInteger(v) && v >= rxWidth) ? null : v));
  }
  if (io.danteOut === null) {
    io.danteOut = identityDanteOut();
  } else if (Array.isArray(io.danteOut)) {
    const txWidth = Number.isInteger(io.danteTx) ? io.danteTx : 16;
    const seen = new Set();
    io.danteOut = io.danteOut.map(v => {
      if (v === -1 || (Number.isInteger(v) && v >= txWidth)) return null;
      if (Number.isInteger(v) && v >= 0) {
        if (seen.has(v)) return null;
        seen.add(v);
      }
      return v;
    });
  }
  return io;
}

/**
 * The io block of a preset: sixteen USB channels, 16 or 32 Dante each way,
 * optionally `usbReturn` (16 entries, null or 0..danteRx-1), and optionally
 * `danteOut` (16 entries, null or unique 0..danteTx-1).
 */
export function validateIo(io) {
  const fail = message => { throw new Error(message); };
  if (!io || typeof io !== 'object' || Array.isArray(io)) fail('Missing input and output widths');
  if (io.usb !== 16) fail('The computer side has 16 channels');
  if (![16, 32].includes(io.danteRx)) fail('Dante receive channels: expected 16 or 32');
  if (![16, 32].includes(io.danteTx)) fail('Dante transmit channels: expected 16 or 32');
  if (io.usbReturn !== undefined) {
    if (!Array.isArray(io.usbReturn) || io.usbReturn.length !== USB_RETURN_CHANNELS) fail(`The USB return needs ${USB_RETURN_CHANNELS} entries`);
    io.usbReturn.forEach((v, i) => {
      if (v !== null && (!Number.isInteger(v) || v < 0 || v >= io.danteRx)) fail(`USB ${i + 1}: expected off or Dante 1–${io.danteRx}`);
    });
  }
  if (io.danteOut !== undefined) {
    if (!Array.isArray(io.danteOut) || io.danteOut.length !== DANTE_TX_CHANNELS) fail(`The Dante outputs map needs ${DANTE_TX_CHANNELS} entries`);
    const seen = new Set();
    io.danteOut.forEach((v, i) => {
      if (v === null) return;
      if (!Number.isInteger(v) || v < 0 || v >= io.danteTx) fail(`Output ${i + 1}: expected off or Dante 1–${io.danteTx}`);
      if (seen.has(v)) fail(`Dante ${v + 1} cannot carry two outputs`);
      seen.add(v);
    });
  }
  return io;
}

/**
 * Point one USB return channel at a Dante receive channel (0-based) or null,
 * in place. A missing map starts from the identity.
 */
export function setUsbReturn(config, usb, dante) {
  if (!Number.isInteger(usb) || usb < 0 || usb >= USB_RETURN_CHANNELS) throw new Error('Unknown USB return channel');
  if (dante !== null && (!Number.isInteger(dante) || dante < 0 || dante >= config.io.danteRx)) throw new Error(`USB ${usb + 1}: expected off or Dante 1–${config.io.danteRx}`);
  const map = [...usbReturnOf(config.io)];
  map[usb] = dante;
  config.io.usbReturn = map;
  return config;
}

/** The USB return back to Dante 1–16, in place. */
export function resetUsbReturn(config) {
  config.io.usbReturn = identityReturn();
  return config;
}

/**
 * Point one logical device output (0-based) at a Dante transmit channel
 * (0-based) or null, in place. Picking a channel already in use swaps the two
 * rows so two outputs never collide on the same Dante transmit slot.
 */
export function setDanteOut(config, out, dante) {
  if (!Number.isInteger(out) || out < 0 || out >= DANTE_TX_CHANNELS) throw new Error('Unknown output channel');
  if (dante !== null && (!Number.isInteger(dante) || dante < 0 || dante >= config.io.danteTx)) {
    throw new Error(`Output ${out + 1}: expected off or Dante 1–${config.io.danteTx}`);
  }
  const map = [...danteOutOf(config.io)];
  if (dante !== null) {
    const other = map.indexOf(dante);
    if (other >= 0 && other !== out) map[other] = map[out];
  }
  map[out] = dante;
  config.io.danteOut = map;
  return config;
}

/** Dante outputs back to 1–16, in place. */
export function resetDanteOut(config) {
  config.io.danteOut = identityDanteOut();
  return config;
}

/**
 * The Dante receive width of the preset (16 or 32), in place. The USB return
 * loses entries the narrower side no longer has; a source beyond it is
 * refused by validateSources, so the caller's edit is put back.
 */
export function setDanteRx(config, width) {
  if (![16, 32].includes(width)) throw new Error('Dante receive channels: expected 16 or 32');
  config.io = normalizeIo({...config.io, usbReturn: [...usbReturnOf(config.io)], danteRx: width});
  return config;
}

/**
 * The Dante transmit width of the preset (16 or 32), in place. Dante outputs
 * mapped past a narrowed transmit width become off.
 */
export function setDanteTx(config, width) {
  if (![16, 32].includes(width)) throw new Error('Dante transmit channels: expected 16 or 32');
  const hadReturn = config.io.usbReturn !== undefined;
  config.io = normalizeIo({...config.io, danteOut: [...danteOutOf(config.io)], danteTx: width});
  if (!hadReturn) delete config.io.usbReturn;
  return config;
}

function validateStrip(strip, source, fail) {
  validateStripSchema(strip, source, fail);
}

/**
 * The sources of a preset, checked against its widths (`io`) and its buses.
 * Throws with the reason; returns the sources.
 *   map      null, or one entry per channel: [[programme slot, gain dB], ...],
 *            0 to 16 distinct slots each; the layout is then a standard name
 *            of that width or 'custom'
 *   offered  null (every bus), or the ids of the buses that may listen to it
 *   strip    reserved for the input processing: null, or {tap, bypass, link,
 *            gate, eq, comp}; only a Dante source prints, and no Dante channel
 *            is printed by two sources
 */
export function validateSources(sources, io, buses) {
  const fail = message => { throw new Error(message); };
  validateIo(io);
  if (!Array.isArray(sources) || sources.length < 1 || sources.length > SOURCE_LIMITS.sources) fail(`Expected 1–${SOURCE_LIMITS.sources} sources`);
  const busIds = new Set((buses || []).map(bus => bus.id));
  const ids = new Set(), printed = new Map();
  const whole = (v, min, max, label) => { if (!Number.isInteger(v) || v < min || v > max) fail(`${label}: expected a whole number ${min}–${max}`); };
  sources.forEach((source, n) => {
    if (!source || typeof source !== 'object') fail(`Invalid source at ${n}`);
    if (typeof source.id !== 'string' || !SOURCE_ID.test(source.id) || ids.has(source.id)) fail(`Invalid or duplicate source ID at ${n}`);
    ids.add(source.id);
    if (typeof source.label !== 'string' || !source.label.trim() || source.label.length > SOURCE_LIMITS.label) fail('Labels must contain 1–64 characters');
    if (!SOURCE_DOMAINS.includes(source.from)) fail(`${source.label}: a source comes from usb or dante`);
    const side = domainWidth(source.from, io);
    whole(source.first, 0, side - 1, `${source.label}: first channel`);
    whole(source.width, 1, side, `${source.label}: width`);
    if (source.first + source.width > side) fail(`${source.label}: channels ${source.first + 1}–${source.first + source.width} are beyond the ${side} ${source.from === 'usb' ? 'computer' : 'Dante'} inputs`);
    const standard = Object.hasOwn(SOURCE_LAYOUTS, source.layout) ? SOURCE_LAYOUTS[source.layout] : null;
    if (source.map === null) {
      if (!standard) fail(`${source.label}: unknown layout`);
      if (standard.width !== source.width) fail(`${source.label}: layout ${source.layout} has ${standard.width} channels, not ${source.width}`);
    } else {
      if (!standard && source.layout !== CUSTOM_LAYOUT) fail(`${source.label}: unknown layout`);
      if (!Array.isArray(source.map) || source.map.length !== source.width) fail(`${source.label}: its map needs one entry per channel`);
      source.map.forEach((pairs, channel) => {
        if (!Array.isArray(pairs) || pairs.length > PROGRAMME.length) fail(`${source.label}: invalid map for channel ${channel + 1}`);
        const slots = new Set();
        pairs.forEach(pair => {
          if (!Array.isArray(pair) || pair.length !== 2) fail(`${source.label}: invalid map for channel ${channel + 1}`);
          const [dest, gainDb] = pair;
          if (!Number.isInteger(dest) || dest < 0 || dest >= PROGRAMME.length || slots.has(dest)) fail(`${source.label}: channel ${channel + 1} maps to an invalid or repeated programme channel`);
          slots.add(dest);
          if (typeof gainDb !== 'number' || !Number.isFinite(gainDb) || gainDb < -60 || gainDb > 12) fail(`${source.label}: map gain: expected -60–12`);
        });
      });
    }
    const [low, high] = SOURCE_LIMITS.levelDb;
    if (typeof source.levelDb !== 'number' || !Number.isFinite(source.levelDb) || source.levelDb < low || source.levelDb > high) fail(`${source.label}: level: expected ${low}–${high}`);
    if (source.offered !== null) {
      if (!Array.isArray(source.offered) || new Set(source.offered).size !== source.offered.length) fail(`${source.label}: invalid list of buses it is offered to`);
      for (const id of source.offered) if (typeof id !== 'string' || !busIds.has(id)) fail(`${source.label}: offered to an unknown bus`);
    }
    if (source.strip === undefined) fail(`${source.label}: invalid input strip`);
    validateStrip(source.strip, source, fail);
    if (source.strip?.tap === 'print') {
      for (let channel = source.first; channel < source.first + source.width; channel += 1) {
        if (printed.has(channel)) fail(`${source.label}: Dante input ${channel + 1} is already printed by ${printed.get(channel)}`);
        printed.set(channel, source.label);
      }
    }
  });
  return sources;
}

/**
 * Add a source to the preset, in place; returns it. `spec` gives `from` and
 * `layout` (or `map` with `width`), and may give `id`, `label`, `first`,
 * `levelDb` and `offered`; the id is made from the label when not given, and
 * made distinct. Refused, with the preset untouched, when the result would
 * not validate.
 */
export function addSource(config, spec = {}) {
  const sources = config.sources || [];
  if (sources.length >= SOURCE_LIMITS.sources) throw new Error(`A preset has at most ${SOURCE_LIMITS.sources} sources`);
  const from = spec.from ?? 'usb', map = spec.map ?? null;
  const layoutId = spec.layout ?? (map ? CUSTOM_LAYOUT : '2.0');
  const standard = Object.hasOwn(SOURCE_LAYOUTS, layoutId) ? SOURCE_LAYOUTS[layoutId] : null;
  if (!standard && !(map && layoutId === CUSTOM_LAYOUT)) throw new Error(`Unknown source layout ${layoutId}`);
  const label = spec.label ?? (from === 'usb' ? 'Computer' : 'Dante') + ` ${standard ? standard.label : 'source'}`;
  let id = spec.id;
  if (id === undefined) {
    const stem = (String(label).toLowerCase().replace(/[^a-z0-9]+/g, '-').replace(/^[^a-z]+|-+$/g, '').slice(0, 28).replace(/-+$/, '')) || 'source';
    id = stem;
    for (let n = 2; sources.some(source => source.id === id); n += 1) id = `${stem}-${n}`;
  }
  const source = {
    id, label, from, first: spec.first ?? 0, width: spec.width ?? (map ? map.length : standard?.width),
    layout: layoutId, map: map ? structuredClone(map) : null, levelDb: spec.levelDb ?? 0,
    offered: spec.offered ? [...spec.offered] : null, strip: spec.strip ? structuredClone(spec.strip) : null,
  };
  validateSources([...sources, source], config.io, config.buses);
  config.sources = [...sources, source];
  return source;
}

/** Remove a source from the preset, in place. The last one stays: a preset has something to listen to. */
export function removeSource(config, id) {
  const sources = config.sources || [];
  if (!sources.some(source => source.id === id)) throw new Error('Unknown source');
  if (sources.length === 1) throw new Error('A preset keeps at least one source');
  config.sources = sources.filter(source => source.id !== id);
  return config;
}

/**
 * The coherent bound of sources playing together, dB: 20 log10 of the sum of
 * their linear gains, as if every one carried the same full-scale signal.
 * `active` is one entry per source that plays: its total gain in dB (the
 * preset's level, the Control Room's trim and cue added), as a number or as
 * {gainDb}. Nothing playing is -Infinity; one source at 0 dB is 0.
 */
export function sourceHeadroomDb(active) {
  let sum = 0;
  for (const entry of active || []) {
    const gainDb = typeof entry === 'number' ? entry : entry?.gainDb;
    if (typeof gainDb !== 'number' || Number.isNaN(gainDb)) throw new Error('Expected a gain in dB for every playing source');
    sum += 10 ** (gainDb / 20);
  }
  return sum ? 20 * Math.log10(sum) : -Infinity;
}

// ------------------------------------------------------- editing (the page)

const find = (config, id) => {
  const source = (config.sources || []).find(s => s.id === id);
  if (!source) throw new Error('Unknown source');
  return source;
};

/** The first channels a source of `width` may start on, on its side of the device (0-based). */
export function firstChoices(from, width, io) {
  const side = domainWidth(from, io);
  return Array.from({length: Math.max(0, side - width + 1)}, (_, first) => first);
}

/** A source's channels in words, 1-based: "1–2", "9". */
export const channelSpan = (first, width) => `${first + 1}${width > 1 ? `–${first + width}` : ''}`;

/**
 * Give a source a standard layout, in place: its width becomes the layout's,
 * a map of its own goes, and it moves down when it would no longer fit its
 * side of the device.
 */
export function setSourceLayout(config, id, layoutId) {
  const source = find(config, id);
  const standard = Object.hasOwn(SOURCE_LAYOUTS, layoutId) ? SOURCE_LAYOUTS[layoutId] : null;
  if (!standard) throw new Error(`Unknown source layout ${layoutId}`);
  const side = domainWidth(source.from, config.io);
  if (standard.width > side) throw new Error(`${source.label}: ${standard.label} needs ${standard.width} channels; that side has ${side}`);
  source.layout = layoutId; source.width = standard.width; source.map = null;
  source.first = Math.min(source.first, side - standard.width);
  return config;
}

/** Move a source to the other side of the device, in place, keeping its first channel when it fits. */
export function setSourceFrom(config, id, from) {
  const source = find(config, id);
  if (!SOURCE_DOMAINS.includes(from)) throw new Error('A source comes from usb or dante');
  const side = domainWidth(from, config.io);
  if (source.width > side) throw new Error(`${source.label}: its ${source.width} channels do not fit that side`);
  source.from = from;
  source.first = Math.min(source.first, side - source.width);
  // Only a Dante source prints its input strip.
  if (from !== 'dante' && source.strip?.tap === 'print') source.strip = {...source.strip, tap: 'monitor'};
  return config;
}

/**
 * Offer a source to a bus or stop offering it, in place. Offered to every
 * bus is stored as null, so a bus added later is offered it too.
 */
export function setSourceOffered(config, id, busId, on) {
  const source = find(config, id);
  const all = (config.buses || []).map(bus => bus.id);
  if (!all.includes(busId)) throw new Error('Unknown bus');
  const now = new Set(source.offered === null ? all : source.offered);
  if (on) now.add(busId); else now.delete(busId);
  const next = all.filter(bus => now.has(bus));
  source.offered = next.length === all.length ? null : next;
  return config;
}

/** Whether a source is offered to a bus. */
export const sourceOffered = (source, busId) => source.offered === null || source.offered.includes(busId);

/**
 * Sources that listen to Dante inputs 1–16, as [{id, label, span}]. On a rig
 * where the device's own outputs come back on those inputs (a digital loop),
 * such a source carries the computer's audio a few milliseconds late:
 * summed with the computer it comb-filters, and at unity it can feed back.
 * The page cannot see the cabling, so this is a reminder, never a refusal.
 */
export function loopbackRisks(sources, loopChannels = 16) {
  return (sources || []).filter(s => s.from === 'dante' && s.first < loopChannels)
    .map(s => ({id: s.id, label: s.label, span: channelSpan(s.first, Math.min(s.width, loopChannels - s.first))}));
}

/**
 * The loudest channel of a source in a bank of meters of its side
 * ([{peak}], as wide as the tap), dB; null when the bank is missing or does
 * not reach the source's channels.
 */
export function sourcePeakDb(bank, first, width) {
  if (!Array.isArray(bank) || first + width > bank.length) return null;
  let peak = -Infinity;
  for (let i = first; i < first + width; i += 1) if (Number.isFinite(bank[i]?.peak)) peak = Math.max(peak, bank[i].peak);
  return peak;
}

/**
 * A source's level readout from its input peak and the gain it is given
 * (the preset's level, or the Control Room's trim): {peakDb, text, over}.
 * `text` says the peak after the gain and the room left to full scale;
 * `over` when the gain takes the peak above it.
 */
export function sourceReadout(peakDb, gainDb = 0, floorDb = -60) {
  if (peakDb === null || !Number.isFinite(peakDb) || peakDb <= floorDb) return {peakDb: null, text: 'No signal', over: false};
  const at = Math.round((peakDb + gainDb) * 10) / 10 + 0;
  const words = value => `${value < 0 ? '−' : value > 0 ? '+' : ''}${Math.abs(value).toFixed(1)} dB`;
  return at > 0 ? {peakDb: at, text: `Peak ${words(at)} · over by ${Math.abs(at).toFixed(1)} dB`, over: true}
    : {peakDb: at, text: `Peak ${words(at)} · ${Math.abs(at).toFixed(1)} dB of headroom`, over: false};
}

/**
 * The most each bus could be handed if every source offered to it played at
 * once: [{id, label, sumDb, count}], sumDb the coherent bound of the preset
 * levels (-Infinity with nothing offered). A bound, not a measurement.
 */
export function offeredBounds(config) {
  return (config.buses || []).map(bus => {
    const offered = (config.sources || []).filter(source => sourceOffered(source, bus.id));
    return {id: bus.id, label: bus.label, count: offered.length, sumDb: sourceHeadroomDb(offered.map(source => source.levelDb))};
  });
}
