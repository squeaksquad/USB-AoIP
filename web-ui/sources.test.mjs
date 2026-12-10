import test from 'node:test';
import assert from 'node:assert/strict';
import { PROGRAMME, SOURCE_LAYOUTS, SOURCE_LAYOUT_IDS, SOURCE_LIMITS, CUSTOM_LAYOUT, defaultIo, defaultSources, isDefaultUsbOnlySources, domainWidth,
  sourceRows, validateIo, validateSources, addSource, removeSource, sourceHeadroomDb } from './sources.mjs';
import { PROGRAMME as COMPILER_PROGRAMME } from '../dsp-compiler/bridge-artifact.mjs';
import { createConfig, validateConfig } from './model.mjs';

const slot = name => PROGRAMME.indexOf(name);
const source = (extra = {}) => ({id: 'src', label: 'Source', from: 'usb', first: 0, width: 2, layout: '2.0', map: null, levelDb: 0, offered: null, strip: null, ...extra});
const buses = [{id: 'speakers'}, {id: 'phones'}];
const check = (list, io = defaultIo()) => validateSources(list, io, buses);
/** Where each channel of a standard layout lands, by programme name. */
const lands = id => SOURCE_LAYOUTS[id].rows.map(row => PROGRAMME[row.dest]);
const strip = (extra = {}) => ({tap: 'monitor', bypass: false, link: 'all', gate: {enabled: false}, eq: {enabled: false, bands: []}, comp: {enabled: false}, ...extra});

test('the programme order is the compiler\'s', () => {
  assert.deepEqual([...PROGRAMME], [...COMPILER_PROGRAMME]);
  assert.deepEqual([...PROGRAMME], ['L', 'R', 'C', 'LFE', 'Ls', 'Rs', 'Lrs', 'Rrs', 'Ltf', 'Rtf', 'Ltr', 'Rtr', 'Lw', 'Rw', 'Ltm', 'Rtm']);
});

test('every standard layout has its width, and each channel one place in the programme', () => {
  assert.deepEqual([...SOURCE_LAYOUT_IDS], ['1.0', '1.0-c', '2.0', '5.1', '7.1', '5.1.4', '7.1.4', '9.1.4', '9.1.6', '16']);
  assert.deepEqual(Object.keys(SOURCE_LAYOUTS).sort(), [...SOURCE_LAYOUT_IDS].sort());
  const widths = {'1.0': 1, '1.0-c': 1, '2.0': 2, '5.1': 6, '7.1': 8, '5.1.4': 10, '7.1.4': 12, '9.1.4': 14, '9.1.6': 16, '16': 16};
  for (const [id, layout] of Object.entries(SOURCE_LAYOUTS)) {
    assert.equal(layout.width, widths[id], id);
    assert.ok(layout.label, id);
    assert.deepEqual([...new Set(layout.rows.map(row => row.input))], Array.from({length: layout.width}, (_, i) => i), `${id}: every channel, in order`);
    assert.equal(new Set(layout.rows.map(row => row.dest)).size, layout.rows.length, `${id}: no slot fed twice`);
    assert.ok(layout.rows.every(row => row.dest >= 0 && row.dest < 16 && row.gain > 0 && row.gain <= 1), id);
    assert.ok(Object.isFrozen(layout) && Object.isFrozen(layout.rows) && Object.isFrozen(layout.rows[0]), `${id} is frozen`);
  }
  assert.ok(Object.isFrozen(SOURCE_LAYOUTS));
});

test('the identity layouts are a prefix of the programme at unity', () => {
  for (const [id, width] of [['2.0', 2], ['5.1', 6], ['7.1', 8], ['7.1.4', 12], ['9.1.4', 14], ['16', 16]]) {
    assert.deepEqual(SOURCE_LAYOUTS[id].rows.map(row => [row.input, row.dest, row.gain]), Array.from({length: width}, (_, i) => [i, i, 1]), id);
  }
});

test('mono: on L and R 3.01 dB down by default, or on C alone', () => {
  const mono = SOURCE_LAYOUTS['1.0'];
  assert.equal(mono.label, 'Mono (L+R)');
  assert.deepEqual(mono.rows.map(row => [row.input, row.dest]), [[0, 0], [0, 1]]);
  for (const row of mono.rows) {
    assert.equal(row.gain, Math.SQRT1_2);
    assert.ok(Math.abs(20 * Math.log10(row.gain) + 3.0103) < 1e-4);
  }
  // Equal power: the two speakers together carry the source's power.
  assert.ok(Math.abs(mono.rows.reduce((sum, row) => sum + row.gain ** 2, 0) - 1) < 1e-12);
  const centre = SOURCE_LAYOUTS['1.0-c'];
  assert.equal(centre.label, 'Mono (C)');
  assert.deepEqual(centre.rows.map(row => [row.input, row.dest, row.gain]), [[0, 2, 1]]);
});

test('5.1.4 puts its tops on the programme\'s tops and leaves the rears empty', () => {
  assert.deepEqual(lands('5.1.4'), ['L', 'R', 'C', 'LFE', 'Ls', 'Rs', 'Ltf', 'Rtf', 'Ltr', 'Rtr']);
  assert.deepEqual(SOURCE_LAYOUTS['5.1.4'].rows.map(row => row.dest), [0, 1, 2, 3, 4, 5, 8, 9, 10, 11]);
});

test('9.1.4 is the programme\'s first fourteen channels as they are', () => {
  // L R C LFE Lss Rss Lrs Rrs Ltf Rtf Ltr Rtr Lw Rw: the sides are the programme's Ls and Rs.
  assert.deepEqual(lands('9.1.4'), ['L', 'R', 'C', 'LFE', 'Ls', 'Rs', 'Lrs', 'Rrs', 'Ltf', 'Rtf', 'Ltr', 'Rtr', 'Lw', 'Rw']);
  assert.deepEqual(SOURCE_LAYOUTS['9.1.4'].rows.map(row => row.dest), Array.from({length: 14}, (_, i) => i));
});

test('9.1.6 takes Pro Tools\' Dolby order to the programme\'s', () => {
  // Source order: L R C LFE Lss Rss Lrs Rrs Lw Rw Ltf Rtf Ltm Rtm Ltr Rtr.
  assert.deepEqual(lands('9.1.6'), ['L', 'R', 'C', 'LFE', 'Ls', 'Rs', 'Lrs', 'Rrs', 'Lw', 'Rw', 'Ltf', 'Rtf', 'Ltm', 'Rtm', 'Ltr', 'Rtr']);
  assert.deepEqual(SOURCE_LAYOUTS['9.1.6'].rows.map(row => row.dest), [0, 1, 2, 3, 4, 5, 6, 7, 12, 13, 8, 9, 14, 15, 10, 11]);
  const byInput = Object.fromEntries(SOURCE_LAYOUTS['9.1.6'].rows.map(row => [row.input, row.dest]));
  assert.deepEqual([byInput[8], byInput[9]], [slot('Lw'), slot('Rw')]);
  assert.deepEqual([byInput[10], byInput[11]], [slot('Ltf'), slot('Rtf')]);
  assert.deepEqual([byInput[12], byInput[13]], [slot('Ltm'), slot('Rtm')]);
  assert.deepEqual([byInput[14], byInput[15]], [slot('Ltr'), slot('Rtr')]);
  // A permutation: all sixteen slots, each once, at unity.
  assert.deepEqual(SOURCE_LAYOUTS['9.1.6'].rows.map(row => row.dest).sort((a, b) => a - b), Array.from({length: 16}, (_, i) => i));
  assert.ok(SOURCE_LAYOUTS['9.1.6'].rows.every(row => row.gain === 1));
});

test('the defaults: sixteen by sixteen by sixteen, and the computer as it always was', () => {
  assert.deepEqual(defaultIo(), {usb: 16, danteRx: 16, danteTx: 16});
  assert.deepEqual(defaultSources(), [{id: 'usb', label: 'Computer', from: 'usb', first: 0, width: 16, layout: '16', map: null, levelDb: 0, offered: null, strip: null}]);
  assert.notEqual(defaultSources(), defaultSources(), 'a fresh list each time');
  assert.notEqual(defaultIo(), defaultIo());
  check(defaultSources());
  assert.equal(domainWidth('usb', {usb: 16, danteRx: 32, danteTx: 16}), 16);
  assert.equal(domainWidth('dante', {usb: 16, danteRx: 32, danteTx: 16}), 32);
});

test('only the untouched default source counts as the default', () => {
  assert.equal(isDefaultUsbOnlySources(defaultSources()), true);
  const renamed = defaultSources(); renamed[0].label = 'Pro Tools';
  assert.equal(isDefaultUsbOnlySources(renamed), true, 'the label is not in what compiles');
  for (const change of [
    s => { s[0].levelDb = -1; }, s => { s[0].id = 'mac'; }, s => { s[0].from = 'dante'; }, s => { s[0].first = 1; },
    s => { s[0].width = 14; s[0].layout = '9.1.4'; }, s => { s[0].layout = '9.1.6'; },
    s => { s[0].map = Array.from({length: 16}, (_, i) => [[i, 0]]); }, s => { s[0].offered = ['speakers']; }, s => { s[0].offered = []; },
    s => { s[0].strip = strip(); }, s => { s.push(source()); }, s => { s.length = 0; },
  ]) { const list = defaultSources(); change(list); assert.equal(isDefaultUsbOnlySources(list), false); }
  assert.equal(isDefaultUsbOnlySources(undefined), false);
  assert.equal(isDefaultUsbOnlySources([null]), false);
});

test('the rows of a source: its first channel added, its level in the gain', () => {
  assert.deepEqual(sourceRows(defaultSources()[0], defaultIo()), Array.from({length: 16}, (_, i) => ({dest: i, input: i, gain: 1})));
  assert.deepEqual(sourceRows(source({first: 8})), [{dest: 0, input: 8, gain: 1}, {dest: 1, input: 9, gain: 1}]);
  const down = sourceRows(source({levelDb: -6}));
  assert.ok(down.every(row => Math.abs(row.gain - 10 ** (-6 / 20)) < 1e-15));
  const mono = sourceRows(source({first: 15, width: 1, layout: '1.0', levelDb: 3.0103}));
  assert.deepEqual(mono.map(row => [row.dest, row.input]), [[0, 15], [1, 15]]);
  assert.ok(mono.every(row => Math.abs(row.gain - 1) < 1e-6), 'the level makes up the 3.01 dB');
  const dolby = sourceRows(source({from: 'dante', first: 16, width: 16, layout: '9.1.6'}), {usb: 16, danteRx: 32, danteTx: 16});
  assert.deepEqual(dolby.map(row => row.input), Array.from({length: 16}, (_, i) => 16 + i));
  assert.deepEqual(dolby.slice(8, 10).map(row => row.dest), [12, 13]);
  assert.throws(() => sourceRows(source({from: 'dante', first: 16, width: 16, layout: '9.1.6'}), defaultIo()), /beyond the Dante inputs/);
  assert.throws(() => sourceRows(source({first: 15}), defaultIo()), /beyond the computer inputs/);
  assert.throws(() => sourceRows(source({layout: 'quad'})), /Unknown source layout/);
});

test('a map of the source\'s own replaces the layout', () => {
  // A stereo pair wanted on the rears, with a little of each on the centre.
  const custom = source({layout: CUSTOM_LAYOUT, map: [[[6, 0], [2, -6]], [[7, 0], [2, -6]]], first: 4, levelDb: -6});
  check([custom]);
  const rows = sourceRows(custom, defaultIo());
  assert.deepEqual(rows.map(row => [row.dest, row.input]), [[6, 4], [2, 4], [7, 5], [2, 5]]);
  assert.ok(Math.abs(rows[0].gain - 10 ** (-6 / 20)) < 1e-15);
  assert.ok(Math.abs(rows[1].gain - 10 ** (-12 / 20)) < 1e-15);
  // A standard layout's name may stay on a source whose map was edited; the map still wins.
  const named = source({map: [[[1, 0]], [[0, 0]]]});
  check([named]);
  assert.deepEqual(sourceRows(named).map(row => [row.dest, row.input, row.gain]), [[1, 0, 1], [0, 1, 1]]);
  // A channel may go nowhere.
  const partial = source({layout: CUSTOM_LAYOUT, map: [[[0, 0]], []]});
  check([partial]);
  assert.deepEqual(sourceRows(partial), [{dest: 0, input: 0, gain: 1}]);
});

test('a map must be one valid entry per channel', () => {
  for (const [map, why] of [
    [[[[0, 0]]], /one entry per channel/],
    ['L R', /one entry per channel/],
    [[[[0, 0]], [[16, 0]]], /invalid or repeated programme channel/],
    [[[[0, 0]], [[-1, 0]]], /invalid or repeated programme channel/],
    [[[[0, 0]], [[1.5, 0]]], /invalid or repeated programme channel/],
    [[[[0, 0], [0, -6]], [[1, 0]]], /invalid or repeated programme channel/],
    [[[[0, 12.1]], [[1, 0]]], /map gain/],
    [[[[0, -61]], [[1, 0]]], /map gain/],
    [[[[0, NaN]], [[1, 0]]], /map gain/],
    [[[[0, '0']], [[1, 0]]], /map gain/],
    [[[[0]], [[1, 0]]], /invalid map for channel 1/],
    [[[[0, 0]], 1], /invalid map for channel 2/],
  ]) assert.throws(() => check([source({layout: CUSTOM_LAYOUT, map})]), why, JSON.stringify(map));
  assert.throws(() => check([source({layout: 'quad', map: [[[0, 0]], [[1, 0]]]})]), /unknown layout/);
  assert.throws(() => check([source({layout: CUSTOM_LAYOUT})]), /unknown layout/, 'custom needs a map');
});

test('validation: how many, their ids and labels, where they come from', () => {
  assert.throws(() => check([]), /1–12 sources/);
  assert.throws(() => check(null), /1–12 sources/);
  const many = n => Array.from({length: n}, (_, i) => source({id: `s${i}`}));
  check(many(12));
  assert.throws(() => check(many(13)), /1–12 sources/);
  assert.equal(SOURCE_LIMITS.sources, 12);
  for (const id of ['Usb', '1st', '', 'a_b', 'a'.repeat(33), 7, undefined]) assert.throws(() => check([source({id})]), /Invalid or duplicate source ID/, String(id));
  for (const id of ['a', 'usb', 'dante-5-1', 'a'.repeat(32)]) check([source({id})]);
  assert.throws(() => check([source(), source()]), /duplicate source ID at 1/);
  for (const label of ['', '   ', 'x'.repeat(65), 5]) assert.throws(() => check([source({label})]), /Labels must contain/);
  for (const from of ['aoip', 'net', undefined]) assert.throws(() => check([source({from})]), /usb or dante/);
  assert.throws(() => check([null]), /Invalid source at 0/);
});

test('validation: a source fits its side of the device', () => {
  check([source({first: 14})]);
  assert.throws(() => check([source({first: 15})]), /channels 16–17 are beyond the 16 computer inputs/);
  assert.throws(() => check([source({first: -1})]), /first channel/);
  assert.throws(() => check([source({first: 0.5})]), /first channel/);
  assert.throws(() => check([source({width: 0})]), /width/);
  assert.throws(() => check([source({width: 3})]), /layout 2.0 has 2 channels, not 3/);
  assert.throws(() => check([source({layout: 'quad'})]), /unknown layout/);
  assert.throws(() => check([source({layout: 'toString'})]), /unknown layout/);
  const wide = {usb: 16, danteRx: 32, danteTx: 16};
  assert.throws(() => check([source({from: 'dante', first: 16})]), /first channel/);
  check([source({from: 'dante', first: 30})], wide);
  assert.throws(() => check([source({from: 'dante', first: 31})], wide), /beyond the 32 Dante inputs/);
  assert.throws(() => check([source({first: 16})], wide), /first channel/, 'the wider Dante side does not widen the computer\'s');
  // Sources may share channels: the same pair as stereo and as a mono fold.
  check([source({id: 'a'}), source({id: 'b'}), source({id: 'c', width: 1, layout: '1.0'})]);
});

test('validation: the widths', () => {
  for (const io of [{usb: 16, danteRx: 16, danteTx: 16}, {usb: 16, danteRx: 32, danteTx: 16}, {usb: 16, danteRx: 32, danteTx: 32}]) assert.equal(validateIo(io), io);
  for (const [io, why] of [
    [null, /Missing/], [[16, 16, 16], /Missing/], [{usb: 8, danteRx: 16, danteTx: 16}, /computer side/],
    [{usb: 16, danteRx: 24, danteTx: 16}, /receive/], [{usb: 16, danteRx: 16}, /transmit/], [{usb: 16, danteRx: '16', danteTx: 16}, /receive/],
  ]) { assert.throws(() => validateIo(io), why); assert.throws(() => check(defaultSources(), io), why); }
});

test('validation: level and the buses a source is offered to', () => {
  for (const levelDb of [-60, 0, 12]) check([source({levelDb})]);
  for (const levelDb of [-60.1, 12.1, NaN, Infinity, '0', null]) assert.throws(() => check([source({levelDb})]), /level: expected -60–12/);
  check([source({offered: ['speakers']})]); check([source({offered: ['phones', 'speakers']})]); check([source({offered: []})]);
  assert.throws(() => check([source({offered: ['mains']})]), /unknown bus/);
  assert.throws(() => check([source({offered: ['speakers', 'speakers']})]), /invalid list of buses/);
  assert.throws(() => check([source({offered: 'speakers'})]), /invalid list of buses/);
  assert.throws(() => check([source({offered: [3]})]), /unknown bus/);
  assert.throws(() => check([source({offered: undefined})]), /invalid list of buses/);
});

test('validation: the reserved input strip', () => {
  check([source({strip: strip()})]);
  const dante = extra => source({from: 'dante', ...extra});
  check([dante({strip: strip({tap: 'print'})})]);
  check([dante({strip: strip({tap: 'monitor'})})]);
  assert.throws(() => check([source({strip: strip({tap: 'print'})})]), /only a Dante source can print/);
  assert.throws(() => check([source({strip: strip({tap: 'both'})})]), /taps monitor or print/);
  assert.throws(() => check([source({strip: undefined})]), /invalid input strip/);
  assert.throws(() => check([source({strip: 'on'})]), /invalid input strip/);
  assert.throws(() => check([source({strip: []})]), /invalid input strip/);
  assert.throws(() => check([source({strip: strip({bypass: 0})})]), /bypass/);
  assert.throws(() => check([source({strip: strip({link: 'none'})})]), /links all/);
  for (const part of ['gate', 'eq', 'comp']) assert.throws(() => check([source({strip: strip({[part]: null})})]), new RegExp(`${part} is missing`));
  // No Dante channel is printed twice; a monitor strip on the same channels is another matter.
  const a = dante({id: 'a', label: 'Vocal', first: 0, strip: strip({tap: 'print'})});
  assert.throws(() => check([a, dante({id: 'b', first: 1, strip: strip({tap: 'print'})})]), /Dante input 2 is already printed by Vocal/);
  check([a, dante({id: 'b', first: 2, strip: strip({tap: 'print'})})]);
  check([a, dante({id: 'b', first: 1, strip: strip({tap: 'monitor'})})]);
  check([a, dante({id: 'b', first: 1})]);
  check([a, source({id: 'b', first: 0, strip: strip()})]);
});

test('adding a source: an id from its label, made distinct, and nothing added when it would not validate', () => {
  const c = createConfig();
  const added = addSource(c, {from: 'usb', layout: '2.0', first: 14, label: 'Talkback'});
  assert.deepEqual(added, {id: 'talkback', label: 'Talkback', from: 'usb', first: 14, width: 2, layout: '2.0', map: null, levelDb: 0, offered: null, strip: null});
  assert.equal(c.sources.length, 2); assert.equal(c.sources[1], added); validateConfig(c);
  assert.equal(addSource(c, {label: 'Talkback'}).id, 'talkback-2');
  assert.equal(addSource(c, {label: 'Talkback'}).id, 'talkback-3');
  assert.equal(addSource(c, {label: '5.1 stems', layout: '5.1'}).id, 'stems');
  assert.equal(addSource(c, {label: '!!!', layout: '1.0'}).id, 'source');
  const plain = addSource(c, {from: 'dante', layout: '7.1.4'});
  assert.deepEqual([plain.id, plain.label, plain.width, plain.first], ['dante-7-1-4', 'Dante 7.1.4', 12, 0]);
  assert.equal(addSource(c, {}).label, 'Computer Stereo');
  const mapped = addSource(c, {id: 'rears', label: 'Rears', map: [[[6, 0]], [[7, 0]]], offered: ['speakers'], levelDb: -3});
  assert.deepEqual([mapped.layout, mapped.width, mapped.offered, mapped.levelDb], ['custom', 2, ['speakers'], -3]);
  validateConfig(c);
  const before = structuredClone(c);
  assert.throws(() => addSource(c, {id: 'usb', layout: '2.0'}), /duplicate source ID/);
  assert.throws(() => addSource(c, {layout: '2.0', first: 15}), /beyond the 16 computer inputs/);
  assert.throws(() => addSource(c, {from: 'dante', layout: '2.0', first: 16}), /first channel/);
  assert.throws(() => addSource(c, {layout: 'quad'}), /Unknown source layout quad/);
  assert.throws(() => addSource(c, {offered: ['nowhere']}), /unknown bus/);
  assert.deepEqual(c, before, 'a refused source changes nothing');
  const full = createConfig();
  for (let n = 0; n < 11; n += 1) addSource(full, {});
  assert.equal(full.sources.length, 12); assert.equal(new Set(full.sources.map(s => s.id)).size, 12); validateConfig(full);
  assert.throws(() => addSource(full, {}), /at most 12 sources/);
  // The caller's map and list are copied, not kept.
  const map = [[[0, 0]], [[1, 0]]], offered = ['speakers'], d = createConfig();
  const copy = addSource(d, {map, offered});
  map[0][0][1] = -6; offered.push('x');
  assert.deepEqual(copy.map, [[[0, 0]], [[1, 0]]]); assert.deepEqual(copy.offered, ['speakers']);
});

test('removing a source: by id, and never the last', () => {
  const c = createConfig();
  addSource(c, {label: 'Talkback'});
  assert.throws(() => removeSource(c, 'nothing'), /Unknown source/);
  assert.equal(removeSource(c, 'usb'), c);
  assert.deepEqual(c.sources.map(s => s.id), ['talkback']); validateConfig(c);
  assert.equal(isDefaultUsbOnlySources(c.sources), false);
  assert.throws(() => removeSource(c, 'talkback'), /at least one source/);
  assert.equal(c.sources.length, 1);
});

test('headroom: the coherent sum of what plays', () => {
  assert.equal(sourceHeadroomDb([]), -Infinity);
  assert.equal(sourceHeadroomDb(undefined), -Infinity);
  assert.equal(sourceHeadroomDb([0]), 0);
  assert.equal(sourceHeadroomDb([{gainDb: 0}]), 0);
  assert.ok(Math.abs(sourceHeadroomDb([-6]) + 6) < 1e-12);
  assert.ok(Math.abs(sourceHeadroomDb([0, 0]) - 6.0206) < 1e-4, 'two at unity: +6.02 dB');
  assert.ok(Math.abs(sourceHeadroomDb([0, 0, 0, 0]) - 12.0412) < 1e-4);
  assert.ok(Math.abs(sourceHeadroomDb([{gainDb: 0}, -6.0206]) - 20 * Math.log10(1.5)) < 1e-5);
  assert.ok(Math.abs(sourceHeadroomDb([12, 12]) - 18.0206) < 1e-4);
  assert.ok(Math.abs(sourceHeadroomDb([0, -Infinity])) < 1e-12, 'a source at silence adds nothing');
  assert.equal(sourceHeadroomDb([-Infinity]), -Infinity);
  // 20 log10 of the sum of the gains, for any set.
  const gains = [-3, -10.5, 2, -24];
  assert.ok(Math.abs(sourceHeadroomDb(gains) - 20 * Math.log10(gains.reduce((sum, db) => sum + 10 ** (db / 20), 0))) < 1e-12);
  assert.throws(() => sourceHeadroomDb([{}]), /gain in dB/);
  assert.throws(() => sourceHeadroomDb([NaN]), /gain in dB/);
  assert.throws(() => sourceHeadroomDb(['0']), /gain in dB/);
});

// ---- Editing helpers and readouts (milestone A6: the Sources tab)

import { firstChoices, channelSpan, setSourceLayout, setSourceFrom, setSourceOffered, sourceOffered, loopbackRisks, sourcePeakDb, sourceReadout, offeredBounds } from './sources.mjs';
import { createHeadphoneBus, removeBus } from './buses.mjs';

test('first channels: every start that keeps the source on its side, shown from 1', () => {
  assert.deepEqual(firstChoices('usb', 16, defaultIo()), [0]);
  assert.equal(firstChoices('usb', 2, defaultIo()).length, 15);
  assert.equal(firstChoices('dante', 2, {usb: 16, danteRx: 32, danteTx: 16}).at(-1), 30);
  assert.deepEqual(firstChoices('usb', 17, defaultIo()), []);
  assert.equal(channelSpan(0, 2), '1–2');
  assert.equal(channelSpan(8, 1), '9');
});

test('a layout sets the width, drops a custom map and keeps the source on its side', () => {
  const c = createConfig();
  addSource(c, {id: 'pair', from: 'usb', layout: '2.0', first: 14});
  setSourceLayout(c, 'pair', '5.1');
  const s = c.sources[1];
  assert.deepEqual([s.layout, s.width, s.first, s.map], ['5.1', 6, 10, null]);
  validateConfig(c);
  s.map = Array.from({length: 6}, (_, i) => [[i, 0]]); s.layout = CUSTOM_LAYOUT;
  setSourceLayout(c, 'pair', '1.0-c');
  assert.deepEqual([s.layout, s.width, s.first, s.map], ['1.0-c', 1, 10, null]);
  validateConfig(c);
  assert.throws(() => setSourceLayout(c, 'pair', '22.2'), /Unknown source layout/);
  assert.throws(() => setSourceLayout(c, 'nope', '2.0'), /Unknown source/);
});

test('a source moves between the computer and Dante, and a printed strip stops printing off Dante', () => {
  const c = createConfig();
  addSource(c, {id: 'pair', from: 'usb', layout: '2.0', first: 14});
  setSourceFrom(c, 'pair', 'dante');
  assert.deepEqual([c.sources[1].from, c.sources[1].first], ['dante', 14]);
  validateConfig(c);
  c.sources[1].strip = {tap: 'print', bypass: false, link: 'all', gate: {}, eq: {}, comp: {}};
  setSourceFrom(c, 'pair', 'usb');
  assert.equal(c.sources[1].strip.tap, 'monitor');
  validateConfig(c);
  assert.throws(() => setSourceFrom(c, 'pair', 'aes'), /usb or dante/);
});

test('offered: every bus is stored as null; removing a bus takes it out of every list', () => {
  let c = createHeadphoneBus(createConfig());
  addSource(c, {id: 'stage', from: 'dante', layout: '2.0'});
  const stage = () => c.sources.find(s => s.id === 'stage');
  assert.equal(sourceOffered(stage(), 'headphones'), true);
  setSourceOffered(c, 'stage', 'speakers', false);
  assert.deepEqual(stage().offered, ['headphones']);
  assert.equal(sourceOffered(stage(), 'speakers'), false);
  setSourceOffered(c, 'stage', 'headphones', false);
  assert.deepEqual(stage().offered, [], 'offered to no one is allowed: it cannot be picked');
  setSourceOffered(c, 'stage', 'headphones', true);
  setSourceOffered(c, 'stage', 'speakers', true);
  assert.equal(stage().offered, null, 'all of them again is every bus, also ones added later');
  assert.throws(() => setSourceOffered(c, 'stage', 'nope', true), /Unknown bus/);
  // A removed bus is pruned, and the preset still validates.
  setSourceOffered(c, 'stage', 'speakers', false);
  c = removeBus(c, 'headphones');
  assert.deepEqual(stage().offered, []);
  validateConfig(c);
});

test('the limit of twelve sources, and the last one stays', () => {
  const c = createConfig();
  for (let n = 1; n < SOURCE_LIMITS.sources; n += 1) addSource(c, {from: 'usb', layout: '1.0'});
  assert.equal(c.sources.length, 12);
  assert.equal(new Set(c.sources.map(s => s.id)).size, 12, 'distinct ids');
  assert.throws(() => addSource(c, {from: 'usb', layout: '1.0'}), /at most 12 sources/);
  validateConfig(c);
});

test('the loop reminder: Dante sources on inputs 1-16, never a USB one', () => {
  const sources = [source({id: 'a', label: 'A', from: 'dante', first: 0, width: 2}), source({id: 'b', label: 'B', from: 'usb', first: 0}),
    source({id: 'c', label: 'C', from: 'dante', first: 14, width: 6, layout: '5.1'}), source({id: 'd', label: 'D', from: 'dante', first: 16})];
  assert.deepEqual(loopbackRisks(sources), [{id: 'a', label: 'A', span: '1–2'}, {id: 'c', label: 'C', span: '15–16'}]);
  assert.deepEqual(loopbackRisks(defaultSources()), []);
  assert.deepEqual(loopbackRisks(sources, 8), [{id: 'a', label: 'A', span: '1–2'}]);
});

test('a source\'s meter: the loudest of its channels in a tap of any width, and its headroom', () => {
  const bank = Array.from({length: 32}, (_, i) => ({peak: -40 + i}));
  assert.equal(sourcePeakDb(bank, 0, 2), -39);
  assert.equal(sourcePeakDb(bank, 30, 2), -9);
  assert.equal(sourcePeakDb(bank.slice(0, 16), 15, 2), null, 'the tap does not reach the source');
  assert.equal(sourcePeakDb(null, 0, 2), null);
  assert.equal(sourcePeakDb([{peak: null}, {peak: -12}], 0, 2), -12);
  assert.deepEqual(sourceReadout(-12, 0), {peakDb: -12, text: 'Peak −12.0 dB · 12.0 dB of headroom', over: false});
  assert.deepEqual(sourceReadout(-12, 6), {peakDb: -6, text: 'Peak −6.0 dB · 6.0 dB of headroom', over: false});
  assert.deepEqual(sourceReadout(-3, 6), {peakDb: 3, text: 'Peak +3.0 dB · over by 3.0 dB', over: true});
  assert.equal(sourceReadout(-60, 0).text, 'No signal');
  assert.equal(sourceReadout(null, 0).text, 'No signal');
  assert.equal(sourceReadout(-Infinity, 12).text, 'No signal');
});

test('the worst case per bus: the coherent sum of every source offered to it', () => {
  const c = createHeadphoneBus(createConfig());
  addSource(c, {id: 'stage', from: 'dante', layout: '2.0', levelDb: 0, offered: ['speakers']});
  const bounds = offeredBounds(c);
  assert.deepEqual(bounds.map(b => [b.id, b.count]), [['speakers', 2], ['headphones', 1]]);
  assert.ok(Math.abs(bounds[0].sumDb - 6.0206) < 1e-3);
  assert.equal(bounds[1].sumDb, 0);
});
