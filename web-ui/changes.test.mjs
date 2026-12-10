import test from 'node:test';
import assert from 'node:assert/strict';
import { createConfig } from './model.mjs';
import { countChanges, changeBar } from './changes.mjs';

test('the same preset has no changes', () => {
  assert.equal(countChanges(createConfig(), createConfig()), 0);
});

test('each thing touched counts once', () => {
  const base = createConfig(), draft = createConfig();
  draft.outputs[0].gainDb = -3;                 // one output field
  draft.outputs[0].bands[2].gainDb = 4;         // one band, two numbers in it
  draft.outputs[0].bands[2].q = 2;
  draft.sends[0][3] = -6;                       // one send
  draft.lfe.trimDb = 3;
  draft.inputs[1].highpassHz = 100;
  draft.buses[0].label = 'Mains';
  draft.name = 'Other';
  assert.equal(countChanges(base, draft), 7);
});

test('an added headphones counts once', () => {
  const base = createConfig(), draft = createConfig();
  draft.buses.push({id: 'headphones', kind: 'headphones', label: 'Headphones', outputIds: [14, 15]});
  assert.equal(countChanges(base, draft), 1);
});

const live = {state: 'live', previewing: false, profile: 'dante-room'};

test('not connected: changes stay in the page', () => {
  assert.equal(changeBar({connected: false, live: null, changes: 0}).kind, 'none');
  const bar = changeBar({connected: false, live: null, changes: 2});
  assert.equal(bar.kind, 'offline');
  assert.equal(bar.text, '2 changes');
  assert.deepEqual(bar.buttons, ['discard', 'save']);
});

test('live edits are playing and can be kept', () => {
  assert.equal(changeBar({connected: true, live, changes: 0}).kind, 'none');
  const bar = changeBar({connected: true, live, changes: 1});
  assert.equal(bar.kind, 'live');
  assert.equal(bar.text, '1 change');
  assert.deepEqual(bar.buttons, ['discard', 'keep', 'save-as']);
  const foreign = changeBar({connected: true, live: {...live, previewing: true}, changes: 0});
  assert.equal(foreign.kind, 'live');
  assert.deepEqual(foreign.buttons, ['discard', 'keep']);
});

test('a change of shape needs a restart', () => {
  const bar = changeBar({connected: true, live: {...live, state: 'needs-apply'}, changes: 3, outage: 'audio stops briefly'});
  assert.equal(bar.kind, 'restart');
  assert.match(bar.detail, /needs a restart, audio stops briefly/);
  assert.deepEqual(bar.buttons, ['discard', 'apply', 'save-as']);
});

test('a preset that is not the running one offers to apply it', () => {
  const direct = {state: 'not-previewable', reason: 'direct is live', profile: 'direct'};
  const bar = changeBar({connected: true, live: direct, changes: 0, running: 'Direct (no DSP)'});
  assert.equal(bar.kind, 'not-running');
  assert.match(bar.detail, /Direct \(no DSP\)/);
  assert.deepEqual(bar.buttons, ['apply']);
  assert.equal(changeBar({connected: true, live: {...live, state: 'needs-apply'}, changes: 0}).kind, 'not-running');
});

test('a device that cannot apply offers only to save or discard', () => {
  const no = {state: 'not-previewable', reason: 'Apply is not installed on this Pi.', profile: null};
  assert.equal(changeBar({connected: true, applyAvailable: false, live: no, changes: 0}).kind, 'none');
  const bar = changeBar({connected: true, applyAvailable: false, live: no, changes: 1});
  assert.deepEqual(bar.buttons, ['discard', 'save']);
  assert.match(bar.detail, /Apply is not installed/);
});

test('a new preset that was never saved can be saved before anything else changes', () => {
  const bar = changeBar({connected: false, live: null, changes: 0, fresh: true});
  assert.equal(bar.text, 'New preset');
  assert.deepEqual(bar.buttons, ['save']);
  const no = {state: 'not-previewable', reason: 'Apply is not installed on this Pi.', profile: null};
  assert.deepEqual(changeBar({connected: true, applyAvailable: false, live: no, changes: 0, fresh: true}).buttons, ['save']);
});

// ---- Sources (preset model v4)

import { sourceChanges, sourcesNeedRestart } from './changes.mjs';
import { addSource, removeSource, setSourceLayout, setSourceFrom, setSourceOffered } from './sources.mjs';
import { createHeadphoneBus } from './buses.mjs';

const withStage = () => { const c = createHeadphoneBus(createConfig()); addSource(c, {id: 'stage', label: 'Stage', from: 'dante', layout: '2.0', first: 8}); return c; };

test('sources: a level or a name is a live change, one each', () => {
  const base = withStage(), draft = withStage();
  draft.sources[1].levelDb = -6;
  assert.deepEqual(sourceChanges(base, draft), {live: 1, restart: 0, kinds: ['levelDb']});
  draft.sources[1].label = 'Stage left';
  draft.sources[0].levelDb = -3;
  assert.deepEqual(sourceChanges(base, draft), {live: 3, restart: 0, kinds: ['levelDb', 'label']});
  assert.equal(sourcesNeedRestart(base, draft), false);
  assert.equal(countChanges(base, draft), 3, 'counted the way a person would: one per field');
  assert.deepEqual(sourceChanges(base, base), {live: 0, restart: 0, kinds: []});
});

test('sources: added, removed, moved, re-laid or offered differently needs a restart', () => {
  const base = withStage();
  const cases = {
    added: c => { addSource(c, {from: 'usb', layout: '2.0', first: 2}); },
    removed: c => removeSource(c, 'stage'),
    from: c => setSourceFrom(c, 'stage', 'usb'),
    first: c => { c.sources[1].first = 10; },
    offered: c => setSourceOffered(c, 'stage', 'headphones', false),
    map: c => { c.sources[1].map = [[[0, 0]], [[1, 0]]]; },
    strip: c => { c.sources[1].strip = {tap: 'monitor', bypass: false, link: 'all', gate: {}, eq: {}, comp: {}}; },
  };
  for (const [kind, change] of Object.entries(cases)) {
    const draft = withStage(); change(draft);
    const found = sourceChanges(base, draft);
    assert.deepEqual([found.live, found.restart, found.kinds], [0, 1, [kind]], kind);
    assert.equal(sourcesNeedRestart(base, draft), true, kind);
    assert.equal(countChanges(base, draft), 1, kind);
  }
  // A layout of another width changes the layout and the width: two fields.
  const wide = withStage(); setSourceLayout(wide, 'stage', '5.1');
  assert.deepEqual(sourceChanges(base, wide), {live: 0, restart: 2, kinds: ['width', 'layout']});
  // The same width, another layout: the rows land elsewhere, so still a restart.
  const mono = withStage(); setSourceLayout(mono, 'stage', '1.0');
  const centre = withStage(); setSourceLayout(centre, 'stage', '1.0-c');
  assert.deepEqual(sourceChanges(mono, centre), {live: 0, restart: 1, kinds: ['layout']});
  // The same sources in another order.
  const swapped = withStage(); swapped.sources.reverse();
  assert.deepEqual(sourceChanges(base, swapped), {live: 0, restart: 1, kinds: ['order']});
});

test('sources: live and restart changes are counted apart; an engine without sources makes every one a restart', () => {
  const base = withStage(), draft = withStage();
  draft.sources[1].levelDb = -6; draft.sources[1].first = 10;
  assert.deepEqual(sourceChanges(base, draft), {live: 1, restart: 1, kinds: ['first', 'levelDb']});
  assert.deepEqual(sourceChanges(base, draft, {engine: false}), {live: 0, restart: 2, kinds: ['first', 'levelDb']});
  // Presets from before sources: nothing to compare is nothing changed.
  assert.deepEqual(sourceChanges({}, {}), {live: 0, restart: 0, kinds: []});
  // The device's widths are counted too.
  const wide = withStage(); wide.io.danteRx = 32;
  assert.equal(countChanges(base, wide), 1);
});

import { defaultStrip } from './strip.mjs';

test('sources: strip parameter and bypass edits are live; add, remove and tap changes need a restart', () => {
  const base = withStage();
  base.sources[1].strip = defaultStrip('monitor');
  const draft = structuredClone(base);
  // Live edits: bypass, gate, eq, comp params
  draft.sources[1].strip.bypass = true;
  draft.sources[1].strip.comp.enabled = true;
  draft.sources[1].strip.comp.thresholdDb = -18;
  assert.deepEqual(sourceChanges(base, draft), {live: 1, restart: 0, kinds: ['strip.params']});
  assert.equal(sourcesNeedRestart(base, draft), false);
  assert.equal(countChanges(base, draft), 1);
  // Without stripsEngine, live strip edits fall back to restart
  assert.deepEqual(sourceChanges(base, draft, {engine: true, stripsEngine: false}), {live: 0, restart: 1, kinds: ['strip.params']});
  // Changing tap is a shape change -> restart
  const tapChanged = structuredClone(base);
  tapChanged.sources[1].strip.tap = 'print';
  assert.deepEqual(sourceChanges(base, tapChanged), {live: 0, restart: 1, kinds: ['strip.tap']});
  assert.equal(sourcesNeedRestart(base, tapChanged), true);
  // Removing a strip -> restart
  const removed = structuredClone(base);
  removed.sources[1].strip = null;
  assert.deepEqual(sourceChanges(base, removed), {live: 0, restart: 1, kinds: ['strip']});
});
