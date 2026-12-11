// The USB return (Milestone D2): the model in sources.mjs, its count in
// changes.mjs, the device helpers in backend.mjs, the view and the compiler's
// indifference to it.
import test from 'node:test';
import assert from 'node:assert/strict';
import { identityReturn, isIdentityReturn, normalizeIo, validateIo, setUsbReturn, resetUsbReturn, setDanteRx, usbReturnOf, defaultIo } from './sources.mjs';
import { createConfig, parsePreset, validateConfig } from './model.mjs';
import { countChanges, usbReturnChanges } from './changes.mjs';
import { usbReturnEngine, deviceIo, deviceUsbReturn, requestUsbReturn, danteRxProblem, requestPreset } from './backend.mjs';
import { sourcesView } from './view-sources.mjs';
import { routingView } from './view-routing.mjs';
import { compile, fileDevices } from '../dsp-compiler/compile.mjs';
import { toYaml } from '../dsp-compiler/yaml.mjs';
import { bridgeArtifact } from '../dsp-compiler/bridge-artifact.mjs';

const wide = () => { const c = createConfig(); setDanteRx(c, 32); return c; };

test('identity: sixteen in order; a missing map is identity', () => {
  assert.deepEqual(identityReturn(), [...Array(16).keys()]);
  assert.equal(isIdentityReturn(undefined), true);
  assert.equal(isIdentityReturn(null), true);
  assert.equal(isIdentityReturn(identityReturn()), true);
  const moved = identityReturn(); moved[0] = 16;
  assert.equal(isIdentityReturn(moved), false);
  assert.equal(isIdentityReturn([0, 1]), false);
  assert.deepEqual(usbReturnOf(defaultIo()), identityReturn());
});

test('normalizeIo: missing becomes identity, -1 and out of range become off', () => {
  assert.deepEqual(normalizeIo({usb: 16, danteRx: 16, danteTx: 16}).usbReturn, identityReturn());
  const io = normalizeIo({usb: 16, danteRx: 16, danteTx: 16, usbReturn: [-1, 20, ...identityReturn().slice(2)]});
  assert.deepEqual(io.usbReturn.slice(0, 3), [null, null, 2]);
  assert.equal(normalizeIo({usb: 16, danteRx: 32, danteTx: 16, usbReturn: [31, ...identityReturn().slice(1)]}).usbReturn[0], 31);
});

test('validateIo checks the map: sixteen entries, each off or a received channel', () => {
  const ok = {...defaultIo(), danteRx: 32, usbReturn: [31, null, ...identityReturn().slice(2)]};
  assert.doesNotThrow(() => validateIo(ok));
  assert.throws(() => validateIo({...defaultIo(), usbReturn: [16, ...identityReturn().slice(1)]}));
  assert.throws(() => validateIo({...defaultIo(), usbReturn: identityReturn().slice(1)}));
  assert.throws(() => validateIo({...defaultIo(), usbReturn: ['1', ...identityReturn().slice(1)]}));
  assert.throws(() => validateIo({...defaultIo(), usbReturn: [1.5, ...identityReturn().slice(1)]}));
});

test('set, reset and the receive width', () => {
  const c = wide();
  setUsbReturn(c, 0, 17); setUsbReturn(c, 1, null); setUsbReturn(c, 2, 0);
  assert.deepEqual(c.io.usbReturn.slice(0, 4), [17, null, 0, 3]);
  validateConfig(c);
  assert.throws(() => setUsbReturn(c, 16, 0));
  assert.throws(() => setUsbReturn(c, 0, 32));
  setDanteRx(c, 16);
  assert.deepEqual(c.io.usbReturn.slice(0, 3), [null, null, 0], 'Dante 18 is gone at 16 wide');
  assert.throws(() => setDanteRx(c, 24));
  resetUsbReturn(c);
  assert.deepEqual(c.io.usbReturn, identityReturn());
});

test('a preset keeps its map through a save; one without a map reads as before', () => {
  const c = wide(); setUsbReturn(c, 5, 30);
  const back = parsePreset(JSON.stringify(c));
  assert.equal(back.io.usbReturn[5], 30);
  const legacy = createConfig();
  assert.equal(parsePreset(JSON.stringify(legacy)).io.usbReturn, legacy.io.usbReturn);
});

test('changes: every moved USB channel is one live change, never a restart', () => {
  const base = wide(), draft = wide();
  assert.deepEqual(usbReturnChanges(base, draft), {live: 0, restart: 0, channels: []});
  setUsbReturn(draft, 0, 20); setUsbReturn(draft, 9, null);
  const ch = usbReturnChanges(base, draft);
  assert.equal(ch.live, 2); assert.equal(ch.restart, 0); assert.deepEqual(ch.channels, [0, 9]);
  assert.equal(countChanges(base, draft), 2);
  // A missing map is identity: no change against an explicit identity.
  const legacy = createConfig(); delete legacy.io.usbReturn;
  const explicit = createConfig(); resetUsbReturn(explicit);
  assert.equal(usbReturnChanges(legacy, explicit).live, 0);
});

const health = (extra = {}) => ({ok: true, stack: 'dante', device: {name: 'USB-AoIP', danteRx: 32, danteTx: 16},
  control: {usbReturn: {available: true, map: identityReturn(), danteRx: 32}}, ...extra});

test('backend: the engine flag, the device widths and the device map', () => {
  assert.equal(usbReturnEngine(health()), true);
  assert.equal(usbReturnEngine({control: {usbReturn: {available: false}}}), false);
  assert.equal(usbReturnEngine(null), false);
  assert.deepEqual(deviceIo(health()), {usb: 16, danteRx: 32, danteTx: 16});
  assert.equal(deviceIo(null), null);
  assert.equal(deviceIo({device: {name: 'x'}}), null, 'an older service says nothing');
  assert.deepEqual(deviceUsbReturn(health()), identityReturn());
  assert.equal(deviceUsbReturn({control: {usbReturn: {map: [0]}}}), null);
});

test('backend: a preset wider than the device is a problem, in words', () => {
  const c = wide(); c.name = 'Wide';
  assert.equal(danteRxProblem(c, health()), '');
  assert.equal(danteRxProblem(c, null), '');
  const narrow = health({device: {name: 'x', danteRx: 16, danteTx: 16}});
  assert.match(danteRxProblem(c, narrow), /Wide is made for 32 Dante receive channels and this device receives 16/);
  assert.equal(danteRxProblem(createConfig(), narrow), '');
});

test('backend: requestUsbReturn posts {map} to /api/apply/usb-return and throws the refusal', async () => {
  const calls = [];
  const fetchOk = async (url, init) => { calls.push({url, init}); return {ok: true, status: 200, json: async () => ({ok: true, id: 'r1'})}; };
  const map = identityReturn(); map[0] = 31;
  assert.equal((await requestUsbReturn(map, fetchOk)).id, 'r1');
  assert.equal(calls[0].url, '/api/apply/usb-return');
  assert.equal(calls[0].init.method, 'POST');
  assert.deepEqual(JSON.parse(calls[0].init.body), {map});
  const refuse = async () => ({ok: false, status: 409, json: async () => ({ok: false, error: 'not now'})});
  await assert.rejects(requestUsbReturn(map, refuse), /not now/);
  await assert.rejects(requestUsbReturn([0], fetchOk), /16 entries/);
});

test('backend: a preset request carries the map only when given', async () => {
  const bodies = [];
  const fetchOk = async (url, init) => { bodies.push(JSON.parse(init.body)); return {ok: true, status: 200, json: async () => ({ok: true})}; };
  await requestPreset('P', 'artifact', 'direct', fetchOk).catch(() => {});
  await requestPreset('P', 'artifact', 'direct', fetchOk, null, identityReturn()).catch(() => {});
  assert.equal('usbReturn' in bodies[0], false);
  assert.deepEqual(bodies[1].usbReturn, identityReturn());
});

const base = {connected: true, sourcesEngine: true, stripsEngine: true, openStrip: null, sourceChanges: null, route: {row: null, col: null}};
const view = (config, extra = {}) => routingView({config, ...base, ...extra});
const sources = (config, extra = {}) => sourcesView({config, ...base, ...extra});
function noInline(html, what) {
  assert.doesNotMatch(html, /\sstyle=/, `${what}: no inline style`);
  assert.doesNotMatch(html, /\son[a-z]+=/, `${what}: no inline handler`);
}
const section = html => html.slice(html.indexOf('class="panel usb-ret-panel"'));
const cells = html => (section(html).match(/data-act="usb-return-cell"/g) || []).length;

test('routing view: 16 x 32 matrix, one crosspoint per row, the bank split, Reset, no inline styles', () => {
  const c = wide(); setUsbReturn(c, 0, 31); setUsbReturn(c, 1, null);
  const html = view(c, {usbReturnEngine: true, deviceIo: {usb: 16, danteRx: 32, danteTx: 16}, danteRxProblem: ''});
  noInline(html, 'usb return');
  const s = section(html);
  assert.match(s, /To the computer \(USB return\)/);
  assert.match(s, /class="route-grid usb-ret-matrix wide"/);
  assert.match(s, /USB ↓ · Dante →/);
  assert.equal(cells(html), 16 * 32);
  assert.equal((s.match(/class="x x-feed on"/g) || []).length, 15, 'USB 2 is off');
  assert.match(s, /data-v="0,31" aria-pressed="true" aria-label="USB 1 from Dante 32, connected">●/);
  assert.match(s, /data-v="1,1" aria-pressed="false" aria-label="USB 2 from Dante 2, off">/);
  assert.match(s, /USB 1<\/span><span class="usb-ret-tag">D32<\/span>/);
  assert.match(s, /USB 2<\/span><span class="usb-ret-tag off">Off<\/span>/);
  assert.equal((s.match(/class="bank-split"/g) || []).length, 17, 'header and sixteen rows split before Dante 17');
  assert.match(s, /data-f="io\.danteRx"[\s\S]*?<option value="32" selected>/);
  assert.match(s, /data-act="usb-return-reset" (?!disabled)/);
  assert.doesNotMatch(html, /usb-ret-engine|usb-ret-width/);
});

test('routing view: 16 wide identity disables Reset, no split; the engine and width warnings', () => {
  const html = view(createConfig(), {usbReturnEngine: false, deviceIo: null, danteRxProblem: 'Wide is made for 32 & more'});
  noInline(html, 'usb return warnings');
  const s = section(html);
  assert.match(s, /class="route-grid usb-ret-matrix"/);
  assert.equal(cells(html), 16 * 16);
  assert.equal((s.match(/class="x x-feed on"/g) || []).length, 16);
  assert.doesNotMatch(s, /bank-split/);
  assert.match(s, /data-act="usb-return-reset" disabled/);
  assert.match(s, /class="banner warn usb-ret-engine"/);
  assert.match(s, /class="banner warn usb-ret-width"[^>]*><strong>Warning:<\/strong> Wide is made for 32 &amp; more/);
});

test('sources view: no USB return section; the Dante receive width and its warning stay', () => {
  const c = wide();
  const html = sources(c, {danteRxProblem: 'Too wide'});
  noInline(html, 'sources');
  assert.doesNotMatch(html, /usb-ret-panel|usb-return-cell|data-f="usb\.return"|To the computer/);
  assert.match(html, /data-f="io\.danteRx"[\s\S]*?<option value="32" selected>/);
  assert.match(html, /class="banner warn usb-ret-width"[^>]*><strong>Warning:<\/strong> Too wide/);
  assert.doesNotMatch(sources(createConfig()), /usb-ret-width/);
});

test('compiler: the USB return changes nothing it emits', () => {
  const plain = createConfig(), moved = wide();
  setDanteRx(moved, 16); setUsbReturn(moved, 0, 15); setUsbReturn(moved, 3, null);
  const build = c => compile(c, fileDevices('in.raw', 'out.raw'));
  const a = build(plain), b = build(moved);
  assert.equal(toYaml(a.config ?? a), toYaml(b.config ?? b));
  assert.equal(bridgeArtifact(a), bridgeArtifact(b));
});

