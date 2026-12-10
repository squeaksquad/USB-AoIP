import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import { createConfig } from '../web-ui/model.mjs';
import { addSource } from '../web-ui/sources.mjs';
import { defaultStrip } from '../web-ui/strip.mjs';
import { compile, fileDevices } from './compile.mjs';
import { bridgeArtifact, artifactShapeKey, parseStripsSection, parseMonitorSection } from './bridge-artifact.mjs';
import { estimateCpuBudget, CPU_BUDGET_CEILING_US } from './budget.mjs';

const DEVICES_48 = fileDevices('in.raw', 'out.raw', 'S32_LE', 1024, 48000);
const DEVICES_96 = fileDevices('in.raw', 'out.raw', 'S32_LE', 1024, 96000);
const PINNED_STRIPS_KEY = 'e4519c6cf9d9cb4da638be2d070ef14fd225184106354a1d84dd3e29ebe53d0d';

test('pinned-strips-vector.dsp shape key is pinned across JS, C++, and Python', async () => {
  const text = fs.readFileSync(new URL('./fixtures/pinned-strips-vector.dsp', import.meta.url), 'utf8');
  assert.equal(await artifactShapeKey(text), PINNED_STRIPS_KEY);
  const strips = parseStripsSection(text);
  assert.equal(strips.length, 2);
  assert.equal(strips[0].sourceId, 'usb');
  assert.equal(strips[0].tap, 'monitor');
  assert.deepEqual(strips[0].channels, [0, 1]);
  assert.equal(strips[1].sourceId, 'console');
  assert.equal(strips[1].tap, 'print');
  assert.deepEqual(strips[1].channels, [0, 1, 2, 3, 4, 5]);
  const mon = parseMonitorSection(text);
  assert.equal(mon.inputs.ext, 2);
});

test('compiling a preset with monitor and print strips wires ext slots and keeps overlapping sources dry', async () => {
  const cfg = createConfig();
  // Source 0: default USB 16ch, add a monitor strip on a second overlapping USB stereo source
  const usbLead = addSource(cfg, {id: 'usb-lead', label: 'USB Lead', from: 'usb', first: 0, layout: '2.0'});
  usbLead.strip = defaultStrip('monitor');
  usbLead.strip.eq.enabled = true;
  usbLead.strip.eq.bands[0] = {enabled: true, type: 'highPass', frequency: 100, gainDb: 0, q: 0.7071};
  usbLead.strip.comp.enabled = true;
  usbLead.strip.comp.makeupDb = 3;

  // Source 2: Dante 2.0 with a print strip on Dante channels 4..5
  const danteVox = addSource(cfg, {id: 'vox', label: 'Vocals', from: 'dante', first: 4, layout: '2.0'});
  danteVox.strip = defaultStrip('print');
  danteVox.strip.gate.enabled = true;
  danteVox.strip.bypass = true;

  const res = compile(cfg, DEVICES_48, {shape: 'fixed'});
  assert.equal(res.strips.length, 2);
  assert.equal(res.monitor.inputs.ext, 2); // only monitor strip allocates ext slots!
  // usb (unstriped) still reads raw USB 0..15 (stays dry!)
  assert.equal(res.monitor.sources[0].rows[0][1], 0);
  assert.equal(res.monitor.sources[0].rows[1][1], 1);
  // usb-lead (monitor strip) reads ext slots 32..33 (16 usb + 16 net + 0..1)
  assert.deepEqual(res.monitor.sources[1].rows.map(r => r[1]), [32, 33]);
  // vox (print strip) reads Dante net slots 20..21 (16 + 4..5) because Bank B modifies rx_scratch before NetSourceRing
  assert.deepEqual(res.monitor.sources[2].rows.map(r => r[1]), [20, 21]);

  const text = bridgeArtifact(res);
  assert.ok(text.includes('\nstrips 1\ncount 2\n'));
  const key1 = await artifactShapeKey(text);

  // Live edits (bypass toggle, gate/eq/comp enables, thresholds, band types, makeup) MUST keep the exact same shape key!
  usbLead.strip.bypass = true;
  usbLead.strip.gate.enabled = true;
  usbLead.strip.gate.mode = 'gate';
  usbLead.strip.gate.detector = 'rms';
  usbLead.strip.eq.bands[1] = {enabled: true, type: 'lowPass', frequency: 8000, gainDb: 0, q: 0.7071};
  usbLead.strip.comp.thresholdDb = -24;
  usbLead.strip.comp.ratio = 8;
  danteVox.strip.bypass = false;
  danteVox.strip.comp.enabled = true;
  const text2 = bridgeArtifact(compile(cfg, DEVICES_48, {shape: 'fixed'}));
  assert.equal(await artifactShapeKey(text2), key1, 'live strip parameter & bypass edits must preserve shape key');

  // Shape changes (switching tap or removing strip) MUST change shape key!
  danteVox.strip.tap = 'monitor';
  const text3 = bridgeArtifact(compile(cfg, DEVICES_48, {shape: 'fixed'}));
  assert.notEqual(await artifactShapeKey(text3), key1, 'changing strip tap must change shape key');
});

test('CPU budget guard budgets worst-case active strips even when bypassed and refuses over-budget presets', () => {
  const cfg = createConfig();
  cfg.io.danteRx = 32;
  // Add four 16ch strips (64 channels total) -> at 96 kHz this exceeds the 150 us ceiling!
  for (let i = 0; i < 4; i += 1) {
    const s = addSource(cfg, {id: `bus-${i}`, label: `Bus ${i}`, from: 'usb', first: 0, layout: '16'});
    s.strip = defaultStrip('monitor');
    s.strip.bypass = true; // even bypassed, worst-case must count so live un-bypass stays safe!
  }
  assert.throws(() => compile(cfg, DEVICES_96, {shape: 'fixed'}), /exceeds the 150 us real-time budget/);

  // Escape hatch checkBudget: false still reports exact budget metadata.
  const res = compile(cfg, DEVICES_96, {shape: 'fixed', checkBudget: false});
  assert.equal(res.budget.overBudget, true);
  assert.ok(res.budget.totalUs > CPU_BUDGET_CEILING_US);
  assert.ok(res.budget.activeUs < res.budget.totalUs);

  // Direct estimateCpuBudget check matching pinned-strips-vector.dsp (3 biquads, 22 offer rows, 1 monitor 2ch, 1 print 6ch at 48k)
  const pinnedBudget = estimateCpuBudget({
    rate: 48000,
    biquads: 3,
    sourceMixRows: 2 + 6 + 2 + 6 + 2 + 2, // offers: (0,0)=2, (0,1)=6, (1,0)=2, (1,1)=6, (2,0)=2, (2,2)=2 -> 20 rows
    strips: [{sourceId: 'usb', tap: 'monitor', width: 2, bypass: false}, {sourceId: 'console', tap: 'print', width: 6, bypass: true}],
  });
  assert.equal(pinnedBudget.totalUs, 20.21);
});

test('malformed strips sections are refused', async () => {
  const base = fs.readFileSync(new URL('./fixtures/pinned-strips-vector.dsp', import.meta.url), 'utf8');
  const bad = [
    ['strips 1', 'strips 2'],
    ['count 2', 'count 0'],
    ['strip usb monitor 2', 'strip usb sidechain 2'],
    ['ch 0 1', 'ch 0 0'],
    ['bypass 0', 'bypass 2'],
    ['gate 1 expander peak -40 4 40 1 50 150', 'gate 1 expander peak 5 4 40 1 50 150'],
    ['comp 1 rms -18 4 6 10 100 2', 'comp 1 rms -18 4 6 10 100 30'],
    ['inputs usb 16 net 16 ext 2', 'inputs usb 16 net 16 ext 0'],
    ['strip console print 6', 'strip ghost print 6'],
  ];
  for (const [from, to] of bad) {
    await assert.rejects(() => artifactShapeKey(base.replace(from, to)), /artifact shape|strips|monitor/, `expected refusal for ${from} -> ${to}`);
  }
});
