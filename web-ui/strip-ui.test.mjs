import test from 'node:test';
import assert from 'node:assert/strict';
import { STRIP_KNOBS, knobSpec, toFrac, fromFrac, knobText, knobDefault, knobGeometry, arcPath, knobHtml, stripField,
  grHeight, grReadout, grMeterHtml, GR_METER, gateOut, compOut, xferGeometry, xferHtml,
  eqX, eqY, eqFromGraph, eqGraphGeometry, eqGraphHtml, bandPillText, hzText, EQG } from './strip-ui.mjs';
import { STRIP_LIMITS, defaultStrip, stripEqResponseDb } from './strip.mjs';

const noInline = (html, what) => {
  assert.doesNotMatch(html, /\sstyle=/, `${what}: no inline style`);
  assert.doesNotMatch(html, /\son[a-z]+=/, `${what}: no inline handler`);
};

test('every knob spans exactly the model limits and its default is inside them', () => {
  const s = defaultStrip();
  for (const [f, spec] of Object.entries(STRIP_KNOBS)) {
    const [, part, key] = f.split('.');
    assert.deepEqual([spec.min, spec.max], [...STRIP_LIMITS[part][key]], f);
    assert.ok(spec.def >= spec.min && spec.def <= spec.max, f);
    if (part !== 'eq') assert.equal(spec.def, s[part][key], `${f} default matches defaultStrip()`);
  }
  assert.equal(knobDefault('strip.eq.frequency', 'x,0'), 80);
  assert.equal(knobDefault('strip.eq.frequency', 'x,3'), 8000);
  assert.equal(knobDefault('strip.eq.q', 'x,1'), 1);
  assert.equal(knobDefault('strip.comp.makeupDb', 'x'), 0);
});

test('knob travel: linear and log maps round-trip, clamp at the ends and round to the step', () => {
  const thr = knobSpec('strip.gate.thresholdDb'), freq = knobSpec('strip.eq.frequency'), q = knobSpec('strip.eq.q');
  assert.equal(toFrac(thr, -80), 0); assert.equal(toFrac(thr, 0), 1); assert.equal(toFrac(thr, -40), 0.5);
  assert.equal(fromFrac(thr, 0.5), -40); assert.equal(fromFrac(thr, -1), -80); assert.equal(fromFrac(thr, 2), 0);
  assert.ok(Math.abs(toFrac(freq, 632.46) - 0.5) < 1e-4, 'log midpoint of 20..20k is ~632 Hz');
  assert.equal(fromFrac(freq, 0.5), 632);
  for (const v of [20, 80, 1000, 2500, 20000]) assert.equal(fromFrac(freq, toFrac(freq, v)), v);
  assert.equal(fromFrac(q, toFrac(q, 0.71)), 0.71);
  assert.equal(knobText(thr, -40), '-40.0');
  assert.equal(knobText(freq, 2500), '2500');
  assert.equal(knobText(q, 0.707), '0.71');
});

test('knob geometry: the arc runs from the origin, the pointer sits on the 270 degree sweep', () => {
  const thr = knobSpec('strip.gate.thresholdDb'), gain = knobSpec('strip.eq.gainDb');
  const lo = knobGeometry(thr, -80), mid = knobGeometry(thr, -40), hi = knobGeometry(thr, 0);
  assert.equal(lo.arc.includes('A'), false, 'no arc at the start of travel');
  assert.equal(mid.x2, 24); assert.equal(mid.y2, 12, 'the middle points straight up');
  assert.ok(lo.x2 < 24 && lo.y2 > 24, 'the start is lower left');
  assert.ok(hi.x2 > 24 && hi.y2 > 24, 'the end is lower right');
  assert.match(hi.arc, / 0 1 1 /, 'more than 180 degrees is the large arc');
  // A bipolar knob draws from 0 dB, either way.
  assert.equal(knobGeometry(gain, 0).arc.includes('A'), false);
  assert.match(knobGeometry(gain, 6).arc, /A18,18 0 0 1/);
  assert.match(knobGeometry(gain, -6).arc, /A18,18 0 0 1/);
  assert.match(arcPath(0, 1), /^M[\d.]+,[\d.]+ A18,18 0 1 1 /);
});

test('knob markup: slider semantics on the dial, a typed field for the value, an inert dimmed form, no inline styles', () => {
  const html = knobHtml({f: 'strip.comp.ratio', i: 'src', value: 4, name: 'Vox <1>'});
  noInline(html, 'knob');
  assert.match(html, /role="slider" tabindex="0" data-sk="strip\.comp\.ratio" data-si="src" aria-label="Ratio of Vox &lt;1&gt;" aria-valuemin="1" aria-valuemax="20" aria-valuenow="4" aria-valuetext="4\.0 :1"/);
  assert.match(html, /<input type="text" inputmode="decimal" data-f="strip\.comp\.ratio" data-i="src" data-k="strip\.comp\.ratio:src" value="4\.0"/);
  const off = knobHtml({f: 'strip.eq.gainDb', i: 'src,0', value: 0, off: true, badge: '12 dB/oct'});
  noInline(off, 'knob off');
  assert.doesNotMatch(off, /data-sk=|data-f=|tabindex/);
  assert.match(off, /<span class="sk-badge">12 dB\/oct<\/span>/);
});

test('stripField finds where a knob writes in a preset', () => {
  const config = {sources: [{id: 'a', strip: defaultStrip()}, {id: 'b', strip: null}]};
  const g = stripField(config, 'strip.gate.rangeDb', 'a');
  assert.equal(g.obj, config.sources[0].strip.gate); assert.equal(g.key, 'rangeDb');
  const e = stripField(config, 'strip.eq.q', 'a,3');
  assert.equal(e.obj, config.sources[0].strip.eq.bands[3]); assert.equal(e.key, 'q');
  assert.equal(stripField(config, 'strip.eq.q', 'a,7'), null);
  assert.equal(stripField(config, 'strip.gate.rangeDb', 'b'), null);
  assert.equal(stripField(config, 'strip.gate.rangeDb', 'zz'), null);
});

test('GR meters: top-down bar on the gate (36 dB) and compressor (20 dB) scales, readout, markup', () => {
  assert.equal(grHeight('gate', 0), 0);
  assert.equal(grHeight('gate', 3), 0);
  assert.equal(grHeight('gate', NaN), 0);
  assert.equal(grHeight('gate', -18), GR_METER.bar / 2);
  assert.equal(grHeight('gate', -60), GR_METER.bar);
  assert.equal(grHeight('comp', -10), GR_METER.bar / 2);
  assert.equal(grReadout(-4.26), '-4.3');
  assert.equal(grReadout(-0.01), '0.0');
  assert.equal(grReadout(undefined), '0.0');
  const html = grMeterHtml('comp', 'x');
  noInline(html, 'gr meter');
  assert.match(html, /<rect class="grm-fill" id="sgr-comp-x" x="26" y="6" width="14" height="0"/);
  assert.match(html, /id="sgrn-comp-x">0\.0</);
  assert.deepEqual([...html.matchAll(/class="grm-lbl"[^>]*>([^<]+)</g)].map(m => m[1]), ['0', '-3', '-6', '-12', '-20']);
});

test('transfer curves: expander, gate and soft-knee compressor', () => {
  const g = {...defaultStrip().gate, thresholdDb: -40, ratio: 2, rangeDb: 20};
  assert.equal(gateOut(g, -20), -20);
  assert.equal(gateOut(g, -45), -50, '5 dB under at 2:1 is 10 dB under');
  assert.equal(gateOut(g, -70), -90, 'the range is the floor');
  assert.equal(gateOut({...g, mode: 'gate'}, -45), -65);
  const c = {...defaultStrip().comp, thresholdDb: -20, ratio: 4, kneeDb: 0, makeupDb: 0};
  assert.equal(compOut(c, -30), -30);
  assert.equal(compOut(c, -12), -18);
  assert.equal(compOut({...c, makeupDb: 3}, -12), -15);
  const soft = {...c, kneeDb: 10};
  assert.equal(compOut(soft, -26), -26, 'below the knee is unity');
  assert.ok(compOut(soft, -20) < -20 && compOut(soft, -20) > -20 - 0.01 - 10 * 0.75 / 2, 'inside the knee bends gently');
  assert.ok(Math.abs(compOut(soft, -14) - (-20 + 6 / 4)) < 1e-9, 'above the knee follows the ratio');
  const geo = xferGeometry('comp', c);
  assert.match(geo.curve, /^M4,100 (L[\d.]+,[\d.]+ ?){80}$/);
  assert.equal(geo.tx, 68, 'threshold -20 of -60..0 is two thirds across 4..100');
  const html = xferHtml('gate', 'x', g);
  noInline(html, 'transfer curve');
  assert.match(html, /id="sxf-gate-x"/);
  assert.match(html, /data-xf="thr" x1="52" y1="4" x2="52"/);
});

test('EQ graph: log frequency and dB axes map both ways', () => {
  assert.equal(eqX(20), EQG.left);
  assert.equal(eqX(20000), EQG.w - EQG.right);
  assert.equal(eqY(18), EQG.top);
  assert.equal(eqY(-18), EQG.h - EQG.bottom);
  assert.equal(eqY(0), (EQG.top + EQG.h - EQG.bottom) / 2);
  for (const [f, db] of [[80, 0], [1000, 6.5], [12000, -12]]) {
    const back = eqFromGraph(eqX(f), eqY(db));
    assert.ok(Math.abs(back.frequency - f) / f < 0.01, `${f} Hz`);
    assert.equal(back.gainDb, db);
  }
  assert.deepEqual(eqFromGraph(-100, -100), {frequency: 20, gainDb: 18});
  assert.deepEqual(eqFromGraph(9999, 9999), {frequency: 20000, gainDb: -18});
});

test('EQ graph: curve follows stripEqResponseDb, handles sit on frequency and gain, pass bands on 0 dB', () => {
  const eq = defaultStrip().eq;
  eq.enabled = true;
  eq.bands.forEach(b => { b.enabled = true; });
  eq.bands[1].gainDb = 6; eq.bands[3].gainDb = -3;
  const g = eqGraphGeometry(eq, 1);
  const pts = g.curve.split(' ').map(p => p.slice(1).split(',').map(Number));
  assert.equal(pts.length, 161);
  const atFirst = stripEqResponseDb(eq, 20);
  assert.equal(pts[0][1], eqY(atFirst));
  assert.deepEqual(g.handles[0], {x: eqX(80), y: eqY(0)});
  assert.deepEqual(g.handles[1], {x: eqX(250), y: eqY(6)});
  assert.match(g.fill, / Z$/);
  assert.notEqual(g.band, '');
  eq.bands[1].enabled = false;
  assert.equal(eqGraphGeometry(eq, 1).band, '', 'a band that is off draws no band curve');
  const html = eqGraphHtml('x', eq, 2);
  noInline(html, 'eq graph');
  assert.equal((html.match(/data-seq-h="/g) || []).length, 4);
  assert.match(html, /class="seq-h band-1 is-off" data-seq="x" data-seq-h="1"/);
  assert.match(html, /class="seq-h band-2 is-sel"/);
});

test('band pill words', () => {
  const [b1, b2, b3, b4] = defaultStrip().eq.bands;
  assert.equal(bandPillText(b1, 0), 'B1 HPF 80 Hz');
  assert.equal(bandPillText(b2, 1), 'B2 Bell 250 Hz');
  assert.equal(bandPillText(b3, 2), 'B3 Bell 2.5 kHz');
  assert.equal(bandPillText(b4, 3), 'B4 HSh 8 kHz');
  assert.equal(bandPillText({...b4, type: 'lowPass', frequency: 12500}, 3), 'B4 LPF 12.5 kHz');
  assert.equal(hzText(999.6), '1000 Hz');
});
