import test from 'node:test';
import assert from 'node:assert/strict';
import {
  defaultStrip, normalizeStrip, validateStripSchema,
  stripBandResponseDb, stripEqResponseDb, stripBandIsUnity,
  STRIP_BAND_TYPES, STRIP_LIMITS, STRIP_BUDGET_MODEL,
  estimateConfigBudget, addStripToSource, removeStripFromSource,
  setStripTap, stripSummaryText, grFraction,
} from './strip.mjs';
import { bandBiquad, cascadeResponseDb } from '../dsp-compiler/coefficients.mjs';
import { CPU_MODEL } from '../dsp-compiler/budget.mjs';
import { createConfig } from './model.mjs';
import { addSource } from './sources.mjs';

test('defaultStrip validates for both monitor and print (Dante)', () => {
  const fail = msg => { throw new Error(msg); };
  const usb = {id: 'u', label: 'USB', from: 'usb'};
  const dante = {id: 'd', label: 'Dante', from: 'dante'};
  validateStripSchema(defaultStrip('monitor'), usb, fail);
  validateStripSchema(defaultStrip('print'), dante, fail);
  assert.throws(() => validateStripSchema(defaultStrip('print'), usb, fail), /only a Dante source/);
});

test('normalizeStrip fills missing subfields cleanly', () => {
  const fail = msg => { throw new Error(msg); };
  const norm = normalizeStrip({tap: 'monitor', bypass: true, link: 'all', gate: {enabled: true}, eq: {enabled: true, bands: [{enabled: true, gainDb: 3}]}, comp: {}});
  validateStripSchema(norm, {id: 's', label: 'S', from: 'usb'}, fail);
  assert.equal(norm.bypass, true);
  assert.equal(norm.gate.enabled, true);
  assert.equal(norm.eq.bands.length, 4);
  assert.equal(norm.eq.bands[0].gainDb, 3);
  assert.equal(norm.eq.bands[0].type, 'highPass');
  assert.equal(normalizeStrip(null), null);
});

test('validateStripSchema rejects out-of-range parameters', () => {
  const fail = msg => { throw new Error(msg); };
  const src = {id: 's', label: 'S', from: 'dante'};
  const bad = mutate => {
    const s = defaultStrip('monitor');
    mutate(s);
    assert.throws(() => validateStripSchema(s, src, fail));
  };
  bad(s => { s.gate.thresholdDb = 1; });
  bad(s => { s.gate.ratio = 0.5; });
  bad(s => { s.gate.rangeDb = 90; });
  bad(s => { s.gate.mode = 'duck'; });
  bad(s => { s.gate.detector = 'vu'; });
  bad(s => { s.eq.bands.pop(); });
  bad(s => { s.eq.bands[0].type = 'notch'; });
  bad(s => { s.eq.bands[0].frequency = 5; });
  bad(s => { s.eq.bands[0].gainDb = 24; });
  bad(s => { s.eq.bands[0].q = 0.1; });
  bad(s => { s.comp.thresholdDb = -70; });
  bad(s => { s.comp.ratio = 25; });
  bad(s => { s.comp.kneeDb = 30; });
  bad(s => { s.comp.makeupDb = 30; });
  assert.ok(STRIP_LIMITS.comp.makeupDb[1] === 24);
});

test('stripBandResponseDb matches coefficients.mjs bandBiquad across all 5 band types', () => {
  const rate = 48000;
  const freqs = [30, 80, 200, 1000, 4000, 12000];
  const bands = [
    {enabled: true, type: 'bell', frequency: 1000, gainDb: 6, q: 1.5},
    {enabled: true, type: 'lowShelf', frequency: 150, gainDb: -4, q: 0.707},
    {enabled: true, type: 'highShelf', frequency: 6000, gainDb: 3.5, q: 0.707},
    {enabled: true, type: 'highPass', frequency: 100, gainDb: 0, q: 0.70710678},
    {enabled: true, type: 'lowPass', frequency: 8000, gainDb: 0, q: 0.70710678},
  ];
  assert.deepEqual(bands.map(b => b.type), [...STRIP_BAND_TYPES]);
  for (const band of bands) {
    const sec = bandBiquad(band, rate);
    for (const f of freqs) {
      const uiDb = stripBandResponseDb(band, f, rate);
      const compDb = cascadeResponseDb([sec], f, rate);
      assert.ok(Math.abs(uiDb - compDb) < 1e-6, `${band.type} @ ${f} Hz: ${uiDb} vs ${compDb}`);
    }
  }
  // HPF at corner frequency with Q = 1/sqrt(2) is -3.01 dB, even when gainDb === 0.
  assert.equal(stripBandIsUnity(bands[3]), false);
  assert.ok(Math.abs(stripBandResponseDb(bands[3], 100, rate) - (-3.0103)) < 0.02);
  // Bell at 0 dB is unity.
  assert.equal(stripBandIsUnity({enabled: true, type: 'bell', frequency: 1000, gainDb: 0, q: 1}), true);
  // Combined EQ response sums enabled bands and returns 0 when eq.enabled is false.
  const eq = {enabled: true, bands: [bands[0], bands[3], {enabled: false, type: 'bell', frequency: 500, gainDb: 9, q: 1}, bands[2]]};
  const combined = stripEqResponseDb(eq, 1000, rate);
  const expected = stripBandResponseDb(bands[0], 1000, rate) + stripBandResponseDb(bands[3], 1000, rate) + stripBandResponseDb(bands[2], 1000, rate);
  assert.ok(Math.abs(combined - expected) < 1e-9);
  assert.equal(stripEqResponseDb({...eq, enabled: false}, 1000, rate), 0);
});

test('STRIP_BUDGET_MODEL matches dsp-compiler CPU_MODEL exactly', () => {
  for (const key of ['baseUs48k', 'biquadUs48k', 'sourceRowUs48k', 'stripFixedUs48k', 'stripChUs48k', 'printChExtraUs48k', 'ceilingUs']) {
    assert.equal(STRIP_BUDGET_MODEL[key], CPU_MODEL[key], `mismatch on ${key}`);
  }
});

test('strip mutation helpers, summary text, GR fraction and budget estimation', () => {
  const cfg = createConfig();
  addSource(cfg, {id: 'stage', label: 'Stage', from: 'dante', layout: '2.0', first: 8});
  const s = addStripToSource(cfg, 'stage', 'monitor');
  assert.ok(s && cfg.sources[1].strip === s);
  setStripTap(cfg, 'stage', 'print');
  assert.equal(cfg.sources[1].strip.tap, 'print');
  // USB sources cannot be switched to print tap.
  addStripToSource(cfg, 'usb', 'monitor');
  assert.throws(() => setStripTap(cfg, 'usb', 'print'), /only a Dante source/i);
  assert.equal(cfg.sources[0].strip.tap, 'monitor');

  assert.equal(stripSummaryText(cfg.sources[1].strip), 'Print · Flat');
  cfg.sources[1].strip.gate.enabled = true;
  cfg.sources[1].strip.gate.mode = 'gate';
  cfg.sources[1].strip.eq.enabled = true;
  cfg.sources[1].strip.eq.bands[0].enabled = true;
  cfg.sources[1].strip.comp.enabled = true;
  assert.equal(stripSummaryText(cfg.sources[1].strip), 'Print · Gate · EQ (1) · Comp');
  cfg.sources[1].strip.bypass = true;
  assert.equal(stripSummaryText(cfg.sources[1].strip), 'Print · Bypassed');

  assert.equal(grFraction(0), 0);
  assert.equal(grFraction(-15), 0.5);
  assert.equal(grFraction(-40), 1);

  const b48 = estimateConfigBudget(cfg, 48000);
  const b96 = estimateConfigBudget(cfg, 96000);
  assert.equal(b48.stripCount, 2);
  assert.equal(b48.overBudget, false);
  assert.ok(b96.totalUs > b48.totalUs * 1.9);

  removeStripFromSource(cfg, 'stage');
  assert.equal(cfg.sources[1].strip, null);
});
