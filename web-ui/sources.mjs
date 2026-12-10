// Control Room sources (preset model v4): what the monitor can listen to. A
// source is a run of channels of one physical input (the computer's USB
// playback or the Dante receive side) laid onto the 16-wide programme the rest
// of the preset works in. Pure: no hardware, no other module of the page.

/** Programme slots by index. The same order as PROGRAMME in the compiler's
 *  bridge-artifact.mjs (sources.test.mjs holds the two together). */
export const PROGRAMME = Object.freeze(['L', 'R', 'C', 'LFE', 'Ls', 'Rs', 'Lrs', 'Rrs',
  'Ltf', 'Rtf', 'Ltr', 'Rtr', 'Lw', 'Rw', 'Ltm', 'Rtm']);

export const SOURCE_LIMITS = Object.freeze({sources: 12, levelDb: [-60, 12], label: 64});
export const SOURCE_ID = /^[a-z][a-z0-9-]{0,31}$/;
export const SOURCE_DOMAINS = Object.freeze(['usb', 'dante']);
export const STRIP_TAPS = Object.freeze(['monitor', 'print']);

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

/** The io block of a preset: sixteen USB channels, 16 or 32 Dante each way. */
export function validateIo(io) {
  const fail = message => { throw new Error(message); };
  if (!io || typeof io !== 'object' || Array.isArray(io)) fail('Missing input and output widths');
  if (io.usb !== 16) fail('The computer side has 16 channels');
  if (![16, 32].includes(io.danteRx)) fail('Dante receive channels: expected 16 or 32');
  if (![16, 32].includes(io.danteTx)) fail('Dante transmit channels: expected 16 or 32');
  return io;
}

function validateStrip(strip, source, fail) {
  if (strip === null) return;
  const plain = v => v !== null && typeof v === 'object' && !Array.isArray(v);
  if (!plain(strip)) fail(`${source.label}: invalid input strip`);
  if (!STRIP_TAPS.includes(strip.tap)) fail(`${source.label}: an input strip taps monitor or print`);
  if (strip.tap === 'print' && source.from !== 'dante') fail(`${source.label}: only a Dante source can print its input strip`);
  if (typeof strip.bypass !== 'boolean') fail(`${source.label}: input strip bypass: expected on/off`);
  if (strip.link !== 'all') fail(`${source.label}: an input strip links all its channels`);
  for (const part of ['gate', 'eq', 'comp']) if (!plain(strip[part])) fail(`${source.label}: input strip ${part} is missing`);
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
