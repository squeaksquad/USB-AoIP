import test from 'node:test';
import assert from 'node:assert/strict';
import { presetSlug, storeName, nameProblem, presetCapacityProblem, evictablePresets, presetRows } from './presets.mjs';

test('slug and store name', () => {
  assert.equal(presetSlug('Immersive · stereo subs'), 'immersive-stereo-subs');
  assert.equal(presetSlug('···'), '');
  assert.equal(presetSlug('A'.repeat(40)).length, 24);
  assert.equal(storeName('Immersive · stereo  subs'), 'Immersive - stereo subs');
});

test('nameProblem', () => {
  assert.equal(nameProblem('Room A', ['Room B']), '');
  assert.match(nameProblem('  '), /Give it a name/);
  assert.match(nameProblem('Room/A'), /letters, digits/);
  assert.match(nameProblem('room a', ['Room A']), /already/);
  assert.equal(nameProblem('Room A', ['Room A', 'room-a'], 'Room A'), '', 'renaming to itself or its own installed slug is not a clash');
  assert.match(nameProblem('Old', ['Room A', 'old'], 'Room A'), /already/, 'clashing with an installed-only slug is refused');
  assert.match(nameProblem('---'), /at least one letter/);
});

test('presetCapacityProblem allows in-place replacement at capacity and refuses new slugs', () => {
  const installed = Array.from({length: 32}, (_, i) => ({slug: `p-${i}`, live: i === 0}));
  assert.equal(presetCapacityProblem('P 0', installed, 32), '', 'replacing an installed slug is allowed at capacity');
  assert.equal(presetCapacityProblem('Fresh', installed.slice(0, 31), 32), '', 'under capacity is allowed');
  assert.match(presetCapacityProblem('Fresh', installed, 32), /All 32 device preset slots are in use/);
});

test('evictablePresets protects running and installed-only presets', () => {
  const {eligible, protectedRows} = evictablePresets({
    stored: {'Live Room': {}, 'Studio B': {}, 'Studio A': {}, 'Saved Only': {}},
    installed: [
      {slug: 'live-room', live: true},
      {slug: 'studio-b', live: false},
      {slug: 'studio-a', live: false},
      {slug: 'cli-only', live: false},
    ],
  });
  assert.deepEqual(eligible, [{name: 'Studio A', slug: 'studio-a'}, {name: 'Studio B', slug: 'studio-b'}]);
  assert.deepEqual(protectedRows, [
    {name: 'Live Room', slug: 'live-room', reason: 'Running now'},
    {name: 'cli-only', slug: 'cli-only', reason: 'Installed only (no saved copy)'},
  ]);
});

test('rows join what is saved with what is installed', () => {
  const {fixed, presets, installedCount, cap} = presetRows({
    stored: {'Room A': {}, 'Ready': {}, 'Draft only': {}},
    installed: [
      {name: 'dante-room-a', slug: 'room-a', live: true},
      {name: 'dante-ready', slug: 'ready', live: false},
      {name: 'dante-old', slug: 'old', live: false},
    ],
    profiles: [{name: 'direct', description: 'x', live: false}],
    canApply: true,
    cap: 32,
  });
  assert.deepEqual(fixed, [{name: 'direct', title: 'Direct', note: 'No processing: audio passes through unchanged', running: false, canRun: true}]);
  assert.equal(installedCount, 3);
  assert.equal(cap, 32);
  assert.deepEqual(presets.map(p => p.name), ['Room A', 'Draft only', 'old', 'Ready']);
  const [room, draft, old, ready] = presets;
  assert.deepEqual([room.running, room.status, room.canRun, room.canEdit, room.canRename, room.canUninstall, room.canRemove],
    [true, 'running', false, true, false, false, false]);
  assert.deepEqual([draft.installed, draft.status, draft.canRun, draft.canRename, draft.canUninstall, draft.canRemove],
    [false, 'saved', true, true, false, true]);
  assert.deepEqual([old.stored, old.status, old.canRun, old.canEdit, old.canUninstall, old.canRemove],
    [false, 'installed-only', true, false, false, true]);
  assert.deepEqual([ready.installed, ready.stored, ready.status, ready.canRun, ready.canUninstall, ready.canRemove],
    [true, true, 'installed', true, true, true]);
  assert.match(old.note, /not saved with it/);
});

test('not connected: nothing can run or uninstall', () => {
  const {fixed, presets, installedCount, cap} = presetRows({stored: {'Room A': {}}});
  assert.deepEqual(fixed, []);
  assert.equal(installedCount, 0);
  assert.equal(cap, null);
  assert.equal(presets[0].canRun, false);
  assert.equal(presets[0].canUninstall, false);
  assert.equal(presets[0].status, 'saved');
  assert.equal(presets[0].note, 'Saved');
});
