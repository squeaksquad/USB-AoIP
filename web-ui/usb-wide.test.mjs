import test from 'node:test';
import assert from 'node:assert/strict';
import { deviceReturnHigh, deviceTxDirect, composeReturn, composeTx, effectiveDirect, setReturnHigh, setTxDirect } from './usb-wide.mjs';
import { routingView } from './view-routing.mjs';
import { createConfig } from './model.mjs';
import { setDanteRx, setDanteTx, setDanteOut } from './sources.mjs';
import { requestUsbReturn, requestDanteTx } from './backend.mjs';

const ID = Array.from({length: 16}, (_, n) => n);
const HIGH = ID.map(n => n + 16);
const wide = (extra = {}) => ({control: {
  usbReturn: {available: true, map: ID, danteRx: 32, usb: 32, high: HIGH, ...extra.usbReturn},
  danteTx: {available: true, map: ID, danteTx: 32, usb: 32, direct: HIGH, ...extra.danteTx}}});

test('a 16-channel device reports nothing wide', () => {
  const narrow = {control: {usbReturn: {available: true, map: ID, danteRx: 32}, danteTx: {available: true, map: ID, danteTx: 32}}};
  assert.equal(deviceReturnHigh(narrow), null);
  assert.equal(deviceTxDirect(narrow), null);
  assert.equal(deviceReturnHigh(null), null);
  assert.equal(deviceTxDirect(undefined), null);
});

test('a 32-channel device reports USB 17-32', () => {
  assert.deepEqual(deviceReturnHigh(wide()), HIGH);
  assert.deepEqual(deviceTxDirect(wide()), HIGH);
  assert.equal(deviceReturnHigh(wide({usbReturn: {high: [0]}})), null, 'malformed is ignored');
  assert.equal(deviceTxDirect(wide({danteTx: {direct: [...ID.slice(1), 'x']}})), null);
  const copy = deviceReturnHigh(wide()); copy[0] = null;
  assert.deepEqual(deviceReturnHigh(wide()), HIGH, 'a copy, not health itself');
});

test('composeReturn: 16 alone, or 32 with the high half; entries past the receive side go off', () => {
  assert.deepEqual(composeReturn(ID, null), ID);
  assert.deepEqual(composeReturn(ID, HIGH), [...ID, ...HIGH]);
  assert.deepEqual(composeReturn([20, ...ID.slice(1)], HIGH, 16), [null, ...ID.slice(1), ...Array(16).fill(null)]);
});

test('composeTx: outputs win a transmit channel a direct source also names', () => {
  assert.deepEqual(composeTx(ID, null), ID);
  assert.deepEqual(composeTx(ID, HIGH), [...ID, ...HIGH]);
  const direct = [0, 31, ...Array(14).fill(null)];
  assert.deepEqual(effectiveDirect(ID, direct), [null, 31, ...Array(14).fill(null)]);
  const sent = composeTx(ID, direct);
  assert.equal(sent.length, 32);
  const used = sent.filter(v => v !== null);
  assert.equal(new Set(used).size, used.length, 'each transmit channel once across all 32');
  assert.deepEqual(composeTx(ID, [31, ...Array(15).fill(null)], 16).slice(16), Array(16).fill(null), 'past a 16-wide transmit side');
});

test('setReturnHigh toggles one input and checks its bounds', () => {
  const next = setReturnHigh(HIGH, 0, 3);
  assert.equal(next[0], 3);
  assert.equal(HIGH[0], 16, 'a new list');
  assert.equal(setReturnHigh(HIGH, 15, null)[15], null);
  assert.throws(() => setReturnHigh(HIGH, 16, 0), /USB 33/);
  assert.throws(() => setReturnHigh(HIGH, 0, 32), /Dante 1–32/);
});

test('setTxDirect refuses an output\'s channel and takes one from another direct source', () => {
  const out16 = [...ID.slice(0, 15), null];
  assert.throws(() => setTxDirect(HIGH, out16, 0, 3), /used by output 4/);
  const free = setTxDirect(HIGH, out16, 0, 15);
  assert.equal(free[0], 15);
  const taken = setTxDirect(HIGH, ID, 1, 16);
  assert.deepEqual(taken.slice(0, 2), [null, 16], 'the other direct source gives it up');
  assert.equal(setTxDirect(HIGH, ID, 2, null)[2], null);
  assert.throws(() => setTxDirect(HIGH, ID, -1, null));
});

// ----------------------------------------------------------------- the views

const S = {connected: true, sourcesEngine: true, stripsEngine: true, usbReturnEngine: true, danteTxEngine: true, openStrip: null,
  sourceChanges: null, route: {row: null, col: null}, deviceIo: {usb: 16, danteRx: 32, danteTx: 32}};
const wideConfig = () => { const c = createConfig(); setDanteRx(c, 32); setDanteTx(c, 32); return c; };
const txSection = html => html.slice(html.indexOf('class="panel dante-out-panel"'), html.indexOf('class="panel usb-ret-panel"'));
const retSection = html => html.slice(html.indexOf('class="panel usb-ret-panel"'));

test('16 channels: the routing view is the same with the wide fields null', () => {
  for (const config of [createConfig(), wideConfig()]) {
    const html = routingView({config, ...S});
    assert.equal(routingView({config, ...S, returnHigh: null, txDirect: null}), html);
    assert.doesNotMatch(html, /USB 17|direct|usb-return-high-cell|dante-direct-cell/);
  }
});

test('32 channels: the return selector draws USB 1-32', () => {
  const high = [...HIGH]; high[0] = 2; high[15] = null;
  const html = retSection(routingView({config: wideConfig(), ...S, returnHigh: high}));
  assert.equal((html.match(/data-act="usb-return-cell"/g) || []).length, 16 * 32);
  assert.equal((html.match(/data-act="usb-return-high-cell"/g) || []).length, 16 * 32);
  assert.match(html, /rows the computer's thirty-two USB inputs/);
  assert.match(html, /USB 17–32 are this device's patch, not the preset's\./);
  assert.match(html, /17 USB 17<\/span><span class="usb-ret-tag">D3</);
  assert.match(html, /32 USB 32<\/span><span class="usb-ret-tag off">Off</);
  assert.match(html, /data-act="usb-return-high-cell" data-v="0,2" aria-pressed="true"/);
  assert.doesNotMatch(html, /\sstyle=/);
});

test('32 channels: the Dante TX matrix draws USB 17-32 direct with the note', () => {
  const c = wideConfig(); setDanteOut(c, 0, 20);   // output 1 on Dante 21: direct USB 21 (on 20) gives way
  const html = txSection(routingView({config: c, ...S, txDirect: HIGH}));
  assert.equal((html.match(/data-act="dante-direct-cell"/g) || []).length, 16 * 32);
  assert.match(html, /each of the 16 outputs and USB 17–32 is sent on/);
  assert.match(html, /USB 17–32 are sent direct: they bypass the processor and are not delay-aligned with the processed outputs\./);
  assert.match(html, /17 USB 17 direct<\/span><span class="usb-ret-tag">· 17</);
  assert.match(html, /21 USB 21 direct<\/span><span class="usb-ret-tag off">Off</, 'its channel is an output\'s');
  assert.match(html, /data-act="dante-direct-cell" data-v="0,20" aria-pressed="false" disabled title="Dante 21 is used by output 1"/);
  assert.doesNotMatch(html, /\sstyle=/);
  assert.doesNotMatch(html, /\son[a-z]+=/);
});

test('requests take 32 entries', async () => {
  const bodies = [];
  const fetchOk = async (url, init) => { bodies.push({url, body: JSON.parse(init.body)}); return {ok: true, status: 200, json: async () => ({ok: true, id: 'r'})}; };
  await requestUsbReturn([...ID, ...HIGH], fetchOk);
  await requestDanteTx([...ID, ...Array(16).fill(null)], fetchOk);
  assert.deepEqual(bodies.map(b => [b.url, b.body.map.length]), [['/api/apply/usb-return', 32], ['/api/apply/dante-tx', 32]]);
  await assert.rejects(requestUsbReturn(ID.slice(1), fetchOk), /16 entries/);
  await assert.rejects(requestDanteTx([...ID, 0], fetchOk), /16 entries/);
});
