// Input strip editor: the pure geometry and markup behind the Sources tab's
// channel-strip drawer (rotary knobs, gain-reduction meters, dynamics transfer
// curves and the interactive 4-band EQ graph).
//
// No DOM. view-sources.mjs draws with these; app.mjs patches the same SVG
// attributes in place while a knob or EQ handle is dragged, so the drawing and
// the live patch can never disagree. Every value lands in SVG geometry
// attributes (d, x1, y1, x2, y2, cx, cy, transform, y, height), never in a
// style attribute: the page's views stay free of inline styles.
import { STRIP_LIMITS, defaultStrip, defaultStripBands, stripBandResponseDb, stripEqResponseDb } from './strip.mjs';
import { esc, disabledAttr } from './ui.mjs';

const clamp = (v, lo, hi) => Math.min(hi, Math.max(lo, v));
const fx = n => Number(n.toFixed(2));
const roundTo = (v, dp) => { const m = 10 ** dp; return Math.round(v * m) / m; };

// ------------------------------------------------------------------ knobs

const L = STRIP_LIMITS, D = defaultStrip();
const spec = (label, unit, [min, max], scale, dp, def, extra = {}) => Object.freeze({label, unit, min, max, scale, dp, def, origin: min, ...extra});

/** Every knob of the strip, by the field name app.mjs's setField takes. */
export const STRIP_KNOBS = Object.freeze({
  'strip.gate.thresholdDb': spec('Threshold', 'dB', L.gate.thresholdDb, 'lin', 1, D.gate.thresholdDb),
  'strip.gate.ratio': spec('Ratio', ':1', L.gate.ratio, 'log', 1, D.gate.ratio),
  'strip.gate.rangeDb': spec('Range', 'dB', L.gate.rangeDb, 'lin', 1, D.gate.rangeDb),
  'strip.gate.attackMs': spec('Attack', 'ms', L.gate.attackMs, 'log', 1, D.gate.attackMs),
  'strip.gate.holdMs': spec('Hold', 'ms', L.gate.holdMs, 'lin', 0, D.gate.holdMs),
  'strip.gate.releaseMs': spec('Release', 'ms', L.gate.releaseMs, 'log', 0, D.gate.releaseMs),
  'strip.comp.thresholdDb': spec('Threshold', 'dB', L.comp.thresholdDb, 'lin', 1, D.comp.thresholdDb),
  'strip.comp.ratio': spec('Ratio', ':1', L.comp.ratio, 'log', 1, D.comp.ratio),
  'strip.comp.kneeDb': spec('Knee', 'dB', L.comp.kneeDb, 'lin', 1, D.comp.kneeDb),
  'strip.comp.attackMs': spec('Attack', 'ms', L.comp.attackMs, 'log', 1, D.comp.attackMs),
  'strip.comp.releaseMs': spec('Release', 'ms', L.comp.releaseMs, 'log', 0, D.comp.releaseMs),
  'strip.comp.makeupDb': spec('Makeup', 'dB', L.comp.makeupDb, 'lin', 1, D.comp.makeupDb, {origin: 0}),
  'strip.eq.frequency': spec('Freq', 'Hz', L.eq.frequency, 'log', 0, 1000),
  'strip.eq.gainDb': spec('Gain', 'dB', L.eq.gainDb, 'lin', 1, 0, {origin: 0}),
  'strip.eq.q': spec('Q', '', L.eq.q, 'log', 2, 0.707),
});

export const knobSpec = f => STRIP_KNOBS[f] || null;

/** Where a value sits on the knob's travel, 0..1. */
export function toFrac(s, v) {
  const x = clamp(v, s.min, s.max);
  return s.scale === 'log' ? Math.log(x / s.min) / Math.log(s.max / s.min) : (x - s.min) / (s.max - s.min);
}

/** The value at a place on the travel, clamped and rounded to the knob's step. */
export function fromFrac(s, frac) {
  const t = clamp(frac, 0, 1);
  const raw = s.scale === 'log' ? s.min * (s.max / s.min) ** t : s.min + t * (s.max - s.min);
  return clamp(roundTo(raw, s.dp), s.min, s.max);
}

/** The text in a knob's readout (plain, so the field parses it back). */
export function knobText(s, v) {
  return s.dp === 0 ? String(Math.round(v)) : v.toFixed(s.dp);
}

/** The default of a knob, per EQ band for the EQ's knobs. */
export function knobDefault(f, i) {
  if (f.startsWith('strip.eq.')) {
    const band = defaultStripBands()[Number(String(i).split(',')[1]) || 0];
    return band[f.slice(9)];
  }
  return knobSpec(f)?.def ?? 0;
}

export const KNOB = Object.freeze({size: 48, c: 24, r: 18, rp: 12});
const SWEEP = 270;

/** A point on the knob at a place on the travel (0 = lower left, 1 = lower right). */
function knobPoint(frac, r) {
  const a = (-135 + SWEEP * frac) * Math.PI / 180;
  return [KNOB.c + r * Math.sin(a), KNOB.c - r * Math.cos(a)];
}

/** An arc of the knob's ring between two places on the travel. */
export function arcPath(f0, f1, r = KNOB.r) {
  const a = Math.min(f0, f1), b = Math.max(f0, f1);
  const [x0, y0] = knobPoint(a, r);
  if (b - a < 1e-4) return `M${fx(x0)},${fx(y0)}`;
  const [x1, y1] = knobPoint(b, r);
  return `M${fx(x0)},${fx(y0)} A${r},${r} 0 ${(b - a) * SWEEP > 180 ? 1 : 0} 1 ${fx(x1)},${fx(y1)}`;
}

/** The moving parts of a knob at a value: the value arc and the pointer's tip. */
export function knobGeometry(s, v) {
  const frac = toFrac(s, v);
  const [x2, y2] = knobPoint(frac, KNOB.rp);
  const [dx, dy] = knobPoint(frac, KNOB.r);
  return {frac, arc: arcPath(toFrac(s, s.origin), frac), x2: fx(x2), y2: fx(y2), dotX: fx(dx), dotY: fx(dy)};
}

/**
 * A rotary knob. `f` / `i` are the field and index setField takes; the dial
 * carries them as data-sk / data-si (drag, wheel, arrows, double-click) and
 * the readout is an ordinary data-f text field. `off` draws it dimmed and
 * inert, with `badge` in place of the value.
 */
export function knobHtml({f, i, value, name = '', off = false, badge = ''}) {
  const s = knobSpec(f);
  const g = knobGeometry(s, value);
  const label = `${s.label}${name ? ` of ${name}` : ''}`;
  const dial = off
    ? '<span class="sk-dial" aria-hidden="true">'
    : `<span class="sk-dial" role="slider" tabindex="0" data-sk="${esc(f)}" data-si="${esc(i)}" aria-label="${esc(label)}" aria-valuemin="${s.min}" aria-valuemax="${s.max}" aria-valuenow="${value}" aria-valuetext="${esc(`${knobText(s, value)} ${s.unit}`.trim())}" title="Drag up or down (Shift: fine), scroll, arrow keys; double-click: default">`;
  return `<div class="sk${off ? ' is-off' : ''}">
    <span class="sk-label">${esc(s.label)}</span>
    ${dial}<svg viewBox="0 0 ${KNOB.size} ${KNOB.size}" width="${KNOB.size}" height="${KNOB.size}" aria-hidden="true" focusable="false">
      <path class="sk-track" d="${arcPath(0, 1)}"></path>
      <path class="sk-arc" d="${g.arc}"></path>
      <circle class="sk-cap" cx="${KNOB.c}" cy="${KNOB.c}" r="13"></circle>
      <line class="sk-ptr" x1="${KNOB.c}" y1="${KNOB.c}" x2="${g.x2}" y2="${g.y2}"></line>
      <circle class="sk-dot" cx="${g.dotX}" cy="${g.dotY}" r="2.2"></circle>
    </svg></span>
    ${off
    ? `<span class="sk-badge">${esc(badge)}</span>`
    : `<label class="sk-val"><input type="text" inputmode="${s.min < 0 ? 'text' : 'decimal'}" data-f="${esc(f)}" data-i="${esc(i)}" data-k="${esc(f)}:${esc(i)}" value="${esc(knobText(s, value))}" aria-label="${esc(label)}${s.unit ? `, ${esc(s.unit)}` : ''}" ${disabledAttr(false)}>${s.unit ? `<span aria-hidden="true">${esc(s.unit)}</span>` : ''}</label>`}
  </div>`;
}

/**
 * Where the value of a knob lives in a preset: the object and its key.
 * `i` is the source id, or "sourceId,band" for the EQ's knobs.
 */
export function stripField(config, f, i) {
  const [sid, bi] = String(i).split(',');
  const strip = config?.sources?.find(s => s.id === sid)?.strip;
  if (!strip) return null;
  const [, part, key] = f.split('.');
  if (part === 'eq') { const band = strip.eq.bands[Number(bi)]; return band ? {obj: band, key} : null; }
  if (part === 'gate' || part === 'comp') return {obj: strip[part], key};
  return null;
}

// ------------------------------------------------- gain-reduction meters

export const GR_METER = Object.freeze({w: 46, h: 128, top: 6, bar: 116, barX: 26, barW: 14});
export const GR_SCALES = Object.freeze({gate: Object.freeze([0, 6, 12, 24, 36]), comp: Object.freeze([0, 3, 6, 12, 20])});

/** The height of the reduction bar (drawn from the top down) for a reading in dB. */
export function grHeight(kind, grDb) {
  const max = GR_SCALES[kind].at(-1);
  if (typeof grDb !== 'number' || !Number.isFinite(grDb) || grDb >= 0) return 0;
  return fx(Math.min(1, -grDb / max) * GR_METER.bar);
}

export const grReadout = grDb => (typeof grDb === 'number' && grDb < -0.05 ? grDb.toFixed(1) : '0.0');

/** A vertical gain-reduction meter: blue for the gate, amber for the compressor. */
export function grMeterHtml(kind, id) {
  const m = GR_METER, max = GR_SCALES[kind].at(-1);
  const ticks = GR_SCALES[kind].map(db => {
    const y = fx(m.top + db / max * m.bar);
    return `<line class="grm-tick" x1="${m.barX - 4}" y1="${y}" x2="${m.barX}" y2="${y}"></line><text class="grm-lbl" x="${m.barX - 6}" y="${fx(y + 3)}">${db ? `-${db}` : '0'}</text>`;
  }).join('');
  return `<div class="grm grm-${kind}" role="img" aria-label="${kind === 'gate' ? 'Gate' : 'Compressor'} gain reduction">
    <span class="grm-title">GR</span>
    <svg viewBox="0 0 ${m.w} ${m.h}" width="${m.w}" height="${m.h}" aria-hidden="true" focusable="false">
      <rect class="grm-bg" x="${m.barX}" y="${m.top}" width="${m.barW}" height="${m.bar}" rx="2"></rect>
      <rect class="grm-fill" id="sgr-${kind}-${esc(id)}" x="${m.barX}" y="${m.top}" width="${m.barW}" height="0" rx="2"></rect>
      ${ticks}
    </svg>
    <span class="grm-num" id="sgrn-${kind}-${esc(id)}">0.0</span>
  </div>`;
}

// ------------------------------------------------- dynamics transfer curves

export const XFER = Object.freeze({size: 104, pad: 4});
const xferPos = (db, lo) => fx(XFER.pad + (1 - db / lo) * (XFER.size - 2 * XFER.pad));
const xferY = (db, lo) => fx(XFER.size - XFER.pad - (1 - clamp(db, lo, 0) / lo) * (XFER.size - 2 * XFER.pad));

/** Output level of the gate or expander for an input level, in dB. */
export function gateOut(g, input) {
  if (input >= g.thresholdDb) return input;
  if (g.mode === 'gate') return input - g.rangeDb;
  return Math.max(g.thresholdDb + (input - g.thresholdDb) * g.ratio, input - g.rangeDb);
}

/** Output level of the compressor (soft knee, makeup) for an input level, in dB. */
export function compOut(c, input) {
  const over = input - c.thresholdDb, w = c.kneeDb;
  let out;
  if (2 * over < -w) out = input;
  else if (w > 0 && 2 * Math.abs(over) <= w) out = input + (1 / c.ratio - 1) * ((over + w / 2) ** 2) / (2 * w);
  else out = c.thresholdDb + over / c.ratio;
  return out + c.makeupDb;
}

function xferPath(fn, lo) {
  const pts = [];
  for (let n = 0; n <= 80; n += 1) {
    const input = lo + (n / 80) * -lo;
    pts.push(`${n ? 'L' : 'M'}${xferPos(input, lo)},${xferY(fn(input), lo)}`);
  }
  return pts.join(' ');
}

export const GATE_XFER_LO = -80, COMP_XFER_LO = -60;

/** The moving parts of a transfer curve: the curve and the threshold marker's x. */
export function xferGeometry(kind, params) {
  const lo = kind === 'gate' ? GATE_XFER_LO : COMP_XFER_LO;
  const fn = kind === 'gate' ? x => gateOut(params, x) : x => compOut(params, x);
  return {curve: xferPath(fn, lo), tx: xferPos(params.thresholdDb, lo)};
}

/** A small transfer-curve readout (input across, output up, unity diagonal). */
export function xferHtml(kind, id, params) {
  const s = XFER.size, p = XFER.pad, g = xferGeometry(kind, params);
  const lo = kind === 'gate' ? GATE_XFER_LO : COMP_XFER_LO;
  const grid = [0.25, 0.5, 0.75].map(t => { const v = fx(p + t * (s - 2 * p)); return `<line class="xf-grid" x1="${v}" y1="${p}" x2="${v}" y2="${s - p}"></line><line class="xf-grid" x1="${p}" y1="${v}" x2="${s - p}" y2="${v}"></line>`; }).join('');
  return `<svg class="xf xf-${kind}" id="sxf-${kind}-${esc(id)}" viewBox="0 0 ${s} ${s}" role="img" aria-label="${kind === 'gate' ? 'Gate' : 'Compressor'} transfer curve, input ${lo} to 0 dB across, output up" focusable="false">
    <rect class="xf-bg" x="${p}" y="${p}" width="${s - 2 * p}" height="${s - 2 * p}" rx="3"></rect>
    ${grid}
    <line class="xf-unity" x1="${p}" y1="${s - p}" x2="${s - p}" y2="${p}"></line>
    <line class="xf-thr" data-xf="thr" x1="${g.tx}" y1="${p}" x2="${g.tx}" y2="${s - p}"></line>
    <path class="xf-curve" data-xf="curve" d="${g.curve}"></path>
  </svg>`;
}

// ------------------------------------------------------------- EQ graph

export const EQG = Object.freeze({w: 520, h: 200, left: 30, right: 6, top: 8, bottom: 18, dbMax: 18, fMin: 20, fMax: 20000});
const plotW = EQG.w - EQG.left - EQG.right, plotH = EQG.h - EQG.top - EQG.bottom;
const LOG_SPAN = Math.log10(EQG.fMax / EQG.fMin);

export const eqX = f => fx(EQG.left + Math.log10(clamp(f, EQG.fMin, EQG.fMax) / EQG.fMin) / LOG_SPAN * plotW);
export const eqY = db => fx(EQG.top + (EQG.dbMax - clamp(db, -EQG.dbMax, EQG.dbMax)) / (2 * EQG.dbMax) * plotH);

/** Graph coordinates (in the SVG's own units) back to a frequency and a gain. */
export function eqFromGraph(x, y) {
  const fx0 = clamp((x - EQG.left) / plotW, 0, 1), fy = clamp((y - EQG.top) / plotH, 0, 1);
  const frequency = EQG.fMin * 10 ** (fx0 * LOG_SPAN);
  return {frequency: clamp(Math.round(frequency), EQG.fMin, EQG.fMax), gainDb: clamp(roundTo(EQG.dbMax - fy * 2 * EQG.dbMax, 1), -EQG.dbMax, EQG.dbMax)};
}

const EQ_POINTS = 160;
const eqFreqs = Array.from({length: EQ_POINTS + 1}, (_, n) => EQG.fMin * 10 ** (n / EQ_POINTS * LOG_SPAN));

function responsePath(fn) {
  return eqFreqs.map((f, n) => `${n ? 'L' : 'M'}${eqX(f)},${eqY(fn(f))}`).join(' ');
}

export const isPassBand = band => band.type === 'highPass' || band.type === 'lowPass';

/** The moving parts of the EQ graph: the combined curve, its fill, the selected band's curve, the handles. */
export function eqGraphGeometry(eq, selected, rate = 48000) {
  const curve = responsePath(f => stripEqResponseDb(eq, f, rate));
  const y0 = eqY(0);
  const fill = `${curve} L${eqX(EQG.fMax)},${y0} L${eqX(EQG.fMin)},${y0} Z`;
  const sel = eq.bands[selected];
  const band = sel && sel.enabled ? responsePath(f => stripBandResponseDb(sel, f, rate)) : '';
  const handles = eq.bands.map(b => ({x: eqX(b.frequency), y: eqY(isPassBand(b) ? 0 : b.gainDb)}));
  return {curve, fill, band, handles};
}

const TYPE_SHORT = Object.freeze({highPass: 'HPF', lowPass: 'LPF', bell: 'Bell', lowShelf: 'LSh', highShelf: 'HSh'});
export const hzText = f => (f >= 1000 ? `${roundTo(f / 1000, f >= 10000 ? 1 : 2)} kHz` : `${Math.round(f)} Hz`);
/** A band pill's words: "B1 HPF 80 Hz". */
export const bandPillText = (band, bi) => `B${bi + 1} ${TYPE_SHORT[band.type] || band.type} ${hzText(band.frequency)}`;

const GRID_F = [50, 100, 200, 500, 1000, 2000, 5000, 10000];
const GRID_DB = [12, 6, 0, -6, -12];

/**
 * The interactive EQ graph of one strip. Handles carry data-seq-h (the band)
 * and data-seq (the source): drag for frequency and gain, wheel for Q, click
 * to pick, double-click to switch the band on or off.
 */
export function eqGraphHtml(id, eq, selected, rate = 48000) {
  const g = eqGraphGeometry(eq, selected, rate);
  const x0 = EQG.left, x1 = EQG.w - EQG.right, yTop = EQG.top, yBot = EQG.h - EQG.bottom;
  const vgrid = GRID_F.map(f => `<line class="seq-grid" x1="${eqX(f)}" y1="${yTop}" x2="${eqX(f)}" y2="${yBot}"></line><text class="seq-lbl" x="${eqX(f)}" y="${EQG.h - 5}">${f >= 1000 ? `${f / 1000}k` : f}</text>`).join('');
  const hgrid = GRID_DB.map(db => `<line class="${db === 0 ? 'seq-zero' : 'seq-grid'}" x1="${x0}" y1="${eqY(db)}" x2="${x1}" y2="${eqY(db)}"></line><text class="seq-lbl seq-db" x="${x0 - 5}" y="${fx(eqY(db) + 3.5)}">${db > 0 ? `+${db}` : db}</text>`).join('');
  const handles = eq.bands.map((b, bi) => `<g class="seq-h band-${bi}${b.enabled ? '' : ' is-off'}${bi === selected ? ' is-sel' : ''}" data-seq="${esc(id)}" data-seq-h="${bi}" transform="translate(${g.handles[bi].x},${g.handles[bi].y})" role="button" tabindex="0" aria-pressed="${bi === selected}" aria-label="EQ band ${bi + 1}: ${esc(bandPillText(b, bi))}${isPassBand(b) ? '' : `, ${b.gainDb.toFixed(1)} dB`}, Q ${b.q.toFixed(2)}${b.enabled ? '' : ', off'}"><circle r="11"></circle><text y="4">${bi + 1}</text></g>`).join('');
  return `<div class="seq${eq.enabled ? '' : ' is-off'}" id="seq-${esc(id)}">
    <svg class="seq-svg" viewBox="0 0 ${EQG.w} ${EQG.h}" role="group" aria-label="Input strip EQ response, 20 Hz to 20 kHz, ±18 dB" focusable="false">
      <rect class="seq-bg" x="${x0}" y="${yTop}" width="${x1 - x0}" height="${yBot - yTop}"></rect>
      ${vgrid}${hgrid}
      <path class="seq-fill" data-seq-part="fill" d="${g.fill}"></path>
      <path class="seq-band band-${selected}" data-seq-part="band" d="${g.band}"></path>
      <path class="seq-curve" data-seq-part="curve" d="${g.curve}"></path>
      ${handles}
    </svg>
  </div>`;
}
