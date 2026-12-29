// The views are pure (state in, HTML text out), so they run here with no
// browser. These tests pin what phase 1 of docs/web/REDESIGN-2026-11.md
// promises about them: no inline styles, and no control for a feature the
// engine does not have.
import test from 'node:test';
import assert from 'node:assert/strict';
import { createConfig } from './model.mjs';
import { createHeadphoneBus, addSpeakerSet } from './buses.mjs';
import { LAYOUTS, blankConfig, applyLayout } from './workflows.mjs';
import { statusCards, meterRows, systemFacts } from './backend.mjs';
import { presetRows } from './presets.mjs';
import { statusView } from './view-status.mjs';
import { outputsView, eqView, thumbPoints, thumbPath } from './view-outputs.mjs';
import { routingView, crosspoint } from './view-routing.mjs';
import { setsView } from './view-sets.mjs';
import { bassView } from './view-bass.mjs';
import { chooserView } from './view-chooser.mjs';
import { systemView, actionsPanel, safetyPanel, clockTimestampsPanel, sampleRatePanel } from './view-system.mjs';
import { ACTION_KINDS } from './actions.mjs';
import { reduceMonitor, monitorValues, controlRoom, setLabels, safetyNotes } from './monitor.mjs';
import { controlRoomView, controlUnavailableView } from './view-control.mjs';

function state(config = createConfig(), extra = {}) {
  return {
    config, connected: false, dante: false, changes: 0,
    cards: statusCards(null), rows: meterRows(null), meterNote: 'Not connected: no levels to show.', meterCaption: 'Peak level',
    eqOpen: null, band: 0, eqClipboard: null, eqImport: null, confirmResetAll: false,
    align: {open: false, unit: 'm', text: [], preview: null, error: '', note: ''},
    headphoneIds: config.buses.filter(b => b.kind === 'headphones').flatMap(b => b.outputIds),
    route: {row: null, col: null}, setDetail: null, polarity: null,
    chooser: null, layouts: LAYOUTS.map(l => ({id: l.id, label: l.label, outputs: l.routing.length, fits: true})),
    facts: systemFacts(null), big: false, busy: false, shutdownRequested: false, rebootRequested: false, actions: [], actionNote: null, canApply: false, applyReason: '', outage: 'audio stops',
    presetRows: presetRows({stored: {'Room A': {}}}), editing: null, applyLine: '', applySteps: [],
    logServices: [['all', 'All']], logService: 'all', logQuery: '', logBusy: false, logText: '', logShown: '', logCount: '',
    ...extra,
  };
}
const phones = () => createHeadphoneBus(createConfig());
// The mains in 5.1 sharing their sub with a nearfield pair, and headphones.
const twoSets = (subShare = 'main') => createHeadphoneBus(addSpeakerSet(applyLayout(createConfig(), '5.1'), {layoutId: subShare === 'own' ? '2.1' : 'stereo', outputIds: subShare === 'own' ? [6, 7, 8] : [6, 7], subShare, label: 'Nearfield'}), 'phones', [14, 15]);
const addForm = config => ({label: '', layoutId: 'stereo', subShare: 'main', outputIds: [6, 7], error: ''});
const addLayouts = LAYOUTS.map(l => ({id: l.id, label: l.label, subs: l.subs, choices: l.subs ? ['main', 'none', 'own'] : ['main', 'none'], size: l.routing.filter(x => x !== null).length, fits: true}));
const everyView = () => {
  const withPhones = phones();
  return [
    statusView(state()),
    outputsView(state()), outputsView(state(withPhones, {eqOpen: 14, eqImport: {text: '', error: '', note: '', ready: false}, align: {open: true, unit: 'ft', text: ['3'], preview: {delays: [0], limited: [], farthest: 3}, error: '', note: ''}, confirmResetAll: true})),
    eqView(state(withPhones, {eqOpen: 14, eqImport: {text: '', error: '', note: '', ready: false}})), eqView(state(createConfig(), {eqOpen: 0, band: 3})),
    routingView(state()), routingView(state(withPhones, {route: {row: 3, col: 0}})), routingView(state(withPhones, {route: {row: 14, col: null}})), routingView(state(createConfig(), {route: {row: null, col: 2}})),
    setsView(state()), setsView(state(withPhones, {setDetail: 'headphones'})),
    setsView(state(twoSets(), {mainSubs: 1})), setsView(state(twoSets('own'), {mainSubs: 1})),
    setsView(state(applyLayout(createConfig(), '5.1'), {mainSubs: 1, addSet: addForm(), addSetLayouts: addLayouts})),
    bassView(state(twoSets())), routingView(state(twoSets(), {route: {row: 3, col: 0}})), outputsView(state(twoSets())),
    chooserView(state(twoSets(), {chooser: {mode: 'layout', layoutId: 'stereo', name: '', error: ''}, chooserNotes: ['Nearfield shares the main subwoofer; with no subwoofer in Stereo (2.0) it plays full range.']})),
    bassView(state()), bassView(state(blankConfig())),
    chooserView(state(createConfig(), {chooser: {mode: 'new', layoutId: '5.1', name: 'New', error: ''}, changes: 2})),
    chooserView(state(createConfig(), {chooser: {mode: 'layout', layoutId: null, name: '', error: ''}})),
    systemView(state()), systemView(state(createConfig(), {connected: true, canApply: true})),
  ];
};
const actionViews = () => {
  const online = extra => systemView(state(createConfig(), {connected: true, canApply: true, actions: [...ACTION_KINDS], ...extra}));
  return [online(), online({busy: true, actionNote: {text: 'Restarting audio…', tone: 'busy'}}), online({actionNote: {text: 'Restart audio failed: <x>', tone: 'bad'}}), online({rebootRequested: true}), online({shutdownRequested: true})];
};

test('no view writes an inline style or an inline handler', () => {
  for (const html of [...everyView(), ...actionViews()]) {
    assert.doesNotMatch(html, /\sstyle\s*=/i);
    assert.doesNotMatch(html, /\son[a-z]+\s*=/i);
  }
});

test('Status: the clock card of a running clock service that does not publish its lock reads Running, without jargon', () => {
  const health = clock => ({stack: 'dante', services: {statime: {unit: 'u', state: 'active'}}, clock});
  // The clock card alone: the other cards of this bare health say Unknown.
  const draw = clock => statusView(state(createConfig(), {connected: true, dante: true, cards: statusCards(health(clock))})).split('data-card="rate"')[0];
  const running = draw({state: 'unknown', detail: 'Statime runs at loglevel warn, which does not log gaining or losing a clock leader', timestamps: {mode: 'hardware'}});
  assert.match(running, />Running</); assert.match(running, /Statime active · hardware timestamps/);
  assert.doesNotMatch(running, /loglevel|Clock state unknown|>Unknown</);
  assert.match(draw({state: 'unknown', detail: 'x', timestamps: {mode: 'software'}}), /Statime active · software timestamps/);
  assert.match(draw({state: 'unknown', detail: 'x'}), /Statime active · lock state not published/);
  const locked = draw({state: 'locked', detail: 'following leader 00-1d-c1'});
  assert.match(locked, />Locked</); assert.match(locked, /following leader 00-1d-c1/);
  assert.doesNotMatch(locked, /title=/);
  const named = draw({state: 'locked', detail: 'following FF-PULSE-16-DX', leader: '001dc11d27dc00000001', leaderName: 'FF-PULSE-16-DX'});
  assert.match(named, />Locked</); assert.match(named, />Following FF-PULSE-16-DX</);
  assert.match(named, /data-card="clock" title="Leader ID 001dc11d27dc00000001"/);
  assert.equal(named.match(/FF-PULSE-16-DX/g).length, 1, 'the name is said once');
  assert.doesNotMatch(named, /following FF-PULSE/);
  assert.match(draw({state: 'locked', leader: '"><b>', leaderName: '<img src=x>'}), /title="Leader ID &quot;&gt;&lt;b&gt;">[\s\S]*Following &lt;img src=x&gt;/);
  assert.match(draw({state: 'no-leader', detail: 'no clock leader has been heard on the network'}), />No leader</);
  const looking = draw({state: 'unknown', detail: 'looking for a clock leader'});
  assert.match(looking, />Searching</); assert.match(looking, /Looking for a clock leader/);
});

test('what the engine lacks is left out, not shown disabled', () => {
  const all = everyView().join('\n');
  for (const absent of [/solo/i, /\bdim\b/i, /talkback/i, /calibration noise/i, /\bgate\b/i, /control room/i, /restart (audio|clock)\b(?! on)/i, /support bundle/i, /change password/i, /reboot/i, /sample rate.*<select/i]) {
    assert.doesNotMatch(all, absent);
  }
  assert.doesNotMatch(all, /data-act="(solo|dim|mute)"/);
  assert.doesNotMatch(all, /\bbus(es)?\b/i, '"bus" is not used in labels');
});

test('Outputs: one row per output in use, each with level, delay, polarity, EQ and on or off', () => {
  const html = outputsView(state());
  assert.equal((html.match(/class="out-row [^"]*" data-row=/g) || []).length, 13);
  for (const field of ['out.label', 'out.gainDb', 'out.delayMs']) assert.equal((html.match(new RegExp(`data-f="${field}"`, 'g')) || []).length, 13);
  for (const act of ['pol', 'eq-open', 'onoff']) assert.equal((html.match(new RegExp(`data-act="${act}"`, 'g')) || []).length, 13);
  assert.match(html, /Not in use/);
  const off = createConfig(); off.outputs[0].mute = true;
  assert.match(outputsView(state(off)), /data-act="onoff" data-i="0" aria-pressed="false"[^>]*>Off</);
  assert.equal(thumbPoints(createConfig().outputs[0], false).split(' ').length, 29);
});

test('Routing: the three kinds of crosspoint come from the preset model', () => {
  const config = phones();
  assert.deepEqual(crosspoint(config, 0, 0), {kind: 'feed', on: true, text: '●'});
  assert.equal(crosspoint(config, 0, 1).on, false);
  assert.deepEqual(crosspoint(config, 3, 0), {kind: 'bass', on: true, level: 0, text: '0.0'});
  assert.equal(crosspoint(config, 13, 0).kind, 'none');
  const pair = crosspoint(config, 14, 0);
  assert.equal(pair.kind, 'pair'); assert.equal(pair.on, true); assert.equal(pair.ear, 0);
  config.buses.at(-1).inputMode = 'downmix';
  assert.equal(crosspoint(config, 15, 2).text, '-3.0');
  const html = routingView(state(config));
  assert.equal((html.match(/data-act="route-cell"/g) || []).length, 256);
  assert.match(html, /Dante outputs/, 'the Dante outputs map is patched in Routing');
  assert.match(html, /To the computer \(USB return\)/, 'the USB return is patched in Routing');
  assert.doesNotMatch(html, /reaches the computer unchanged/);
  assert.match(html, /Patch the sixteen logical outputs onto Dante transmit channels/);
});

test('Bass management: no subwoofer, nothing to manage; with one, a row per source', () => {
  assert.match(bassView(state(blankConfig())), /no subwoofer/);
  const html = bassView(state());
  assert.equal((html.match(/class="bass-row /g) || []).length, 13, 'eleven speakers, LFE, and the header');
  assert.match(html, /cols-2/);
});

test('System: only what the device can do today', () => {
  const offline = systemView(state(createConfig(), {actions: [...ACTION_KINDS]}));
  assert.doesNotMatch(offline, /data-act="sys-action"|id="actions-panel"/, 'not connected: no Actions panel, whatever the last list said');
  assert.match(offline, /Presets in this browser/);
  const online = systemView(state(createConfig(), {connected: true, canApply: true, actions: ['shutdown']}));
  assert.match(online, /data-act="sys-action" data-v="shutdown"/);
  assert.match(online, /Larger controls/);
  assert.match(online, /Last change to the device/);
  assert.doesNotMatch(systemView(state(createConfig(), {connected: true, canApply: true})), /id="actions-panel"/, 'an empty list: no panel');
  assert.doesNotMatch(systemView(state(createConfig(), {connected: true, canApply: true})), /id="clock-timestamps-panel"/, 'no timestamps control: no panel');
  const hw = clockTimestampsPanel(state(createConfig(), {connected: true, ptpTimestamps: {mode: 'hardware', hardwareAvailable: true, interface: 'eth0', changeable: true, busy: false}}));
  assert.match(hw, /data-act="ptp-ts" data-v="hardware" aria-pressed="true"/);
  assert.match(hw, /eth0 has a hardware PTP clock/);
  const noHw = clockTimestampsPanel(state(createConfig(), {connected: true, ptpTimestamps: {mode: 'software', hardwareAvailable: false, interface: 'end0', changeable: true, busy: false}}));
  assert.match(noHw, /data-act="ptp-ts" data-v="hardware" aria-pressed="false" disabled/);
  assert.match(noHw, /end0 has no hardware PTP clock/);
});

test('System: the sample-rate switcher shows the offered rates, the running one pressed', () => {
  const sr = (extra = {}) => ({rates: [44100, 48000, 88200, 96000], rate: 48000, busy: false, note: null, ...extra});
  const html = sampleRatePanel(state(createConfig(), {connected: true, outage: 'audio stops for a few seconds', sampleRate: sr()}));
  assert.match(html, /id="sample-rate-panel"/);
  const buttons = [...html.matchAll(/<button type="button" data-act="sample-rate" data-v="(\d+)" aria-pressed="(true|false)"\s*>([^<]+)<\/button>/g)].map(m => [m[1], m[2], m[3]]);
  assert.deepEqual(buttons, [['44100', 'false', '44.1 kHz'], ['48000', 'true', '48 kHz'], ['88200', 'false', '88.2 kHz'], ['96000', 'false', '96 kHz']]);
  assert.match(html, /restarts audio \(audio stops for a few seconds\)/);
  assert.match(html, /USB-AoIP to follow/);
  assert.match(html, /Dante devices too when Follow is on/);
  assert.doesNotMatch(html, /style=|onclick=/i, 'no inline styles or handlers');
  const busy = sampleRatePanel(state(createConfig(), {connected: true, sampleRate: sr({busy: true, note: {text: 'Switching to 96 kHz…', tone: 'busy'}})}));
  assert.equal([...busy.matchAll(/data-act="sample-rate"[^>]* disabled/g)].length, 4, 'every button off while a change is under way');
  assert.match(busy, /class="action-note tone-busy">Switching to 96 kHz…/);
  // The Dante follow switch: drawn only when the service reports it.
  assert.doesNotMatch(html, /dante-follow/);
  const withFollow = f => sampleRatePanel(state(createConfig(), {connected: true, sampleRate: sr({follow: f})}));
  assert.match(withFollow({available: true, on: true, reason: ''}), /data-act="dante-follow" aria-pressed="true"\s*>Follow: on</);
  assert.match(withFollow({available: true, on: false, reason: ''}), /data-act="dante-follow" aria-pressed="false"\s*>Follow: off</);
  assert.match(withFollow({available: false, on: false, reason: 'MADI <x>'}), /MADI &lt;x&gt;[\s\S]*data-act="dante-follow" aria-pressed="false" disabled/);
  // Nothing to switch between, not connected, or not offered (AES67, monitor role): no panel.
  assert.equal(sampleRatePanel(state(createConfig(), {connected: true, sampleRate: sr({rates: [48000]})})), '');
  assert.equal(sampleRatePanel(state(createConfig(), {connected: false, sampleRate: sr()})), '');
  assert.equal(sampleRatePanel(state(createConfig(), {connected: true, sampleRate: null})), '');
  assert.match(systemView(state(createConfig(), {connected: true, canApply: true, sampleRate: sr()})), /id="sample-rate-panel"/);
  assert.doesNotMatch(systemView(state(createConfig(), {connected: true, canApply: true})), /id="sample-rate-panel"/);
});

test('Actions: each action the device lists, in order, and nothing it does not', () => {
  const kinds = html => [...html.matchAll(/data-act="sys-action" data-v="([^"]+)"/g)].map(m => m[1]);
  const subsets = [[], ...ACTION_KINDS.map(kind => [kind]), ['shutdown', 'bundle'], ['reboot', 'restart-audio', 'password'], [...ACTION_KINDS].reverse()];
  for (const subset of subsets) {
    const html = actionsPanel(state(createConfig(), {connected: true, actions: subset}));
    assert.deepEqual(kinds(html), ACTION_KINDS.filter(kind => subset.includes(kind)), subset.join());
    if (!subset.length) assert.equal(html, '');
  }
  const all = actionsPanel(state(createConfig(), {connected: true, actions: [...ACTION_KINDS, 'format-disk']}));
  assert.doesNotMatch(all, /format-disk/);
  assert.match(all, /<span role="status" class="action-note">/);
  for (const label of ['Restart audio', 'Restart clock service', 'Download support bundle', 'Change page password', 'Reboot the Pi', 'Shut down the Pi']) assert.match(all, new RegExp(`>${label}</button>`));
  assert.match(all, /class="caution" data-act="sys-action" data-v="reboot"/);
  assert.match(all, /class="danger" data-act="sys-action" data-v="shutdown"/);
  assert.match(all, /audio stops/, 'the stack\'s outage words');
  assert.doesNotMatch(all, /disabled/);
  assert.doesNotMatch(actionsPanel(state(createConfig(), {connected: true, actions: ['bundle']})), /reboot|shut down|password|restart/i, 'what is not listed is left out, not disabled');
});

test('Actions: busy disables every button; the note is the receipt\'s, escaped', () => {
  const busy = actionsPanel(state(createConfig(), {connected: true, busy: true, actions: [...ACTION_KINDS], actionNote: {text: 'Restarting audio…', tone: 'busy'}}));
  assert.equal((busy.match(/data-act="sys-action"[^>]*disabled>/g) || []).length, 6);
  assert.match(busy, /class="action-note tone-busy">Restarting audio…</);
  const failed = actionsPanel(state(createConfig(), {connected: true, actions: ['restart-audio'], actionNote: {text: 'Restart audio failed: <b>', tone: 'bad'}}));
  assert.match(failed, /tone-bad">Restart audio failed: &lt;b&gt;</);
  assert.match(actionsPanel(state(createConfig(), {connected: true, actions: ['reboot'], rebootRequested: true})), /disabled>Rebooting…</);
  assert.match(actionsPanel(state(createConfig(), {connected: true, actions: ['shutdown'], shutdownRequested: true})), /disabled>Shutting down…</);
});

test('EQ editor: sixteen handles and chips, three numbers for the band, and the ear link only on headphones', () => {
  const html = eqView(state(createConfig(), {eqOpen: 0, band: 3}));
  assert.equal((html.match(/data-eq-node=/g) || []).length, 16);
  assert.equal((html.match(/data-act="band-pick"/g) || []).length, 16);
  for (const f of ['band.frequency', 'band.gainDb', 'band.q']) assert.match(html, new RegExp(`data-f="${f}" data-i="3"`));
  assert.equal((html.match(/class="stepper"[\s\S]*?<\/label>/g) || []).filter(row => /<span aria-hidden="true">/.test(row)).length, 3, 'every row keeps the place of a unit, Q included');
  assert.doesNotMatch(html, /data-act="eq-link"/);
  assert.match(eqView(state(phones(), {eqOpen: 14})), /data-act="eq-link"/);
  assert.doesNotMatch(outputsView(state(createConfig(), {eqOpen: 0})), /data-eq-node=/, 'the editor is not drawn among the rows');
});

// ---- Phase 3: the Control Room and the Level safety panel

const ZEROS16 = Array(16).fill(false);
const mout = (n, label, role = 'speaker') => ({n, role, label});
function monitor714() {
  const labels = ['L', 'R', 'C', 'Sub', 'Ls', 'Rs', 'Lrs', 'Rrs', 'Ltf', 'Rtf', 'Ltr', 'Rtr'];
  return {ok: true, available: true, seq: 4, state: {}, limits: {maxDb: 0, start: 'last', startDb: -30, lock: false, refs: {}, file: 'absent'},
    topology: {sets: [{id: 'speakers', kind: 'speakers', folds: ['full', '5.1', 'stereo', 'mono'], outputs: labels.map((l, n) => mout(n, l, n === 3 ? 'sub' : 'speaker'))},
      {id: 'headphones', kind: 'headphones', folds: ['full'], outputs: [mout(14, 'Phones L'), mout(15, 'Phones R')]}]},
    effective: {seq: 4, state: 'applied', reason: '', active: 'speakers', dimDb: -20, subs: true,
      sets: {speakers: {levelDb: -18.5, trimDb: 0, dim: false, mute: false, fold: 'full'}, headphones: {levelDb: -30, trimDb: 0, dim: false, mute: false, fold: 'full'}},
      solo: ZEROS16, outMute: ZEROS16}};
}
function monitorTwoSets(lock = true) {
  return {ok: true, available: true, seq: 1, limits: {maxDb: -6, start: 'reference', startDb: -30, lock, refs: {mains: {levelDb: -18, note: '79 dB SPL C'}}},
    topology: {sets: [{id: 'mains', kind: 'speakers', folds: ['full', 'stereo', 'mono'], outputs: [mout(0, 'L'), mout(1, 'R'), mout(2, 'C'), mout(3, 'Sub', 'sub')]},
      {id: 'nearfield', kind: 'speakers', folds: ['full', 'mono'], outputs: [mout(4, 'L 2'), mout(5, 'R 2'), mout(3, 'Sub', 'sub')]}]},
    effective: {seq: 1, state: 'applied', reason: '', active: 'mains', dimDb: -20, subs: true,
      sets: {mains: {levelDb: -18, trimDb: 0, dim: false, mute: false, fold: 'full'}, nearfield: {levelDb: -18, trimDb: -1.5, dim: false, mute: false, fold: 'full'}},
      solo: ZEROS16, outMute: ZEROS16}};
}
function crHtml(body, extra = {}) {
  const model = reduceMonitor(body);
  return controlRoomView(controlRoom({model, values: monitorValues(model), labels: setLabels(model.sets), ...extra}));
}
function noInline(html, what) {
  assert.doesNotMatch(html, /\sstyle=/, `${what}: no inline style`);
  assert.doesNotMatch(html, /\son[a-z]+=/, `${what}: no inline handler`);
}
// Pre / Post is left out unless the meters carry the monitor-in tap (its own test).
const LEFT_OUT = [/Pre\b|Post\b/, /Calibrat/i, /talkback/i, /\bSum\b/, /Follow/, /Edit sources/i, /\bcue\b/i];

test('Control Room, 7.1.4 and headphones: two cards, Listen as on the speakers only, Subwoofers, a room, nothing left out drawn', () => {
  const html = crHtml(monitor714());
  noInline(html, 'control room');
  for (const re of LEFT_OUT) assert.doesNotMatch(html, re, `left out: ${re}`);
  assert.doesNotMatch(html, /<kbd>T<\/kbd>/, 'no T key');
  assert.match(html.replace(/<[^>]+>/g, ''), /Everything here is instant, is not part of a preset, and is kept on the device across restarts\./);
  assert.match(html, /role="slider"/);
  assert.equal((html.match(/class="cr-card /g) || []).length, 2);
  assert.match(html, /Listen as/);
  assert.equal((html.match(/data-cr="fold;/g) || []).length, 4, 'Full, 5.1, Stereo, Mono on the speakers; none on one-fold headphones');
  assert.match(html, /data-cr="subs"/);
  assert.match(html, /after the level knob/);
  assert.match(html, /data-cr="set-ref;/, 'Set is drawn when not locked');
  assert.doesNotMatch(html, /Main volume/);
  assert.doesNotMatch(html, /data-cr="active;/, 'no set switch with one speaker set');
});

test('Control Room overview: the Pre / Post switch only with the monitor-in tap, Pre by default', () => {
  assert.doesNotMatch(crHtml(monitor714()), /data-cr="overview;/, 'no tap: no switch');
  const html = crHtml(monitor714(), {preMeters: true});
  noInline(html, 'with the switch');
  assert.match(html, /role="group" aria-label="Where the overview meters are taken"/);
  assert.match(html, /data-cr="overview;pre" aria-pressed="true" title="Meters before the level knob and Dim"/);
  assert.match(html, /data-cr="overview;post" aria-pressed="false" title="Meters after the level knob"/);
  assert.match(html, /solo and mute · meters before the level knob/);
  assert.doesNotMatch(html, /talkback/i);
  const post = crHtml(monitor714(), {preMeters: true, overview: 'post'});
  assert.match(post, /data-cr="overview;post" aria-pressed="true"/);
  assert.match(post, /solo and mute · meters after the level knob/);
  assert.match(crHtml(monitor714(), {overview: 'pre'}), /solo and mute · meters after the level knob/, 'a stored Pre without the tap stays post');
});

test('Control Room, two speaker sets: Main volume with trims and the set switch; locked reference has no Set', () => {
  const html = crHtml(monitorTwoSets(true));
  noInline(html, 'two sets');
  assert.match(html, /Main volume/);
  assert.match(html, /data-cr="active;all"/);
  assert.match(html, /data-m="trim"/);
  assert.doesNotMatch(html, /data-cr="set-ref;/);
  assert.match(crHtml(monitorTwoSets(true), {refOpen: {main: true}}), /The reference is locked on the System tab/);
  assert.match(html, /bass is not/i, 'the Subwoofers switch says bass is not redirected');
  const open = crHtml(monitorTwoSets(false));
  assert.match(open, /data-cr="set-ref;/);
});

test('Control Room for the monitor role: no Set, no Reference field, no pointer to another tab; the knobs and Ref stay', () => {
  const everyCard = {main: true, speakers: true, phones: true, headphones: true};
  for (const body of [monitor714(), monitorTwoSets(false), monitorTwoSets(true)]) {
    const html = crHtml(body, {canStore: false, refOpen: everyCard});
    noInline(html, 'monitor role');
    assert.doesNotMatch(html, /data-cr="set-ref;/);
    assert.doesNotMatch(html, /data-m="(ref|note)"/);
    assert.doesNotMatch(html, /System|Processor/);
    assert.match(html, /data-cr="to-ref;/);
    assert.match(html, /role="slider"/);
    assert.match(html.replace(/<[^>]+>/g, ''), /Reference −\d+\.\d dB/, 'the reference is read, not edited');
  }
  assert.match(crHtml(monitorTwoSets(false), {canStore: false, refOpen: everyCard}).replace(/<[^>]+>/g, ''), /Reference −18\.0 dB · 79 dB SPL C\./);
  const empty = crHtml({...monitor714(), topology: {sets: []}}, {canStore: false});
  assert.match(empty, /nothing to control\.<\/p>/);
  assert.doesNotMatch(empty, /Processor/);
});

test('Control Room not available, for the monitor role: a sentence, the reason escaped, and Sign in', () => {
  const html = controlUnavailableView('The Dante service is <stopped>');
  noInline(html, 'unavailable');
  assert.match(html, /The Control Room is not available right now\./);
  assert.match(html, /&lt;stopped&gt;/);
  assert.match(html, /<a href="\/signin">sign in<\/a>/);
  assert.doesNotMatch(controlUnavailableView(), /muted">\s*</);
});

test('Level safety panel: drawn only with its limits, no inline styles, the start rule is after power-up', () => {
  const limits = monitor714().limits;
  const S = {connected: true, safety: {limits, notes: safetyNotes(limits), note: null, busy: false}};
  const html = safetyPanel(S);
  noInline(html, 'safety');
  assert.match(html, /id="safety-panel"/);
  assert.match(html, /power/i);
  assert.match(html, /data-act="sf-lock"/);
  assert.equal(safetyPanel({connected: true, safety: null}), '', 'not drawn without the kind');
  assert.equal(safetyPanel({...S, connected: false}), '');
  assert.match(safetyPanel({...S, safety: {...S.safety, limits: {...limits, start: 'fixed'}}}), /data-m="sf-start-db"/);
});

test('Speakers & headphones: an added speaker set, its subwoofer choice, Remove, and the Add form', () => {
  const html = setsView(state(twoSets(), {mainSubs: 1}));
  assert.match(html, /Main speakers/); assert.match(html, /<span>Speaker set<\/span>/);
  assert.match(html, /data-f="set.subShare" data-i="speakers-2"/);
  assert.match(html, /<option value="main" selected>Shares the main sub<\/option><option value="none">None, full range<\/option>/);
  assert.match(html, /data-act="set-remove" data-v="speakers-2"/);
  assert.doesNotMatch(html, /data-act="set-remove" data-v="speakers"/, 'the main speakers are not removed here');
  assert.doesNotMatch(html, /saved level/, 'no saved set level any more');
  assert.match(html, /data-act="addset-open"/);
  assert.match(setsView(state(twoSets('own'), {mainSubs: 1})), /<span>Own sub<\/span>/);
  // An engine with no speaker-set switch: no Add, and a word on what a preset with two does.
  const old = setsView(state(twoSets(), {mainSubs: 1, setsSwitchable: false}));
  assert.doesNotMatch(old, /addset-open/); assert.match(old, /every speaker set plays at once/);
  assert.doesNotMatch(setsView(state(createConfig(), {setsSwitchable: false})), /plays at once/);
  const form = setsView(state(applyLayout(createConfig(), '5.1'), {mainSubs: 1, addSet: addForm(), addSetLayouts: addLayouts}));
  assert.match(form, /data-act="addset-layout" data-v="stereo" aria-pressed="true"/);
  assert.match(form, /data-act="addset-sub" data-v="main" aria-pressed="true"[^>]*>Shares the main sub</);
  assert.match(form, /data-act="addset-sub" data-v="none"[^>]*>None, full range</);
  assert.doesNotMatch(form, /data-act="addset-sub" data-v="own"/, 'stereo has no sub of its own to offer');
  assert.match(form, /Choose 2 of the spare outputs: 2 chosen/);
  assert.equal((form.match(/data-act="addset-out"/g) || []).length, 10, 'one toggle per spare output');
  assert.match(form, /data-act="addset-go" >Add speaker set/);
});

test('Bass management and Outputs say where an added set\'s bass goes', () => {
  assert.match(bassView(state(twoSets())), /Nearfield shares the main subwoofer/);
  assert.match(bassView(state(twoSets('none'))), /Nearfield has no subwoofer/);
  assert.match(bassView(state(twoSets('own'))), /Nearfield has its own: Sub 2/);
  assert.match(outputsView(state(twoSets())), /2 speakers, shares the main sub/);
  assert.match(chooserView(state(twoSets(), {chooser: {mode: 'layout', layoutId: 'stereo', name: '', error: ''}, chooserNotes: ['Nearfield shares the main subwoofer; with no subwoofer in Stereo (2.0) it plays full range.']})), /Nearfield shares the main subwoofer; with no subwoofer/);
});

test('Phase 2 accessibility & inputmode: no role=status on .cr-peak, role=cell in bass table, inputmode=text on dB fields', () => {
  const cr = crHtml(monitorTwoSets(false), {refOpen: {main: true}});
  assert.doesNotMatch(cr, /class="cr-peak"[^>]*role="status"/);
  assert.match(cr, /class="cr-ref-buttons"[\s\S]*data-cr="to-ref;/);
  assert.match(cr, /<input[^>]*inputmode="text"[^>]*data-m="trim"/);
  assert.match(cr, /<input[^>]*inputmode="text"[^>]*data-m="ref"/);
  assert.match(cr, /<input[^>]*inputmode="text"[^>]*data-m="level"/);

  const sf = safetyPanel({connected: true, safety: {limits: {...monitor714().limits, start: 'fixed'}, notes: safetyNotes(monitor714().limits), note: null, busy: false}});
  assert.match(sf, /<input[^>]*inputmode="text"[^>]*data-m="sf-max"/);
  assert.match(sf, /<input[^>]*inputmode="text"[^>]*data-m="sf-start-db"/);

  const bass = bassView(state());
  assert.match(bass, /role="cell"/);
  assert.match(bass, /<input[^>]*inputmode="text"[^>]*data-f="send"/);
  assert.match(bass, /<input[^>]*inputmode="text"[^>]*data-f="lfe\.trimDb"/);
  assert.match(bass, /<input[^>]*inputmode="text"[^>]*data-f="headroom"/);
  assert.match(bass, /<input[^>]*inputmode="decimal"[^>]*data-f="in\.highpassHz"/);
  assert.match(bass, /<input[^>]*inputmode="decimal"[^>]*data-f="bass\.xover"/);

  const outs = outputsView(state(phones(), {align: {open: true, unit: 'm', text: ['3'], preview: {delays: [0], limited: [], farthest: 3}, error: '', note: ''}}));
  assert.match(outs, /<input[^>]*inputmode="text"[^>]*data-f="out\.gainDb"/);
  assert.match(outs, /<input[^>]*inputmode="decimal"[^>]*data-f="out\.delayMs"/);
  assert.match(outs, /<input[^>]*inputmode="decimal"[^>]*data-align="0"/);

  const eq = eqView(state(createConfig(), {eqOpen: 0, band: 0}));
  assert.match(eq, /<g class="eq-grid"><\/g><g class="eq-curves"><\/g>/);
  assert.match(eq, /<input[^>]*inputmode="decimal"[^>]*data-f="band\.frequency"/);
  assert.match(eq, /<input[^>]*inputmode="text"[^>]*data-f="band\.gainDb"/);
  assert.match(eq, /<input[^>]*inputmode="decimal"[^>]*data-f="band\.q"/);
});

// ---- Sources: Processor > Sources, and the Control Room's grid (milestone A6)

import { sourcesView } from './view-sources.mjs';
import { addSource, SOURCE_LAYOUTS, SOURCE_LAYOUT_IDS } from './sources.mjs';
import { sourceChanges } from './changes.mjs';

const withSources = () => { const c = phones(); addSource(c, {id: 'stage', label: 'Stage <L&R>', from: 'dante', layout: '2.0', first: 8, levelDb: -6, offered: ['headphones']}); return c; };

test('Sources tab: a row per source with name, side, layout, channels, level, who it is offered to, a meter and Remove', () => {
  const html = sourcesView(state(withSources(), {connected: true, sourcesEngine: true}));
  noInline(html, 'sources');
  assert.equal((html.match(/class="src-row"/g) || []).length, 2);
  assert.match(html, /data-f="src\.label" data-i="stage"[^>]*value="Stage &lt;L&amp;R&gt;"/, 'the label is escaped');
  assert.match(html, /<select data-f="src\.from" data-i="stage"[^>]*>.*<option value="dante" selected>Dante<\/option>/);
  // Every standard layout is offered, by its label, and the source's own is selected.
  const layouts = html.match(/<select data-f="src\.layout" data-i="stage"[^>]*>(.*?)<\/select>/)[1];
  for (const id of SOURCE_LAYOUT_IDS) assert.ok(layouts.includes(`<option value="${id}"${id === '2.0' ? ' selected' : ''}>${SOURCE_LAYOUTS[id].label}</option>`), id);
  for (const label of ['Mono (L+R)', 'Mono (C)', '5.1.4', '9.1.6']) assert.ok(layouts.includes(`>${label}<`), label);
  // Channels are shown from 1 and stored from 0, and stop at the side's width.
  const firsts = html.match(/<select data-f="src\.first" data-i="stage"[^>]*>(.*?)<\/select>/)[1];
  assert.match(firsts, /<option value="8" selected>9–10<\/option>/);
  assert.match(firsts, /<option value="14">15–16<\/option>/);
  assert.doesNotMatch(firsts, /value="15"/);
  assert.match(html, /<input type="text" inputmode="text" data-f="src\.levelDb" data-i="stage"[^>]*value="-6\.0"/);
  assert.match(html, /data-act="src-level-step" data-v="stage,1"/);
  // Offered to: All, or each bus.
  assert.match(html, /data-act="src-offer-all" data-v="stage" aria-pressed="false"/);
  assert.match(html, /data-act="src-offer" data-v="stage,speakers" aria-pressed="false"/);
  assert.match(html, /data-act="src-offer" data-v="stage,headphones" aria-pressed="true"/);
  assert.match(html, /data-act="src-offer-all" data-v="usb" aria-pressed="true"/);
  assert.match(html, /id="srcm-stage"/);
  assert.match(html, /id="srcp-stage">No signal</);
  assert.match(html, /data-act="src-remove" data-v="stage" +aria-label/);
  assert.match(html, /data-act="src-add" data-v="usb"/);
  assert.match(html, /data-act="src-add" data-v="dante"/);
  // Each source offers an "Add strip" button when it has no input strip yet, and no drawer is open.
  assert.match(html, /data-act="strip-add" data-v="usb"/);
  assert.match(html, /data-act="strip-add" data-v="stage"/);
  assert.doesNotMatch(html, /class="strip-drawer"/);
});

test('Sources tab: one source cannot be removed, twelve cannot be added to, a custom map is named', () => {
  const one = sourcesView(state());
  assert.match(one, /data-act="src-remove" data-v="usb" disabled/);
  assert.match(one, /1 of 12/);
  assert.doesNotMatch(one, /src-loop|src-engine|src-pending|src-bounds/);
  const full = createConfig();
  for (let n = 1; n < 12; n += 1) addSource(full, {from: 'usb', layout: '1.0'});
  const html = sourcesView(state(full));
  assert.equal((html.match(/data-act="src-add" data-v="(usb|dante)" disabled/g) || []).length, 2);
  const mapped = createConfig();
  addSource(mapped, {id: 'odd', from: 'usb', map: [[[0, 0]], [[1, -3]], [[2, 0]]], width: 3});
  assert.match(sourcesView(state(mapped)), /<option value="custom" selected>Custom map · 3 ch<\/option>/);
});

test('Sources tab: the loop reminder, the engine warning, what the changes cost, and the worst-case sum', () => {
  const config = withSources();
  const html = sourcesView(state(config, {connected: true, sourcesEngine: false, sourceChanges: sourceChanges(phones(), config)}));
  noInline(html, 'sources with notes');
  assert.match(html, /class="banner note src-loop"[^>]*>Stage &lt;L&amp;R&gt; \(Dante 9–10\) listens to Dante inputs 1–16\./);
  assert.match(html, /comb filtering/);
  assert.match(html, /can feed back/);
  assert.match(html, /class="banner warn src-engine"/);
  assert.match(html, /1 change to the sources needs a restart of audio/);
  // A level alone plays at once.
  const louder = phones(); louder.sources[0].levelDb = -3;
  assert.match(sourcesView(state(louder, {connected: true, sourcesEngine: true, sourceChanges: sourceChanges(phones(), louder)})), /1 live change plays at once/);
  // The engine warning is only for a preset that needs sources, and never while not connected.
  assert.doesNotMatch(sourcesView(state(phones(), {connected: true, sourcesEngine: false})), /src-engine/);
  assert.doesNotMatch(sourcesView(state(config, {sourcesEngine: null})), /src-engine/);
  // Two sources offered to the headphones: their bound is said, the speakers' (one source) is not.
  assert.match(html, /If every source offered played at once: Headphones \+[0-9.]+ dB\./);
  // A Dante source above input 16 is no reminder.
  const far = phones(); far.io.danteRx = 32; addSource(far, {from: 'dante', layout: '2.0', first: 16});
  assert.doesNotMatch(sourcesView(state(far)), /src-loop/);
});

/** A version 2 monitor: mains, nearfield, phones; the computer, a Dante pair, a talkback for the phones only. */
function monitorV2(change = {}) {
  const set = (levelDb, extra) => ({levelDb, trimDb: 0, dim: false, mute: false, fold: 'full', sum: false, follow: false, sumDb: 0, ...extra});
  const body = {ok: true, available: true, version: 2, seq: 9, limits: {maxDb: 0, start: 'last', startDb: -30, lock: false, refs: {}, srcMaxDb: 12},
    topology: {sets: [{id: 'mains', kind: 'speakers', folds: ['full'], outputs: [mout(0, 'L'), mout(1, 'R')]},
      {id: 'nearfield', kind: 'speakers', folds: ['full'], outputs: [mout(4, 'L 2'), mout(5, 'R 2')]},
      {id: 'phones', kind: 'headphones', folds: ['full'], outputs: [mout(14, 'Phones L'), mout(15, 'Phones R')]}],
      sources: [{id: 'usb', from: 'usb', first: 0, width: 16, label: 'Computer', offer: ['mains', 'nearfield', 'phones']},
        {id: 'stage', from: 'dante', first: 8, width: 2, label: 'Stage <1>', offer: ['mains', 'nearfield', 'phones']},
        {id: 'talkback', from: 'dante', first: 15, width: 1, label: 'Talkback', offer: ['phones']}]},
    effective: {seq: 9, state: 'applied', reason: '', active: 'mains', dimDb: -20, subs: true, netActive: false,
      sets: {mains: set(-18), nearfield: set(-24), phones: set(-30, {follow: true})}, sources: {usb: 0, stage: -1.5, talkback: 0},
      sel: {mains: {usb: 0}, nearfield: {usb: 0}, phones: {usb: 0}}, solo: ZEROS16, outMute: ZEROS16}};
  for (const [id, fields] of Object.entries(change.sets || {})) Object.assign(body.effective.sets[id], fields);
  Object.assign(body.effective.sel, change.sel || {});
  if ('netActive' in change) body.effective.netActive = change.netActive;
  return body;
}

test('Control Room, version 1: drawn as before, with the legacy words and no Sources grid', () => {
  for (const body of [monitor714(), monitorTwoSets()]) {
    const html = crHtml(body);
    assert.doesNotMatch(html, /cr-sources|data-cr="(src|sum|follow|src-trim-step|cue-step);/);
    assert.match(html, /<span class="cr-hearing" title="Hearing the computer">Hearing the computer<\/span>/);
    for (const re of LEFT_OUT) assert.doesNotMatch(html, re, `left out: ${re}`);
  }
});

test('Control Room, version 2, exclusive: one source per set, a pick sends the set and the source', () => {
  const html = crHtml(monitorV2());
  noInline(html, 'control room with sources');
  assert.match(html, /<section class="cr-sources" id="cr-sources" aria-label="Sources">/);
  assert.match(html, /class="cr-src-grid cols-3" role="table"/);
  assert.equal((html.match(/class="cr-src-row" id="crs-row-[^"]+" role="row"/g) || []).length, 3, 'a row per source');
  assert.match(html, /<strong>Stage &lt;1&gt;<\/strong><span class="tag from-dante">Dante 9–10<\/span>/, 'label escaped, side and channels as a badge');
  assert.match(html, /<span class="tag from-usb">USB 1–16<\/span>/);
  assert.match(html, /data-cr="src;mains;usb" aria-pressed="true" +aria-label="Listen to Computer on Speakers"/);
  assert.match(html, /data-cr="src;mains;stage" aria-pressed="false" +aria-label="Listen to Stage &lt;1&gt; on Speakers"/);
  assert.doesNotMatch(html, /data-cr="src;mains;talkback"/, 'not offered to the speakers: no button');
  assert.match(html, /not offered to this set/);
  // Sum per set, off; one source playing needs no "Sum" figure.
  assert.match(html, /data-cr="sum;mains" aria-pressed="false" +aria-label="Sum sources in Speakers"/);
  assert.match(html, /<span class="cr-src-sum" id="crh-mains"[^>]*>0\.0 dB<\/span>/);
  // A trim per source, with its steps and its meter.
  assert.match(html, /data-m="src-trim" data-v="stage" value="−1\.5 dB" aria-label="Stage &lt;1&gt; trim in dB, from −24 to \+12\.0 dB"/);
  assert.match(html, /data-cr="src-trim-step;stage;-1"/);
  assert.match(html, /id="crsm-stage"/);
  assert.match(html, /id="crsp-stage">No signal</);
  // The cards say what they hear.
  assert.match(html, /<span class="cr-hearing" title="Hearing Computer">Hearing Computer<\/span>/);
  assert.doesNotMatch(html, /Hearing the computer/);
  assert.doesNotMatch(html, /cr-net|cr-cues/);
});

test('Control Room, version 2, Sum: sources add, the headroom readout warns above 0 dB', () => {
  const html = crHtml(monitorV2({sets: {mains: {sum: true, sumDb: 4.6}}, sel: {mains: {usb: 0, stage: 0}}, netActive: true}));
  noInline(html, 'sum');
  assert.match(html, /data-cr="sum;mains" aria-pressed="true"/);
  assert.match(html, /data-cr="src;mains;stage" aria-pressed="true" +aria-label="Take Stage &lt;1&gt; out of Speakers"/);
  assert.match(html, /<span class="cr-src-sum hot" id="crh-mains"[^>]*>Sum \+4\.6 dB<\/span>/);
  assert.match(html, /title="Hearing Computer \+ Stage &lt;1&gt;"/);
  // The nearfield set sums nothing: its other sources say Off, not Add.
  assert.match(html, /data-cr="src;nearfield;stage" aria-pressed="false"[^>]*>.*?<span>Off<\/span>/);
  // A Dante source keeps playing without the computer, replacing the subtitle in place without growing the header.
  assert.match(html, /<div class="cr-room-title"><strong>Sources<\/strong><span class="cr-net" role="status"[^>]*>.*Dante source live, with or without the computer<\/span><\/div>/);
  assert.doesNotMatch(html, /what each set of speakers and headphones listens to/);
  const monHtml = crHtml(monitorV2({netActive: true}), {canStore: false});
  const monSrc = monHtml.slice(monHtml.indexOf('<section class="cr-sources"'), monHtml.indexOf('<div class="cr-src-scroll"'));
  assert.match(monSrc, /<div class="cr-room-title"><strong>Sources<\/strong><span class="cr-net"/);
  assert.doesNotMatch(monSrc, /<div class="toolbar">/);
  // With Sum on, a source not yet in is offered as Add.
  const add = crHtml(monitorV2({sets: {mains: {sum: true}}}));
  assert.match(add, /data-cr="src;mains;stage" aria-pressed="false" +aria-label="Add Stage &lt;1&gt; to Speakers"[^>]*>.*?<span>Add<\/span>/);
});

test('Control Room, version 2, headphones: Follow locks the column; off, their own picks; with Sum, a cue level each', () => {
  const follow = crHtml(monitorV2());
  assert.match(follow, /data-cr="follow;phones" aria-pressed="true" aria-label="Headphones follow the speakers"/);
  assert.doesNotMatch(follow, /data-cr="follow;(mains|nearfield)"/, 'Follow is for headphones');
  assert.match(follow, /class="cr-src-pick locked" data-cr="src;phones;usb" aria-pressed="true" disabled/);
  assert.match(follow, /data-cr="sum;phones" aria-pressed="false" disabled/);
  assert.doesNotMatch(follow, /cr-cues/);
  // Follow off, Sum off: its own pick, still no cue.
  const own = crHtml(monitorV2({sets: {phones: {follow: false}}, sel: {phones: {talkback: 0}}}));
  assert.match(own, /data-cr="follow;phones" aria-pressed="false"/);
  assert.match(own, /class="cr-src-pick" data-cr="src;phones;talkback" aria-pressed="true" +aria-label="Listen to Talkback on Headphones"/);
  assert.doesNotMatch(own, /cr-cues/);
  // Follow off, Sum on: the cue mix.
  const cue = crHtml(monitorV2({sets: {phones: {follow: false, sum: true, sumDb: 5.6}}, sel: {phones: {usb: -6, talkback: 3}}}));
  noInline(cue, 'cue mix');
  assert.match(cue, /role="group" aria-label="Headphones cue mix"/);
  assert.match(cue, /data-m="cue" data-v="phones,usb" value="−6\.0 dB"/);
  assert.match(cue, /data-m="cue" data-v="phones,talkback" value="\+3\.0 dB"/);
  assert.match(cue, /data-cr="cue-step;phones;talkback,1"/);
  assert.doesNotMatch(cue, /data-m="cue" data-v="phones,stage"/, 'only what is picked has a cue');
  assert.match(cue, /<span class="cr-src-sum hot" id="crh-phones"[^>]*>Sum \+5\.6 dB<\/span>/);
});

test('Control Room, version 2: nothing picked is Silent, on the grid and on the card', () => {
  const html = crHtml(monitorV2({sel: {mains: {}}}));
  assert.match(html, /<span class="cr-src-sum silent" id="crh-mains"[^>]*>Silent<\/span>/);
  assert.match(html, /<span class="cr-hearing silent" title="Silent">Silent<\/span>/);
});

test('Level safety: the source limit is drawn only for a monitor with sources', () => {
  const limits = {maxDb: 0, start: 'last', startDb: -30, lock: false, refs: {}, srcMaxDb: 6};
  const sf = sources => systemView(state(createConfig(), {connected: true, safety: {limits, notes: safetyNotes(limits), note: null, busy: false, sources}}));
  assert.match(sf(true), /data-m="sf-src-max" value="\+6\.0 dB"/);
  assert.match(sf(true), /each stop at \+6\.0 dB/);
  assert.doesNotMatch(sf(false), /sf-src-max/);
  noInline(sf(true), 'safety with sources');
});

import { addStripToSource, setStripTap } from './strip.mjs';

test('Sources tab: input strip controls, expanded Gate/EQ/Comp drawer, GR bars, budget meter and engine warning', () => {
  const cfg = withSources();
  addStripToSource(cfg, 'stage', 'monitor');
  cfg.sources[1].strip.gate.enabled = true;
  cfg.sources[1].strip.eq.enabled = true;
  cfg.sources[1].strip.eq.bands[0].enabled = true; // highPass
  cfg.sources[1].strip.eq.bands[3].type = 'lowPass';
  cfg.sources[1].strip.eq.bands[3].enabled = true;
  cfg.sources[1].strip.comp.enabled = true;
  setStripTap(cfg, 'stage', 'print');

  const html = sourcesView(state(cfg, {
    connected: true,
    sourcesEngine: true,
    stripsEngine: false,
    openStrip: 'stage',
    sampleRate: 48000,
    sourceChanges: sourceChanges(phones(), cfg, {engine: true, stripsEngine: false}),
  }));
  noInline(html, 'sources with open strip drawer');

  // Engine warning when connected to a Pi without strips support
  assert.match(html, /class="banner warn src-strips-engine"/);
  // Budget meter bar is rendered without inline styles
  assert.match(html, /class="src-budget"/);
  assert.match(html, /<meter class="src-budget-bar"/);
  assert.match(html, /\/ 150 µs\/ms/);
  // Per-source strip controls + GR bars
  assert.match(html, /data-act="strip-open" data-v="stage" aria-pressed="true"/);
  assert.match(html, /data-act="strip-bypass" data-v="stage" aria-pressed="false"/);
  assert.match(html, /id="srcgrg-stage"/);
  assert.match(html, /id="srcgrc-stage"/);
  assert.match(html, /id="srcgrt-stage"/);
  // Expanded drawer: print tap warning, Gate, 4-band EQ (HPF/LPF show 12 dB/oct), Compressor
  assert.match(html, /class="strip-drawer"/);
  assert.match(html, /Processes Dante RX before both USB recording and Control Room monitoring/);
  assert.match(html, /data-f="strip\.gate\.thresholdDb" data-i="stage"/);
  assert.match(html, /data-act="strip-band-type" data-v="stage,0,highPass" aria-pressed="true"/);
  assert.match(html, /12 dB\/oct/);
  assert.match(html, /data-f="strip\.comp\.ratio" data-i="stage"/);
  assert.match(html, /data-act="strip-remove" data-v="stage"/);
});

test('Sources tab: the strip drawer draws knobs, pill toggles, GR meters, transfer curves and the EQ graph, with no inline styles', () => {
  const cfg = withSources();
  addStripToSource(cfg, 'stage', 'monitor');
  const st = cfg.sources[1].strip;
  st.gate.enabled = true; st.eq.enabled = true; st.comp.enabled = true;
  st.eq.bands[2].enabled = true; st.eq.bands[2].gainDb = 4;
  const view = extra => sourcesView(state(cfg, {connected: true, sourcesEngine: true, stripsEngine: true, openStrip: 'stage', ...extra}));
  const html = view({stripBand: {stage: 2}});
  noInline(html, 'strip drawer');
  // No drop-downs left in the strip cards: Mode and Detector are pill toggles.
  const cards = html.slice(html.indexOf('class="strip-grid"'), html.indexOf('To the computer'));
  assert.doesNotMatch(cards, /<select/);
  assert.match(html, /data-act="strip-gate-mode" data-v="stage,expander" aria-pressed="true"/);
  assert.match(html, /data-act="strip-gate-mode" data-v="stage,gate" aria-pressed="false"/);
  assert.match(html, /data-act="strip-gate-det" data-v="stage,peak" aria-pressed="true"/);
  assert.match(html, /data-act="strip-comp-det" data-v="stage,rms" aria-pressed="false"/);
  // Rotary knobs: a slider dial (drag, wheel, keys) and a typed readout for each parameter.
  for (const f of ['gate.thresholdDb', 'gate.ratio', 'gate.rangeDb', 'gate.attackMs', 'gate.holdMs', 'gate.releaseMs',
    'comp.thresholdDb', 'comp.ratio', 'comp.kneeDb', 'comp.attackMs', 'comp.releaseMs', 'comp.makeupDb']) {
    const esc = f.replace('.', '\\.');
    assert.match(html, new RegExp(`role="slider" tabindex="0" data-sk="strip\\.${esc}" data-si="stage"`), f);
    assert.match(html, new RegExp(`data-f="strip\\.${esc}" data-i="stage"`), f);
  }
  assert.match(html, /data-sk="strip\.gate\.thresholdDb"[^>]*aria-valuemin="-80" aria-valuemax="0" aria-valuenow="-40"/);
  assert.match(html, /<path class="sk-arc" d="M[\d.]+,[\d.]+ A18,18 0 [01] 1 [\d.]+,[\d.]+"><\/path>/);
  assert.match(html, /<line class="sk-ptr" x1="24" y1="24" x2="[\d.]+" y2="[\d.]+"><\/line>/);
  // Gate mode hides the ratio knob.
  st.gate.mode = 'gate';
  assert.doesNotMatch(view({}), /data-sk="strip\.gate\.ratio"/);
  st.gate.mode = 'expander';
  // Vertical GR meters with their scales, and transfer curves.
  assert.match(html, /class="grm grm-gate"/);
  assert.match(html, /id="sgr-gate-stage"[^>]*height="0"/);
  assert.match(html, /id="sgrn-gate-stage">0\.0</);
  assert.match(html, /id="sgr-comp-stage"/);
  for (const t of ['0', '-6', '-12', '-24', '-36']) assert.match(html.slice(html.indexOf('grm-gate'), html.indexOf('sgrn-gate')), new RegExp(`>${t}</text>`));
  for (const t of ['0', '-3', '-6', '-12', '-20']) assert.match(html.slice(html.indexOf('grm-comp'), html.indexOf('sgrn-comp')), new RegExp(`>${t}</text>`));
  assert.match(html, /<svg class="xf xf-gate" id="sxf-gate-stage"/);
  assert.match(html, /<svg class="xf xf-comp" id="sxf-comp-stage"/);
  assert.match(html, /data-xf="curve" d="M[\d.]+,[\d.]+ L/);
  // The EQ graph: grid, curve, four draggable handles, the picked band's pills and knobs.
  assert.match(html, /<div class="seq" id="seq-stage">/);
  for (const f of ['50', '100', '200', '500', '1k', '2k', '5k', '10k']) assert.match(html, new RegExp(`class="seq-lbl"[^>]*>${f}</text>`));
  for (const db of ['\\+12', '\\+6', '0', '-6', '-12']) assert.match(html, new RegExp(`class="seq-lbl seq-db"[^>]*>${db}</text>`));
  assert.match(html, /data-seq-part="curve" d="M/);
  assert.equal((html.match(/data-seq="stage" data-seq-h="\d"/g) || []).length, 4);
  assert.match(html, /class="seq-h band-2 is-sel" data-seq="stage" data-seq-h="2" transform="translate\([\d.]+,[\d.]+\)"/);
  assert.match(html, /data-act="strip-band-pick" data-v="stage,2" aria-pressed="true" data-seq-pill="2">B3 Bell 2\.5 kHz</);
  assert.match(html, />B1 HPF 80 Hz</);
  assert.match(html, />B4 HSh 8 kHz</);
  assert.match(html, /data-act="strip-band-en" data-v="stage,2" aria-pressed="true"/);
  assert.match(html, /data-act="strip-band-type" data-v="stage,2,bell" aria-pressed="true"/);
  for (const t of ['HPF', 'Low Shelf', 'Bell', 'High Shelf', 'LPF']) assert.match(html, new RegExp(`data-act="strip-band-type"[^>]*>${t}</button>`));
  assert.match(html, /data-sk="strip\.eq\.frequency" data-si="stage,2"/);
  assert.match(html, /data-sk="strip\.eq\.gainDb" data-si="stage,2"/);
  assert.match(html, /data-sk="strip\.eq\.q" data-si="stage,2"/);
  // A pass band's gain knob is dimmed and inert, with the slope badge.
  const hp = view({stripBand: {stage: 0}});
  noInline(hp, 'strip drawer, high-pass band');
  assert.doesNotMatch(hp, /data-sk="strip\.eq\.gainDb"/);
  assert.match(hp, /class="sk is-off"[\s\S]*?<span class="sk-badge">12 dB\/oct<\/span>/);
  // No picked band yet: the first.
  assert.match(view({}), /data-act="strip-band-pick" data-v="stage,0" aria-pressed="true"/);
});

test('Status: From the network draws 32 meters when the Dante receive side is 32 wide, 16 otherwise', () => {
  const tap = n => ({peakDb: new Array(n).fill(-20), rmsDb: new Array(n).fill(-30), clipped: new Array(n).fill(0)});
  const wide = statusView(state(createConfig(), {rows: meterRows({taps: {'usb-capture': tap(16), 'dante-playback': tap(16), 'dante-capture': tap(32)}})}));
  noInline(wide, 'status with 32 network channels');
  assert.match(wide, /id="sm-from-network-bars" data-channels="32" hidden>/);
  assert.match(wide, /<div class="bars wide">/);
  assert.match(wide, /id="sm-from-network-31"/);
  assert.doesNotMatch(wide, /id="sm-computer-16"/, 'the other rows stay sixteen');
  assert.equal((wide.match(/class="bar-cell"/g) || []).length, 16 + 16 + 32);
  const plain = statusView(state());
  assert.doesNotMatch(plain, /bars wide|id="sm-from-network-16"/);
  assert.match(plain, /id="sm-from-network-bars" data-channels="16" hidden>/);
});

test('Outputs: a card per set with its accent, two columns of rows, and an EQ sparkline path that opens the editor', () => {
  const html = outputsView(state(phones()));
  noInline(html, 'outputs');
  assert.match(html, /class="panel out-panel kind-speakers"/);
  assert.match(html, /class="panel out-panel kind-headphones"/);
  assert.match(html, /<span class="tag out-tag">Speakers<\/span>/);
  assert.match(html, /<div class="out-cols two">/, 'a speaker set of more than four outputs splits in two columns');
  assert.doesNotMatch(html, /<polyline/);
  const shaped = createConfig(); shaped.outputs[0].bands[0] = {...shaped.outputs[0].bands[0], enabled: true, gainDb: 6};
  const row0 = outputsView(state(shaped)).split('data-row="0"')[1].split('data-row="1"')[0];
  assert.match(row0, /class="eq-thumb shaped" data-act="eq-open" data-i="0"/);
  assert.match(row0, /<path d="M0,[0-9.]+( L[0-9]+,[0-9.]+){28}"><\/path>/);
  assert.match(thumbPath(createConfig().outputs[0], false), /^M0,11\.0 L2,11\.0/);
});

test('Control Room: mobile source trims start collapsed and expand without changing levels', () => {
  const model = reduceMonitor(monitorV2());
  const room = controlRoom({model, values: monitorValues(model), labels: setLabels(model.sets)});
  const closed = controlRoomView(room);
  const open = controlRoomView(room, {sourceTrimsOpen: true});
  assert.match(closed, /data-cr="source-trims" aria-expanded="false"/);
  assert.equal(open, closed.replace('data-cr="source-trims" aria-expanded="false"', 'data-cr="source-trims" aria-expanded="true"'));
});

test('Control Room: Edit sources goes to Processor for an operator and is never drawn for the monitor role', () => {
  const operator = crHtml(monitorV2());
  assert.match(operator, /class="cr-edit-sources" data-cr="edit-sources"/);
  assert.match(operator, /not offered there \(Edit sources\)\./);
  const monitorRole = crHtml(monitorV2(), {canStore: false});
  noInline(monitorRole, 'control room, monitor role');
  assert.doesNotMatch(monitorRole, /edit-sources|Edit sources/);
});

test('Control Room, version 3 (Talkback): latch toggle, Dante mic selector, level trim and keyboard key, no inline attrs', () => {
  const idleBody = monitorV2();
  idleBody.version = 3;
  idleBody.effective.talk = {on: false, in: 15, db: -2.0};
  const idle = crHtml(idleBody, {danteRx: 16, keysOpen: true, preMeters: true});
  noInline(idle, 'talkback idle');
  assert.match(idle, /<div class="cr-talkback" role="group" aria-label="Talkback">/);
  assert.match(idle, /data-cr="talk" aria-pressed="false"[^>]*>Talkback<\/button>/);
  assert.match(idle, /<select class="cr-tb-in" data-m="talk-in" aria-label="Talkback microphone">/);
  assert.match(idle, /<option value="15" selected>Dante Input 16<\/option>/);
  assert.doesNotMatch(idle, /<option value="16">/, '16ch device bounds selector to Dante Input 1..16');
  assert.match(idle, /data-m="talk-db" value="−2\.0 dB"/);
  assert.match(idle, /data-cr="talk-db-step;-1"/);
  assert.match(idle, /data-cr="talk-db-step;1"/);
  assert.match(idle, /<kbd>T<\/kbd>/);
  assert.match(idle, /title="Meters before the level knob, Dim and talkback"/);

  const activeBody = monitorV2();
  activeBody.version = 3;
  activeBody.effective.talk = {on: true, in: 31, db: 0.0};
  const active = crHtml(activeBody, {danteRx: 32});
  noInline(active, 'talkback active');
  assert.match(active, /data-cr="talk" aria-pressed="true"[^>]*>Talking<\/button>/);
  assert.match(active, /<option value="31" selected>Dante Input 32<\/option>/);
  assert.match(active, /class="cr-state tone-dim"[^>]*>Dimmed for talkback<\/button>/);

  // Version 2 hides talkback bar completely.
  assert.doesNotMatch(crHtml(monitorV2()), /cr-talkback|data-cr="talk"/);
});

test('Dante scan distinguishes rate mismatch, missing status and confirmed external lock', async () => {
  const {discoveryResults} = await import('./view-system.mjs');
  const row = {name: '<device>', id: 'id', rate: 88200, ip: '169.254.1.1'};
  const scan = {leader: 'id', devices: [row], rateAgreement: 'mixed', scannedAt: new Date().toISOString()};
  const html = discoveryResults(scan);
  for (const text of ['88.2 kHz', 'PTP leader', 'Sample rates differ', 'Word clock unknown', '&lt;device&gt;']) assert.ok(html.includes(text));
  for (const locked of [true, false]) {
    row.clock = {locked};
    assert.ok(discoveryResults(scan).includes(locked ? 'Word clock locked' : 'Word clock unlocked'));
  }
  assert.match(discoveryResults({...scan, devices: []}), /No Dante heartbeats/);
  // Dante-clock mode: an unlocked word clock is neither red nor a word-clock fault.
  row.clock = {locked: false};
  const dante = discoveryResults({...scan, rateControl: {enabled: true}});
  assert.match(dante, /<span class="muted">Dante clock \(word clock not used\)<\/span>/);
  assert.doesNotMatch(dante, /Word clock unlocked|warn-text">Dante/);
  assert.ok(discoveryResults({...scan, rateControl: {enabled: false}}).includes('Word clock unlocked'));
});

test('Dante rate control: Pi rate is the target, leader first, managed vs excluded, preview never sendable', async () => {
  const {ratePlan, rateControlPanel} = await import('./view-system.mjs');
  const scan = {leader: 'L', scannedAt: new Date().toISOString(), rateAgreement: 'mixed',
    devices: [
      {id: 'pi', name: 'USB-AoIP', local: true, rate: 48000},
      {id: 'X', name: 'Excluded', rate: 96000},
      {id: 'F', name: 'Follower', rate: 48000},
      {id: 'L', name: 'Leader', rate: 44100},
    ],
    rateControl: {enabled: true, follow: true, managed: ['L', 'F'], reason: ''}};
  const plan = ratePlan(scan);
  assert.equal(plan.target, 48000);
  assert.deepEqual(plan.rows.map(r => r.device.id), ['L', 'pi', 'X', 'F']);
  assert.deepEqual(plan.rows.map(r => r.action), ['change', 'source', 'excluded', 'matches']);
  assert.deepEqual(plan.devices, ['L', 'F']);  // local never sent
  assert.ok(plan.canSync);
  let html = rateControlPanel(scan);
  for (const text of ['Changes to 48 kHz', 'Already matching', 'Excluded, not managed', 'data-rate="sync"', 'Follow: on', '1 to change']) assert.ok(html.includes(text), text);
  assert.match(rateControlPanel(scan, {confirming: true}), /data-rate="confirm"[^>]*>Sync to 48 kHz/);
  // A hypothetical preview changes the plan but offers nothing to send.
  const hyp = ratePlan(scan, 96000);
  assert.ok(hyp.preview);
  assert.deepEqual(hyp.rows.map(r => r.action), ['change', 'source', 'excluded', 'change']);
  html = rateControlPanel(scan, {preview: 96000});
  assert.match(html, /never sent/);
  assert.doesNotMatch(html, /data-rate="(sync|confirm)"/);
  assert.doesNotMatch(rateControlPanel(scan, {preview: 96000, confirming: true}), /data-rate="confirm"/);
  // Partial results surface per device.
  html = rateControlPanel(scan, {results: [{id: 'L', status: 'verified', rate: 48000}, {id: 'F', status: 'timeout'}], message: '1 device did not change.', error: true});
  assert.match(html, /Sync: verified, 48 kHz/);
  assert.match(html, /warn-text">Sync: timeout/);
  assert.match(html, /1 device did not change/);
});

test('Dante rate control disabled (MADI): clear message, preview allowed, no sync', async () => {
  const {ratePlan, rateControlPanel} = await import('./view-system.mjs');
  const scan = {leader: 'L', devices: [{id: 'pi', local: true, rate: 48000}, {id: 'L', name: 'Ferrofish', rate: 48000}],
    rateControl: {enabled: false, follow: false, managed: ['L'], reason: 'MADI <loop> fixes the rate'}};
  assert.equal(ratePlan(scan).canSync, false);
  for (const ui of [{}, {confirming: true}, {preview: 88200}]) {
    const html = rateControlPanel(scan, ui);
    assert.match(html, /Rate control is off. MADI &lt;loop&gt; fixes the rate/);
    assert.doesNotMatch(html, /data-rate="(sync|confirm)"/);
  }
  assert.match(rateControlPanel(scan, {preview: 88200}), /Changes to 88.2 kHz/);
  // A scan without rateControl is treated as disabled.
  assert.equal(ratePlan({leader: 'L', devices: scan.devices}).canSync, false);
});

test('Grid VSN1R: 2x4 key deck + rotary knob, preset order vs custom, duplicates, unavailable IDs, no inline attrs', async () => {
  const {gridPanelBody} = await import('./view-system.mjs');
  const monitor = {
    topology: {
      sources: [{id: 'usb', label: 'Mac USB'}, {id: 'dante', label: 'Dante <1>'}],
      sets: [
        {id: 'mains', kind: 'speakers', label: 'Mains'},
        {id: 'nearfield', kind: 'speakers', label: 'Nearfield'},
        {id: 'phones', kind: 'headphones', label: 'Phones'},
      ],
    },
  };
  // Default: disabled, preset order
  const def = gridPanelBody({enabled: false, sources: [], outputs: []}, monitor);
  noInline(def, 'Grid VSN1R default');
  assert.match(def, /data-grid="enabled" aria-pressed="false"[^>]*>USB MIDI: off</);
  assert.match(def, /class="grid-surface is-off"/);
  assert.equal((def.match(/<select name="sources"/g) || []).length, 4);
  assert.equal((def.match(/<select name="outputs"/g) || []).length, 3);
  assert.match(def, /Toggle dim/);
  assert.match(def, /Rotary knob/);
  assert.match(def, /Toggle mute/);
  assert.match(def, /Dante &lt;1&gt;/);
  assert.doesNotMatch(def, /Phones/, 'headphones stay independent of speaker output keys');
  assert.match(def, /data-grid="auto" disabled/);
  assert.match(def, /Using preset order/);

  // Enabled with custom assignments, including an unavailable saved ID
  const custom = gridPanelBody(
    {enabled: true, sources: ['dante', 'gone', null, null], outputs: ['nearfield', null, null]},
    monitor,
  );
  noInline(custom, 'Grid VSN1R custom');
  assert.match(custom, /data-grid="enabled" aria-pressed="true"[^>]*>USB MIDI: on</);
  assert.match(custom, /class="grid-surface"/);
  assert.match(custom, /is-missing/);
  assert.match(custom, /gone \(unavailable\)/);
  assert.match(custom, /Custom assignments/);
  assert.doesNotMatch(custom, /data-grid="auto" disabled/);

  // Dirty + duplicate detection disables Save and flags conflicting slots
  const dup = gridPanelBody(
    {enabled: true, sources: [], outputs: []},
    monitor,
    {sources: ['usb', 'usb', null, null], outputs: ['mains', null, null], dirty: true},
  );
  assert.equal((dup.match(/class="grid-key is-dup"/g) || []).length, 2);
  assert.match(dup, /data-grid="save" disabled/);
  assert.match(dup, /tone-bad">Assign each item to only one button\.</);

  // Dirty without duplicates highlights Save as primary
  const dirty = gridPanelBody(
    {enabled: true, sources: [], outputs: []},
    monitor,
    {sources: ['dante', 'usb', null, null], outputs: ['mains', null, null], dirty: true},
  );
  assert.match(dirty, /class="primary" data-grid="save"\s*>/);
  assert.match(dirty, /tone-warn">Unsaved key assignments/);
});

test('Top bar holds the sample rate in a constant-width rate box', async () => {
  const {readFileSync} = await import('node:fs');
  const html = readFileSync(new URL('./index.html', import.meta.url), 'utf8');
  const css = readFileSync(new URL('./style.css', import.meta.url), 'utf8');
  assert.match(html, /<span class="format-line" id="format-line"><span class="rate-box" id="format-rate"/);
  assert.match(html, /<span class="format-channels" id="format-channels">/);
  assert.match(css, /\.rate-box\s*\{[^}]*\bwidth:\s*[\d.]+(?:em|px|ch);[^}]*\bwhite-space:\s*nowrap;/);
  assert.match(css, /\.rate-box\s*\{[^}]*\bfont-variant-numeric:\s*tabular-nums;/);
});
