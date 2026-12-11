import test from 'node:test';
import assert from 'node:assert/strict';
import { createConfig, parsePreset } from './model.mjs';
import {
  identityDanteOut, isIdentityDanteOut, danteOutOf, outputMeters, normalizeIo,
  validateIo, setDanteOut, resetDanteOut, setDanteTx, defaultIo,
} from './sources.mjs';
import { countChanges, danteTxChanges } from './changes.mjs';
import { danteTxEngine, deviceIo, deviceDanteTx, requestDanteTx, danteTxProblem, requestPreset, meterRows } from './backend.mjs';
import { routingView } from './view-routing.mjs';

const wide = () => { const c = createConfig(); setDanteTx(c, 32); return c; };

test('identity, normalizeIo, and validateIo for Dante outputs', () => {
  assert.equal(identityDanteOut().length, 16);
  assert.ok(isIdentityDanteOut(identityDanteOut()));
  assert.ok(isIdentityDanteOut(null));
  assert.ok(isIdentityDanteOut(undefined));
  assert.equal(isIdentityDanteOut([1, 0, ...identityDanteOut().slice(2)]), false);
  assert.deepEqual(danteOutOf(defaultIo()), identityDanteOut());

  const io = normalizeIo({usb: 16, danteRx: 16, danteTx: 16, danteOut: [-1, 20, 2, 2, ...identityDanteOut().slice(4)]});
  assert.deepEqual(io.danteOut.slice(0, 5), [null, null, 2, null, 4], '-1, >= width, and duplicate become null');
  assert.equal(normalizeIo({usb: 16, danteRx: 16, danteTx: 32, danteOut: [31, ...identityDanteOut().slice(1)]}).danteOut[0], 31);

  const ok = {...defaultIo(), danteTx: 32, danteOut: [31, null, ...identityDanteOut().slice(2)]};
  assert.equal(validateIo(ok), ok);
  assert.throws(() => validateIo({...defaultIo(), danteOut: [16, ...identityDanteOut().slice(1)]}));
  assert.throws(() => validateIo({...defaultIo(), danteOut: identityDanteOut().slice(1)}));
  assert.throws(() => validateIo({...defaultIo(), danteOut: [0, 0, ...identityDanteOut().slice(2)]}), /two outputs/);
  assert.throws(() => validateIo({...defaultIo(), danteOut: ['1', ...identityDanteOut().slice(1)]}));
  assert.throws(() => validateIo({...defaultIo(), danteOut: [1.5, ...identityDanteOut().slice(1)]}));
});

test('setDanteOut swaps on collision, unassigns to null, and setDanteTx drops out-of-range', () => {
  const c = wide();
  setDanteOut(c, 0, 1);
  assert.equal(c.io.danteOut[0], 1);
  assert.equal(c.io.danteOut[1], 0, 'output 2 took output 1 old slot (swap on collision)');

  setDanteOut(c, 2, 20);
  assert.equal(c.io.danteOut[2], 20);
  assert.equal(c.io.danteOut[0], 1);
  setDanteOut(c, 3, null);
  assert.equal(c.io.danteOut[3], null);

  setDanteTx(c, 16);
  assert.equal(c.io.danteOut[2], null, 'Dante 21 dropped when transmit narrows to 16');
  assert.equal(c.io.danteOut[0], 1);

  resetDanteOut(c);
  assert.deepEqual(c.io.danteOut, identityDanteOut());
  assert.throws(() => setDanteOut(c, 0, 16));
  assert.throws(() => setDanteOut(c, 16, 0));

  const legacy = createConfig();
  assert.equal(parsePreset(JSON.stringify(legacy)).io.danteOut, undefined);
  const back = parsePreset(JSON.stringify(wide()));
  assert.equal(back.io.danteTx, 32);
});

test('danteTxChanges and countChanges treat Dante outputs as live edits', () => {
  const base = createConfig(), draft = structuredClone(base);
  assert.deepEqual(danteTxChanges(base, draft), {live: 0, restart: 0, channels: []});
  setDanteOut(draft, 0, 4);
  assert.deepEqual(danteTxChanges(base, draft), {live: 2, restart: 0, channels: [0, 4]});
  assert.equal(countChanges(base, draft), 2);
});

test('outputMeters remaps physical dante-playback channels to logical outputs', () => {
  const bank = Array.from({length: 32}, (_, i) => ({peak: -30 + i * 0.5, hold: -30 + i * 0.5, clip: i === 25}));
  assert.equal(outputMeters(null, identityDanteOut()), null);
  assert.equal(outputMeters(bank, null).length, 16);
  const swapped = identityDanteOut();
  swapped[0] = 25;
  swapped[1] = null;
  const remapped = outputMeters(bank, swapped);
  assert.equal(remapped.length, 16);
  assert.equal(remapped[0].peak, -30 + 25 * 0.5);
  assert.equal(remapped[0].clip, true);
  assert.equal(remapped[1], null);
  assert.equal(remapped[2].peak, -30 + 2 * 0.5);
});

const health = (extra = {}) => ({
  ok: true, stack: 'dante', device: {name: 'USB-AoIP', danteRx: 16, danteTx: 32},
  control: {danteTx: {available: true, map: identityDanteOut(), danteTx: 32}}, ...extra,
});

test('backend helpers: danteTxEngine, deviceIo, deviceDanteTx, danteTxProblem, meterRows, requestDanteTx, requestPreset', async () => {
  assert.equal(danteTxEngine(health()), true);
  assert.equal(danteTxEngine({control: {danteTx: {available: false}}}), false);
  assert.equal(danteTxEngine(null), false);
  assert.deepEqual(deviceIo(health()), {usb: 16, danteRx: 16, danteTx: 32});
  assert.deepEqual(deviceDanteTx(health()), identityDanteOut());
  assert.equal(deviceDanteTx({control: {danteTx: {map: [0]}}}), null);

  const c = wide();
  assert.equal(danteTxProblem(c, health()), '');
  const narrow = health({device: {name: 'x', danteRx: 16, danteTx: 16}});
  assert.match(danteTxProblem(c, narrow), /32 Dante transmit channels and this device transmits 16/);

  const tap = n => ({peakDb: Array.from({length: n}, (_, i) => -40 + i), rmsDb: Array(n).fill(-50), clipped: Array(n).fill(0)});
  const rows = meterRows({taps: {'usb-capture': tap(16), 'dante-playback': tap(32), 'dante-capture': tap(32)}});
  assert.equal(rows[1].id, 'to-network');
  assert.equal(rows[1].channels, 32);
  assert.equal(rows[1].bank[31].peak, -40 + 31);

  const bodies = [];
  const fetchMock = async (url, init) => { bodies.push({url, body: JSON.parse(init.body)}); return {ok: true, json: async () => ({ok: true, id: '1'})}; };
  await requestDanteTx(identityDanteOut(), fetchMock);
  assert.equal(bodies[0].url, '/api/apply/dante-tx');
  await requestPreset('Room', 'usb16x16-dsp 1\nend\n', 'direct', fetchMock, null, null, [31, ...identityDanteOut().slice(1)]);
  assert.equal(bodies[1].body.danteTx[0], 31);
});

const base = {connected: true, sourcesEngine: true, stripsEngine: true, usbReturnEngine: true, openStrip: null, sourceChanges: null, route: {row: null, col: null}};
const view = (config, extra = {}) => routingView({config, ...base, ...extra});
const section = html => html.slice(html.indexOf('class="panel dante-out-panel"'), html.indexOf('class="panel usb-ret-panel"'));

test('routingView renders Dante outputs above USB return with 8-ch bank dividers and swap summary', () => {
  const c = wide(); setDanteOut(c, 0, 20); setDanteOut(c, 1, null);
  const html = view(c, {danteTxEngine: true, deviceIo: {usb: 16, danteRx: 16, danteTx: 32}, danteTxProblem: ''});
  assert.doesNotMatch(html, /\sstyle=/);
  assert.doesNotMatch(html, /\son[a-z]+=/);
  const s = section(html);
  assert.ok(html.indexOf('Dante outputs') < html.indexOf('To the computer (USB return)'));
  assert.match(s, /custom patch/);
  assert.match(s, /Picking one already in use swaps the two/);
  assert.match(s, /class="route-grid usb-ret-matrix dante-out-matrix wide"/);
  assert.equal((s.match(/data-act="dante-out-cell"/g) || []).length, 16 * 32);
  assert.match(s, /data-v="0,20" aria-pressed="true"/);
  assert.match(s, /· 21<\/span>/);
  assert.match(s, /class="usb-ret-tag off">Off<\/span>/);
  assert.equal((s.match(/class="bank-split"/g) || []).length, 17, 'split before Dante 17');
  assert.equal((s.match(/class="bank-group"/g) || []).length, 34, '8ch groups before Dante 9 and 25');
  assert.match(s, /data-f="io\.danteTx"[\s\S]*?<option value="32" selected>/);
  assert.doesNotMatch(s, /dante-out-engine|dante-out-width/);

  const defHtml = view(createConfig(), {danteTxEngine: false, deviceIo: null, danteTxProblem: 'Too wide TX'});
  const ds = section(defHtml);
  assert.match(ds, /outputs 1–16 on Dante 1–16/);
  assert.match(ds, /data-act="dante-out-reset" disabled/);
  assert.match(ds, /class="banner warn dante-out-engine"/);
  assert.match(ds, /class="banner warn dante-out-width"[^>]*><strong>Warning:<\/strong> Too wide TX/);
});
