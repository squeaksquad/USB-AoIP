// Fixed-strip multi-channel input DSP model (Phase B).
//
// Pure ES module (no DOM, no hardware, flat in web-ui/). Defines the schema,
// studio defaults, normalization, strict validation, and frequency-response
// math for a source's input strip:
//   Gate/Expander -> 4-band Biquad EQ (bell/lowShelf/highShelf/highPass/lowPass) -> Compressor.

export const STRIP_BAND_COUNT = 4;
export const STRIP_TAPS = Object.freeze(['monitor', 'print']);
export const GATE_MODES = Object.freeze(['gate', 'expander']);
export const DETECTORS = Object.freeze(['peak', 'rms']);
export const STRIP_BAND_TYPES = Object.freeze(['bell', 'lowShelf', 'highShelf', 'highPass', 'lowPass']);

export const STRIP_LIMITS = Object.freeze({
  gate: Object.freeze({
    thresholdDb: Object.freeze([-80, 0]),
    ratio: Object.freeze([1, 20]),
    rangeDb: Object.freeze([0, 80]),
    attackMs: Object.freeze([0.1, 100]),
    holdMs: Object.freeze([0, 500]),
    releaseMs: Object.freeze([5, 2000]),
  }),
  eq: Object.freeze({
    frequency: Object.freeze([20, 20000]),
    gainDb: Object.freeze([-18, 18]),
    q: Object.freeze([0.3, 12]),
  }),
  comp: Object.freeze({
    thresholdDb: Object.freeze([-60, 0]),
    ratio: Object.freeze([1, 20]),
    kneeDb: Object.freeze([0, 24]),
    attackMs: Object.freeze([0.1, 100]),
    releaseMs: Object.freeze([10, 2000]),
    makeupDb: Object.freeze([-12, 24]),
  }),
});

/** Fresh default 4-band EQ (HPF + 2 bells + high shelf, all off / flat). */
export function defaultStripBands() {
  return [
    {enabled: false, type: 'highPass', frequency: 80, gainDb: 0, q: 0.707},
    {enabled: false, type: 'bell', frequency: 250, gainDb: 0, q: 1.0},
    {enabled: false, type: 'bell', frequency: 2500, gainDb: 0, q: 1.0},
    {enabled: false, type: 'highShelf', frequency: 8000, gainDb: 0, q: 0.707},
  ];
}

/** Fresh default input strip for a source (`tap` is 'monitor' or 'print'). */
export function defaultStrip(tap = 'monitor') {
  return {
    tap,
    bypass: false,
    link: 'all',
    gate: {
      enabled: false,
      mode: 'expander',
      thresholdDb: -40,
      ratio: 4,
      rangeDb: 40,
      attackMs: 1,
      holdMs: 50,
      releaseMs: 150,
      detector: 'peak',
    },
    eq: {
      enabled: false,
      bands: defaultStripBands(),
    },
    comp: {
      enabled: false,
      thresholdDb: -18,
      ratio: 4,
      kneeDb: 6,
      attackMs: 10,
      releaseMs: 100,
      makeupDb: 0,
      detector: 'peak',
    },
  };
}

const isPlain = v => v !== null && typeof v === 'object' && !Array.isArray(v);

/**
 * Fill missing fields on an older/partial v4 strip object with defaults.
 * Returns null if `raw` is null/undefined; leaves invalid types untouched so
 * validation still catches them.
 */
export function normalizeStrip(raw) {
  if (raw === null || raw === undefined) return null;
  if (!isPlain(raw)) return raw;
  const base = defaultStrip(raw.tap ?? 'monitor');
  const gate = isPlain(raw.gate) ? {...base.gate, ...raw.gate} : raw.gate;
  const comp = isPlain(raw.comp) ? {...base.comp, ...raw.comp} : raw.comp;
  let eq = raw.eq;
  if (isPlain(raw.eq)) {
    const srcBands = Array.isArray(raw.eq.bands) ? raw.eq.bands : [];
    const bands = base.eq.bands.map((def, i) => (isPlain(srcBands[i]) ? {...def, ...srcBands[i]} : def));
    eq = {enabled: raw.eq.enabled ?? false, bands};
  }
  return {
    tap: raw.tap ?? base.tap,
    bypass: raw.bypass ?? base.bypass,
    link: raw.link ?? base.link,
    gate,
    eq,
    comp,
  };
}

/** Whether an EQ band contributes unity (off, or a bell/shelf at 0 dB gain). */
export function stripBandIsUnity(band) {
  if (!band.enabled) return true;
  if (band.type === 'highPass' || band.type === 'lowPass') return false;
  return band.gainDb === 0;
}

/**
 * Strict validation of a source's `strip` field (shared by model.mjs,
 * sources.mjs, and the compiler). Calls `fail(msg)` on any violation.
 */
export function validateStripSchema(strip, source, fail) {
  if (strip === null) return;
  const label = source?.label || source?.id || 'Source';
  if (!isPlain(strip)) fail(`${label}: invalid input strip`);
  if (!STRIP_TAPS.includes(strip.tap)) fail(`${label}: an input strip taps monitor or print`);
  if (strip.tap === 'print' && source.from !== 'dante') fail(`${label}: only a Dante source can print its input strip`);
  if (typeof strip.bypass !== 'boolean') fail(`${label}: input strip bypass: expected on/off`);
  if (strip.link !== 'all') fail(`${label}: an input strip links all its channels`);
  for (const part of ['gate', 'eq', 'comp']) {
    if (!isPlain(strip[part])) fail(`${label}: input strip ${part} is missing`);
  }

  const num = (v, [lo, hi], name) => {
    if (typeof v !== 'number' || !Number.isFinite(v) || v < lo || v > hi) {
      fail(`${label}: ${name}: expected ${lo}–${hi}`);
    }
  };
  const bool = (v, name) => {
    if (typeof v !== 'boolean') fail(`${label}: ${name}: expected on/off`);
  };

  // Gate
  const g = strip.gate;
  bool(g.enabled, 'gate enabled');
  if (!GATE_MODES.includes(g.mode)) fail(`${label}: gate mode must be gate or expander`);
  if (!DETECTORS.includes(g.detector)) fail(`${label}: gate detector must be peak or rms`);
  num(g.thresholdDb, STRIP_LIMITS.gate.thresholdDb, 'gate threshold');
  num(g.ratio, STRIP_LIMITS.gate.ratio, 'gate ratio');
  num(g.rangeDb, STRIP_LIMITS.gate.rangeDb, 'gate range');
  num(g.attackMs, STRIP_LIMITS.gate.attackMs, 'gate attack');
  num(g.holdMs, STRIP_LIMITS.gate.holdMs, 'gate hold');
  num(g.releaseMs, STRIP_LIMITS.gate.releaseMs, 'gate release');

  // 4-band EQ
  const e = strip.eq;
  bool(e.enabled, 'EQ enabled');
  if (!Array.isArray(e.bands) || e.bands.length !== STRIP_BAND_COUNT) {
    fail(`${label}: input strip EQ must have ${STRIP_BAND_COUNT} bands`);
  }
  e.bands.forEach((band, idx) => {
    const tag = `EQ band ${idx + 1}`;
    if (!isPlain(band)) fail(`${label}: invalid ${tag}`);
    bool(band.enabled, `${tag} enabled`);
    if (!STRIP_BAND_TYPES.includes(band.type)) fail(`${label}: ${tag} unknown type ${band.type}`);
    num(band.frequency, STRIP_LIMITS.eq.frequency, `${tag} frequency`);
    num(band.gainDb, STRIP_LIMITS.eq.gainDb, `${tag} gain`);
    num(band.q, STRIP_LIMITS.eq.q, `${tag} Q`);
  });

  // Compressor
  const c = strip.comp;
  bool(c.enabled, 'comp enabled');
  if (!DETECTORS.includes(c.detector)) fail(`${label}: comp detector must be peak or rms`);
  num(c.thresholdDb, STRIP_LIMITS.comp.thresholdDb, 'comp threshold');
  num(c.ratio, STRIP_LIMITS.comp.ratio, 'comp ratio');
  num(c.kneeDb, STRIP_LIMITS.comp.kneeDb, 'comp knee');
  num(c.attackMs, STRIP_LIMITS.comp.attackMs, 'comp attack');
  num(c.releaseMs, STRIP_LIMITS.comp.releaseMs, 'comp release');
  num(c.makeupDb, STRIP_LIMITS.comp.makeupDb, 'comp makeup');
}

/** Frequency response |H(f)| in dB for one strip EQ band (matches coefficients.mjs). */
export function stripBandResponseDb(band, frequency, rate = 48000) {
  if (stripBandIsUnity(band)) return 0;
  const A = 10 ** (band.gainDb / 40);
  const w0 = 2 * Math.PI * band.frequency / rate;
  const c = Math.cos(w0);
  const alpha = Math.sin(w0) / (2 * band.q);
  const t = 2 * Math.sqrt(A) * alpha;
  let b0, b1, b2, a0, a1, a2;
  if (band.type === 'lowShelf') {
    b0 = A * ((A + 1) - (A - 1) * c + t);
    b1 = 2 * A * ((A - 1) - (A + 1) * c);
    b2 = A * ((A + 1) - (A - 1) * c - t);
    a0 = (A + 1) + (A - 1) * c + t;
    a1 = -2 * ((A - 1) + (A + 1) * c);
    a2 = (A + 1) + (A - 1) * c - t;
  } else if (band.type === 'highShelf') {
    b0 = A * ((A + 1) + (A - 1) * c + t);
    b1 = -2 * A * ((A - 1) + (A + 1) * c);
    b2 = A * ((A + 1) + (A - 1) * c - t);
    a0 = (A + 1) - (A - 1) * c + t;
    a1 = 2 * ((A - 1) - (A + 1) * c);
    a2 = (A + 1) - (A - 1) * c - t;
  } else if (band.type === 'lowPass') {
    b0 = (1 - c) / 2; b1 = 1 - c; b2 = (1 - c) / 2;
    a0 = 1 + alpha; a1 = -2 * c; a2 = 1 - alpha;
  } else if (band.type === 'highPass') {
    b0 = (1 + c) / 2; b1 = -(1 + c); b2 = (1 + c) / 2;
    a0 = 1 + alpha; a1 = -2 * c; a2 = 1 - alpha;
  } else {
    b0 = 1 + alpha * A; b1 = -2 * c; b2 = 1 - alpha * A;
    a0 = 1 + alpha / A; a1 = -2 * c; a2 = 1 - alpha / A;
  }
  const w = 2 * Math.PI * frequency / rate;
  const cos1 = Math.cos(w), sin1 = Math.sin(w);
  const cos2 = Math.cos(2 * w), sin2 = Math.sin(2 * w);
  const nr = b0 + b1 * cos1 + b2 * cos2, ni = b1 * sin1 + b2 * sin2;
  const dr = a0 + a1 * cos1 + a2 * cos2, di = a1 * sin1 + a2 * sin2;
  const magSq = (nr * nr + ni * ni) / Math.max(dr * dr + di * di, 1e-30);
  return 10 * Math.log10(Math.max(magSq, 1e-12));
}

/** Combined 4-band strip EQ magnitude response in dB at `frequency`. */
export function stripEqResponseDb(eq, frequency, rate = 48000) {
  if (!eq || !eq.enabled) return 0;
  let total = 0;
  for (const band of eq.bands) total += stripBandResponseDb(band, frequency, rate);
  return total;
}

// ------------------------------------------------ UI helpers & budget estimate

// Kept identical to CPU_MODEL in dsp-compiler/budget.mjs (strip.test.mjs pins
// the two together so the Sources tab readout never drifts from the compiler).
export const STRIP_BUDGET_MODEL = Object.freeze({
  ceilingUs: 150.0,
  baseUs48k: 3.5,
  biquadUs48k: 0.036,
  sourceRowUs48k: 0.055,
  stripFixedUs48k: 1.55,
  stripChUs48k: 0.92,
  printChExtraUs48k: 0.12,
});

const round2 = n => Math.round(n * 100) / 100;

/**
 * Synchronous CPU budget estimate for the Sources tab UI (us per 1 ms block).
 * Approximates fixed-shape output+branch biquads from the preset directly and
 * counts every configured strip at its worst-case active cost (matching
 * dsp-compiler/budget.mjs).
 */
export function estimateConfigBudget(config, rate = 48000) {
  const m = STRIP_BUDGET_MODEL;
  const scale = rate / 48000;
  const outputs = (config?.outputs || []).filter(o => o.role !== 'unused');
  // Fixed-shape output EQ (16 bands/output) + ~28 crossover sections typical.
  const biquads = outputs.length * 16 + 28;
  const sources = config?.sources || [];
  const buses = config?.buses || [];
  let sourceMixRows = 0;
  for (const s of sources) {
    const offeredCount = s.offered === null ? buses.length : s.offered.length;
    const rows = s.layout === '1.0' ? 2 : s.width;
    sourceMixRows += offeredCount * rows;
  }
  let stripsUs = 0;
  let activeStripsUs = 0;
  for (const s of sources) {
    if (!s.strip) continue;
    const chCost = m.stripChUs48k + (s.strip.tap === 'print' ? m.printChExtraUs48k : 0);
    const worst = (m.stripFixedUs48k + s.width * chCost) * scale;
    stripsUs += worst;
    if (!s.strip.bypass) activeStripsUs += worst;
  }
  const baseAndPipe = (m.baseUs48k + biquads * m.biquadUs48k + sourceMixRows * m.sourceRowUs48k) * scale;
  const totalUs = baseAndPipe + stripsUs;
  const activeUs = baseAndPipe + activeStripsUs;
  return {
    rate,
    ceilingUs: m.ceilingUs,
    totalUs: round2(totalUs),
    activeUs: round2(activeUs),
    pct: round2((totalUs / m.ceilingUs) * 100),
    overBudget: totalUs > m.ceilingUs,
    stripCount: sources.filter(s => Boolean(s.strip)).length,
  };
}

/** Add a default input strip to a source in place; returns the strip. */
export function addStripToSource(config, sourceId, tap = 'monitor') {
  const source = (config.sources || []).find(s => s.id === sourceId);
  if (!source) throw new Error('Unknown source');
  const chosenTap = tap === 'print' && source.from === 'dante' ? 'print' : 'monitor';
  source.strip = defaultStrip(chosenTap);
  return source.strip;
}

/** Remove the input strip from a source in place. */
export function removeStripFromSource(config, sourceId) {
  const source = (config.sources || []).find(s => s.id === sourceId);
  if (!source) throw new Error('Unknown source');
  source.strip = null;
  return config;
}

/** Switch a strip's tap ('monitor' or 'print'); refuses 'print' on USB sources. */
export function setStripTap(config, sourceId, tap) {
  const source = (config.sources || []).find(s => s.id === sourceId);
  if (!source || !source.strip) throw new Error('Source has no input strip');
  if (tap === 'print' && source.from !== 'dante') throw new Error('Only a Dante source can print its input strip');
  if (!STRIP_TAPS.includes(tap)) throw new Error('Unknown strip tap');
  source.strip.tap = tap;
  return source.strip;
}

/** Short human summary of a strip's active sections, for the source row button. */
export function stripSummaryText(strip) {
  if (!strip) return '';
  const tap = strip.tap === 'print' ? 'Print' : 'Monitor';
  if (strip.bypass) return `${tap} · Bypassed`;
  const parts = [];
  if (strip.gate?.enabled) parts.push(strip.gate.mode === 'gate' ? 'Gate' : 'Exp');
  if (strip.eq?.enabled) {
    const activeBands = (strip.eq.bands || []).filter(b => !stripBandIsUnity(b)).length;
    parts.push(activeBands ? `EQ (${activeBands})` : 'EQ');
  }
  if (strip.comp?.enabled) parts.push('Comp');
  return `${tap} · ${parts.length ? parts.join(' · ') : 'Flat'}`;
}

/** Map a negative gain-reduction reading in dB (0 .. -maxDb) to [0, 1] bar fill. */
export function grFraction(grDb, maxDb = 30) {
  if (typeof grDb !== 'number' || !Number.isFinite(grDb) || grDb >= 0) return 0;
  return Math.min(1, Math.max(0, -grDb / maxDb));
}

