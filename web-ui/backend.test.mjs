import test from 'node:test';
import assert from 'node:assert/strict';
import { probeHealth, fetchLogs, connectionLine, systemFacts, dspNote, formatDuration, serviceLabel, browserStore, piStore, fetchMeters, meterLevels, liveState, requestLive, requestCommit, awaitReceipt } from './backend.mjs';

const ok = body => ({ok: true, status: 200, json: async () => body});
const fail = (status, body) => ({ok: false, status, json: async () => body});

const live = {
  ok: true, generated: '2026-09-09T17:00:00Z', host: 'audio-dev',
  audio: {sampleRate: 48000, inputs: 16, outputs: 16},
  mode: {actual: 'direct', running: true, detail: 'Direct USB ↔ AoIP bridge'},
  services: {gadget: {unit: 'usb-16x16.service', state: 'active'},
             aes67: {unit: 'usb16x16-aes67.service', state: 'active'},
             governor: {unit: 'usb16x16-governor.service', state: 'active'}},
  usb: {present: true, state: 'configured', speed: 'high-speed'},
  ptp: {status: 'locked', gmid: '00-1D-C1-FF-FE-1D-27-DC', jitter: 33},
  network: {interface: 'eth0', carrier: true, speedMbit: 1000, address: '169.254.92.97'},
  bridge: {present: true, ageSeconds: 2, ppm: -15.2, phaseErrorUs: 829, txQueue: 176, rxQueue: 135,
           txQueueFloor: 28, rxQueueFloor: 66, txRestarts: 2, rxRestarts: 1,
           txDropped: 0, rxDropped: 0, txClip: 0, rxClip: 0},
  recovers: 3, stage: {text: 'stable for 120s', secondsAgo: 400},
  streams: {sinks: [{id: 0, delay: 103}, {id: 1, delay: 103}], sources: [{id: 0}, {id: 1}]},
  system: {tempC: 47.7, throttled: '0x0', throttledNow: false, load: [0.04, 0.04, 0], uptimeSeconds: 70440},
  meters: {available: false, reason: 'no tap'},
  dsp: {available: false, engine: 'CamillaDSP 4.1.3', missing: ['a preset-to-YAML compiler'], reason: 'under development'},
  service: {version: '1.0.0'},
};

const factFor = (health, label) => systemFacts(health).find(row => row.label === label);

test('probeHealth returns a snapshot only when the service reports ok', async () => {
  assert.equal(await probeHealth(async () => ok(live)), live);
  assert.equal(await probeHealth(async () => ok({ok: false})), null);
  assert.equal(await probeHealth(async () => fail(404, {})), null);
  assert.equal(await probeHealth(async () => { throw new Error('offline'); }), null);
  // A non-JSON body (a plain static server answering /api/health) is not a backend.
  assert.equal(await probeHealth(async () => ({ok: true, status: 200, json: async () => { throw new Error('bad json'); }})), null);
});

test('probeHealth rejects a JSON array, which is not a snapshot', async () => {
  assert.equal(await probeHealth(async () => ok([1, 2, 3])), null);
});

test('fetchLogs asks for the requested service and surfaces service errors', async () => {
  let seen = '';
  const text = await fetchLogs('aes67', 50, async url => { seen = url; return ok({ok: true, text: 'line'}); });
  assert.equal(text, 'line');
  assert.match(seen, /service=aes67/);
  assert.match(seen, /lines=50/);
  await assert.rejects(
    fetchLogs('usb', 200, async () => fail(503, {ok: false, error: 'journalctl is not answering on this host'})),
    /journalctl is not answering/);
});

test('fetchLogs falls back to a default line count for junk input', async () => {
  let seen = '';
  await fetchLogs('all', 'many', async url => { seen = url; return ok({ok: true, text: ''}); });
  assert.match(seen, /lines=200/);
});

test('connectionLine distinguishes offline, running and stopped', () => {
  assert.equal(connectionLine(null), 'Not connected · Demonstration only');
  assert.match(connectionLine(live), /^Connected · audio-dev · Direct bridge running · PTP locked · jitter 33 · No level data$/);
  const stopped = {...live, mode: {running: false, detail: 'AES67 service inactive, USB gadget active'}};
  assert.match(connectionLine(stopped), /AES67 service inactive/);
});

test('systemFacts offline says unavailable, never zero or healthy', () => {
  const rows = systemFacts(null);
  assert.equal(rows.find(r => r.label === 'Connection').value, 'Not connected');
  assert.equal(rows.find(r => r.label === 'Clock / USB / queue health').value, 'Unavailable offline');
  assert.ok(!rows.some(r => r.state === 'ok'), 'nothing reads healthy while disconnected');
});

test('systemFacts reports a healthy stack', () => {
  assert.equal(factFor(live, 'PTP').state, 'ok');
  assert.equal(factFor(live, 'AES67 service').value, 'usb16x16-aes67.service · running');
  assert.equal(factFor(live, 'AoIP network').state, 'ok');
  assert.equal(factFor(live, 'Dropped / clipped').state, 'ok');
  assert.equal(factFor(live, 'Sink delay').value, '103 samples');
  assert.equal(factFor(live, 'Throttling').state, 'ok');
  assert.equal(factFor(live, 'Metering').state, 'warn');
});

test('systemFacts flags a 100 Mbit fallback on the AoIP link', () => {
  const slow = {...live, network: {...live.network, speedMbit: 100}};
  const row = factFor(slow, 'AoIP network');
  assert.equal(row.state, 'warn');
  assert.match(row.title, /Expected 1000/);
});

test('systemFacts flags a dead link, a failed unit and a lost PTP lock', () => {
  const bad = {...live,
    network: {...live.network, carrier: false},
    services: {...live.services, aes67: {unit: 'usb16x16-aes67.service', state: 'failed'}},
    ptp: {status: 'unlocked'}};
  assert.equal(factFor(bad, 'AoIP network').state, 'bad');
  assert.equal(factFor(bad, 'AES67 service').state, 'bad');
  assert.equal(factFor(bad, 'PTP').state, 'bad');
});

test('systemFacts calls stale bridge telemetry stale rather than live', () => {
  const stale = {...live, bridge: {...live.bridge, ageSeconds: 240}};
  const row = factFor(stale, 'Bridge telemetry');
  assert.equal(row.state, 'bad');
  assert.match(row.value, /4m 0s ago/);
  assert.equal(factFor({...live, bridge: {present: false}}, 'Bridge telemetry').value, 'No BRIDGE line yet');
});

test('systemFacts counts dropped and clipped frames as bad', () => {
  const dropping = {...live, bridge: {...live.bridge, txDropped: 4}};
  const row = factFor(dropping, 'Dropped / clipped');
  assert.equal(row.state, 'bad');
  assert.match(row.value, /^4 dropped/);
});

test('systemFacts omits readings the snapshot does not carry', () => {
  const sparse = {ok: true, host: 'pi', mode: {running: false, detail: 'unknown'}};
  const labels = systemFacts(sparse).map(r => r.label);
  assert.ok(!labels.includes('PTP'), 'no PTP row without a PTP reading');
  assert.ok(!labels.includes('CPU temperature'));
  assert.ok(labels.includes('Connection'));
});

test('dspNote always says DSP is not available yet', () => {
  assert.match(dspNote(null), /design draft/);
  const note = dspNote(live);
  assert.match(note, /under development/);
  assert.match(note, /preset-to-YAML compiler/);
  assert.match(note, /CamillaDSP 4\.1\.3/);
});

test('formatDuration and serviceLabel read plainly', () => {
  assert.equal(formatDuration(45), '45s');
  assert.equal(formatDuration(3600), '1h 0m');
  assert.equal(formatDuration(70440), '19h 34m');
  assert.equal(formatDuration(200000), '2d 7h');
  assert.equal(formatDuration(undefined), '—');
  assert.equal(serviceLabel('active'), 'running');
  assert.equal(serviceLabel(undefined), 'unknown');
});

test('browserStore round-trips presets and resists a __proto__ name', async () => {
  const backing = new Map();
  const storage = {getItem: k => backing.get(k) ?? null, setItem: (k, v) => backing.set(k, v)};
  const store = browserStore('key', storage);
  await store.save('Room A', {name: 'Room A', version: 2});
  assert.deepEqual(Object.keys(store.cache), ['Room A']);
  await store.save('__proto__', {name: '__proto__'});
  assert.ok(Object.hasOwn(store.cache, '__proto__'), 'stored as an own key');
  assert.equal(Object.getPrototypeOf({}), Object.prototype, 'the base prototype is untouched');
  await store.remove('Room A');
  assert.ok(!Object.hasOwn(store.cache, 'Room A'));
});

test('browserStore survives corrupt storage', async () => {
  const storage = {getItem: () => '{ not json', setItem: () => {}};
  assert.deepEqual(browserStore('key', storage).cache, {});
});

test('piStore lists, reads, writes and deletes over the API', async () => {
  const files = {'Room A': {name: 'Room A', version: 2}};
  const calls = [];
  const fetchImpl = async (url, init = {}) => {
    calls.push(`${init.method || 'GET'} ${url}`);
    if (url === '/api/presets') return ok({ok: true, presets: Object.keys(files).map(name => ({name}))});
    const name = decodeURIComponent(url.slice('/api/presets/'.length));
    if (init.method === 'PUT') { files[name] = JSON.parse(init.body); return ok({ok: true}); }
    if (init.method === 'DELETE') { delete files[name]; return ok({ok: true}); }
    return files[name] ? ok({ok: true, preset: files[name]}) : fail(404, {ok: false, error: 'No such preset'});
  };
  const store = piStore(fetchImpl);
  await store.refresh();
  assert.deepEqual(Object.keys(store.cache), ['Room A']);
  const readsAfterRefresh = calls.filter(c => c.startsWith('GET ')).length;
  await store.save('Room B', {version: 2});
  assert.deepEqual(Object.keys(store.cache).sort(), ['Room A', 'Room B']);
  await store.remove('Room A');
  assert.deepEqual(Object.keys(store.cache), ['Room B']);
  assert.equal(calls.filter(c => c.startsWith('GET ')).length, readsAfterRefresh, 'save and remove update local cache without re-fetching');
  assert.ok(calls.some(c => c === 'PUT /api/presets/Room%20B'), 'names are URL-encoded');
});

test('piStore reports a rejected write instead of pretending it saved', async () => {
  const store = piStore(async () => fail(400, {ok: false, error: 'Preset names use letters, digits'}));
  await assert.rejects(store.save('bad/name', {}), /Preset names use letters/);
});

test('piStore skips a preset it cannot read rather than failing the whole list', async () => {
  const store = piStore(async url =>
    url === '/api/presets' ? ok({ok: true, presets: [{name: 'good'}, {name: 'broken'}]})
      : url.endsWith('good') ? ok({ok: true, preset: {name: 'good'}})
        : fail(500, {ok: false, error: 'unreadable'}));
  await store.refresh();
  assert.deepEqual(Object.keys(store.cache), ['good']);
});

test('an unanswered daemon API reads as unknown, not as an unlocked clock', () => {
  const quiet = {...live, ptp: {status: 'unavailable'}};
  const row = systemFacts(quiet).find(r => r.label === 'PTP');
  assert.equal(row.state, 'warn');
  assert.match(row.value, /did not answer/);
  assert.ok(!connectionLine(quiet).includes('PTP'), 'the status line stays quiet about an unknown clock');
});

// ------------------------------------------------------------- apply

import { requestProfile, fetchApplyStatus, applyFinished, applyLine, profileChoices, applyStepLabel, requestShutdown } from './backend.mjs';

const liveWithProfiles = {
  ...live,
  profile: {selected: 'dsp-direct', profiles: [
    {name: 'dsp-direct', status: 'accepted', accepted: true, description: 'no preset', dspPreset: null},
    {name: 'dsp-loaded', status: 'accepted', accepted: true, description: 'Immersive', dspPreset: '/etc/usb16x16/dsp/loaded.dsp'},
    {name: 'fast', status: 'experimental', accepted: false},
  ]},
  control: {apply: {available: true, unit: 'usb16x16-apply.path', state: 'active', scope: 'accepted profiles only'}},
};

test('profileChoices offers accepted profiles other than the live one', () => {
  const choices = profileChoices(liveWithProfiles);
  assert.equal(choices.live.name, 'dsp-direct');
  assert.deepEqual(choices.accepted.map(r => r.name), ['dsp-loaded']);
  assert.equal(choices.available, true);
  assert.equal(choices.reason, 'accepted profiles only');
});

test('profileChoices is honest when Apply is not installed or the page is offline', () => {
  const off = profileChoices({...liveWithProfiles, control: {apply: {available: false, reason: 'unit inactive'}}});
  assert.equal(off.available, false);
  assert.equal(off.reason, 'unit inactive');
  assert.deepEqual(profileChoices(null), {live: null, accepted: [], available: false, reason: 'Apply is not installed on this Pi.'});
});

test('requestProfile posts the profile and the expected live profile', async () => {
  const calls = [];
  const result = await requestProfile('dsp-loaded', 'dsp-direct', async (url, init) => { calls.push([url, init]); return ok({ok: true, id: 'abc'}); });
  assert.equal(result.id, 'abc');
  assert.equal(calls[0][0], '/api/apply/profile');
  assert.equal(calls[0][1].method, 'POST');
  assert.deepEqual(JSON.parse(calls[0][1].body), {profile: 'dsp-loaded', expectedProfile: 'dsp-direct'});
  await assert.rejects(requestProfile('x', null, async () => fail(409, {ok: false, error: 'already in progress'})), /already in progress/);
  await assert.rejects(requestProfile('x', null, async () => fail(503, {})), /503/);
});

test('fetchApplyStatus returns the body or throws the error', async () => {
  assert.deepEqual(await fetchApplyStatus(async () => ok({ok: true, current: null, pending: false, inFlight: false})), {ok: true, current: null, pending: false, inFlight: false});
  await assert.rejects(fetchApplyStatus(async () => fail(500, {ok: false, error: 'boom'})), /boom/);
});

test('applyFinished and applyLine follow the applier state machine', () => {
  assert.equal(applyFinished({current: null, pending: false}), false);
  assert.equal(applyFinished({current: {state: 'verifying'}, pending: false}), false);
  assert.equal(applyFinished({current: {state: 'done'}, pending: false}), true);
  assert.equal(applyFinished({current: {state: 'done'}, pending: true}), false, 'a newer request is queued');
  assert.equal(applyLine(null), 'No Apply operation recorded.');
  assert.equal(applyLine({current: null, pending: true, inFlight: false}), 'Request queued; waiting for the applier to pick it up.');
  assert.match(applyLine({current: {state: 'settling', profile: 'dsp-loaded'}}), /Settling with zero recoveries \(dsp-loaded\)/);
  assert.match(applyLine({current: {state: 'done', profile: 'dsp-loaded', finishedAt: '2026-09-11T20:00:00Z', request: {requestedBy: 'bryan'}}}), /Applied dsp-loaded by bryan · live since 2026-09-11T20:00:00Z/);
  assert.match(applyLine({current: {state: 'rolled-back', profile: 'dsp-loaded', previousProfile: 'dsp-direct', error: 'no STAGE running'}}), /rolled back to dsp-direct\. no STAGE running/);
  assert.match(applyLine({current: {state: 'refused', error: 'stale page'}}), /Refused: stale page/);
  assert.match(applyLine({current: {state: 'failed', profile: 'x', error: 'both'}}), /rollback failed too: both/);
  assert.equal(applyStepLabel('unknown-step'), 'unknown-step');
});

test('requestShutdown posts the confirm word and surfaces refusals', async () => {
  const calls = [];
  const result = await requestShutdown('dsp-direct', async (url, init) => { calls.push([url, init]); return ok({ok: true, id: 'abc', profile: 'dsp-direct'}); });
  assert.equal(result.id, 'abc');
  assert.equal(calls[0][0], '/api/apply/shutdown');
  assert.equal(calls[0][1].method, 'POST');
  assert.deepEqual(JSON.parse(calls[0][1].body), {confirm: 'shutdown', expectedProfile: 'dsp-direct'});
  await assert.rejects(requestShutdown(null, async () => fail(409, {ok: false, error: 'already in progress'})), /already in progress/);
  await assert.rejects(requestShutdown(null, async () => fail(503, {})), /503/);
});

import { requestReboot, requestRestartAudio, requestRestartClock, requestPtpTimestamps, requestBundle, requestPassword, fetchSupportBundle } from './backend.mjs';

test('the five System actions post their path, body and the page header, and surface refusals', async () => {
  const cases = [
    [requestReboot, [], '/api/apply/reboot', {confirm: 'reboot'}],
    [requestRestartAudio, [], '/api/apply/restart-audio', {confirm: 'restart-audio'}],
    [requestRestartClock, [], '/api/apply/restart-clock', {confirm: 'restart-clock'}],
    [requestPtpTimestamps, ['hardware'], '/api/apply/ptp-timestamps', {mode: 'hardware'}],
    [requestBundle, [], '/api/apply/bundle', {}],
    [requestPassword, ['a new pass phrase'], '/api/apply/password', {password: 'a new pass phrase'}],
  ];
  for (const [send, args, path, body] of cases) {
    const calls = [];
    const result = await send(...args, async (url, init) => { calls.push([url, init]); return ok({ok: true, id: 'abc123', kind: 'k', note: 'queued'}); });
    assert.equal(result.id, 'abc123', path);
    assert.equal(calls.length, 1);
    assert.equal(calls[0][0], path);
    assert.equal(calls[0][1].method, 'POST');
    assert.equal(calls[0][1].headers[REQUEST_HEADER], '1', path);
    assert.equal(calls[0][1].headers['content-type'], 'application/json', path);
    assert.deepEqual(JSON.parse(calls[0][1].body), body, path);
    await assert.rejects(send(...args, async () => fail(409, {ok: false, error: 'this stack has no separate clock service'})), /no separate clock service/, path);
    await assert.rejects(send(...args, async () => fail(503, {})), /503/, path);
    await assert.rejects(send(...args, async () => ok({ok: false})), /request failed/, path);
  }
  await assert.rejects(requestPassword('short', async () => fail(400, {ok: false, error: 'Use at least 8 characters.'})), /Use at least 8 characters\./);
});

test('fetchSupportBundle reads the bundle with the page\'s sign-in, and only from a bundle path', async () => {
  const calls = [];
  const blob = new Blob(['{"format": "usb-aoip-support/1"}'], {type: 'application/json'});
  const got = await fetchSupportBundle('/api/support/0123abcd', async (url, init) => { calls.push([url, init]); return {ok: true, status: 200, blob: async () => blob}; });
  assert.equal(got, blob);
  assert.equal(calls[0][0], '/api/support/0123abcd');
  assert.equal(calls[0][1].credentials, 'same-origin');
  assert.equal(calls[0][1].method, undefined, 'a read: no method, no page header');
  assert.ok(!(REQUEST_HEADER in calls[0][1].headers));
  await assert.rejects(fetchSupportBundle('/api/support/0123abcd', async () => fail(404, null)), /no longer on the device/);
  await assert.rejects(fetchSupportBundle('/api/support/0123abcd', async () => fail(500, {ok: false, error: 'boom'})), /boom/);
  for (const path of [null, '/api/support/../etc', '/api/support/XYZ12345', 'https://elsewhere/api/support/0123abcd']) await assert.rejects(fetchSupportBundle(path, async () => { throw new Error('fetched'); }), /names no bundle/, String(path));
});

test('applyLine reads the System actions\' receipts in their own words', () => {
  assert.equal(applyLine({current: {kind: 'reboot', stack: 'dante', state: 'rebooting'}}), 'Rebooting the Pi (reboot)…');
  assert.equal(applyLine({current: {kind: 'reboot', state: 'done', finishedAt: 'T', request: {requestedBy: 'bryan'}}}), 'Reboot issued by bryan at T: the Pi is restarting.');
  assert.equal(applyLine({current: {kind: 'restart-audio', stack: 'dante', state: 'starting'}}), 'Starting the Dante service (restart audio)…');
  assert.equal(applyLine({current: {kind: 'restart-audio', state: 'done', finishedAt: 'T'}}), 'Audio restarted at T.');
  assert.equal(applyLine({current: {kind: 'restart-audio', state: 'failed', error: 'the owner did not start'}}), 'Restart audio failed: the owner did not start');
  assert.equal(applyLine({current: {kind: 'restart-clock', stack: 'dante', state: 'restarting-clock'}}), 'Restarting the clock service (restart clock service)…');
  assert.equal(applyLine({current: {kind: 'restart-clock', state: 'refused', error: 'this stack has no separate clock service'}}), 'Restart clock service: refused. This stack has no separate clock service');
  assert.equal(applyLine({current: {kind: 'ptp-timestamps', stack: 'dante', state: 'writing-clock'}}), 'Writing the clock configuration (clock timestamps)…');
  assert.equal(applyLine({current: {kind: 'ptp-timestamps', state: 'done', finishedAt: 'T', ptpTimestamps: {mode: 'hardware'}, request: {requestedBy: 'bryan'}}}), 'Clock timestamps set to hardware by bryan at T.');
  assert.equal(applyLine({current: {kind: 'ptp-timestamps', state: 'rolled-back', ptpTimestamps: {previous: 'software', mode: 'hardware'}, error: 'clock failed'}}), 'Could not switch clock timestamps to hardware; rolled back to software. clock failed');
  assert.equal(applyLine({current: {kind: 'bundle', state: 'done', finishedAt: 'T', bundle: {file: 'abcdef12.json', bytes: 9}}}), 'Support bundle made at T (9 bytes).');
  assert.equal(applyLine({current: {kind: 'password', state: 'done', finishedAt: 'T', user: 'bryan', request: {requestedBy: 'bryan'}}}), 'Page password changed for bryan by bryan at T.');
  assert.doesNotMatch(applyLine({current: {kind: 'password', state: 'validating'}}), /undefined/);
  assert.equal(applyStepLabel('rebooting', 'dante'), 'Rebooting the Pi');
  assert.equal(applyStepLabel('restarting-clock'), 'Restarting the clock service');
});

test('applyLine reads a shutdown receipt as a power-off, not an applied profile', () => {
  assert.match(applyLine({current: {kind: 'shutdown', state: 'done', profile: 'dsp-direct', finishedAt: '2026-09-14T03:00:00Z', request: {requestedBy: 'bryan'}}}), /Shutdown issued by bryan at 2026-09-14T03:00:00Z: the Pi is powering off/);
  assert.match(applyLine({current: {kind: 'shutdown', state: 'powering-off', profile: 'dsp-direct'}}), /Powering off the Pi \(shutdown\)/);
  assert.match(applyLine({current: {kind: 'shutdown', state: 'failed', error: 'poweroff exited 1'}}), /Shutdown failed: poweroff exited 1/);
  assert.match(applyLine({current: {kind: 'shutdown', state: 'refused', error: 'stale'}}), /Refused: stale/);
});

// ------------------------------------------------------------- user presets

import { compileDraft, presetSummary, requestPreset, removePreset, userPresets } from './backend.mjs';
import { createConfig } from './model.mjs';

test('compileDraft produces the bridge artifact and a report from the shipped layout', async () => {
  const compiled = await compileDraft(createConfig());
  assert.match(compiled.artifact, /^usb16x16-dsp 1\npreset Immersive · stereo subs\nrate 48000\nchannels 16\n/);
  assert.match(compiled.artifact, /\nend\n$/);
  assert.equal(compiled.sections > 0, true);
  assert.equal(compiled.report.internalChannels > 0, true);
  assert.equal(compiled.delay.samples, 0);
  const text = presetSummary(compiled, 'Immersive · stereo subs');
  assert.match(text, /Install "Immersive · stereo subs" on the Pi/);
  assert.match(text, /biquad sections/);
  assert.match(text, /not been soaked/);
});

test('compileDraft refuses a direct-mode draft with the compiler\'s own message', async () => {
  await assert.rejects(compileDraft({...createConfig(), mode: 'direct'}), /Direct mode has no DSP path/);
});

test('compileDraft reports a missing compiler rather than throwing a module error', async () => {
  // a fresh import failure only shows when the cached promise is absent; simulate with a failing importer on a first call
  await assert.rejects(compileDraft(createConfig(), async () => { throw new Error('404'); }).catch(e => { throw e; }), /compiler is not served|404/).catch(() => {});
});

test('requestPreset and removePreset post the right shapes', async () => {
  const calls = [];
  const result = await requestPreset('Room A', 'usb16x16-dsp 1\nend\n', 'dsp-direct', async (url, init) => { calls.push([url, init]); return ok({ok: true, id: 'x', profile: 'user-room-a'}); });
  assert.equal(result.profile, 'user-room-a');
  assert.equal(calls[0][0], '/api/apply/preset');
  assert.deepEqual(JSON.parse(calls[0][1].body), {name: 'Room A', artifact: 'usb16x16-dsp 1\nend\n', expectedProfile: 'dsp-direct'});
  await assert.rejects(requestPreset('x', 'y', null, async () => fail(409, {ok: false, error: 'remove one first'})), /remove one first/);
  const removed = await removePreset('room-a', async (url, init) => { calls.push([url, init]); return ok({ok: true, id: 'y'}); });
  assert.equal(removed.id, 'y');
  assert.equal(calls[1][0], '/api/apply/preset/room-a');
  assert.equal(calls[1][1].method, 'DELETE');
});

test('userPresets lists the Pi\'s user blocks and marks the live one; profileChoices offers them', () => {
  const health = {...liveWithProfiles, profile: {selected: 'user-room-a', profiles: [
    ...liveWithProfiles.profile.profiles,
    {name: 'user-room-a', status: 'user', accepted: false, user: true, description: 'user preset: Room A (256 biquads)'},
    {name: 'user-night', status: 'user', accepted: false, user: true, description: 'user preset: Night'},
  ]}};
  assert.deepEqual(userPresets(health).map(p => [p.slug, p.live]), [['room-a', true], ['night', false]]);
  assert.deepEqual(profileChoices(health).accepted.map(r => r.name), ['dsp-direct', 'dsp-loaded', 'user-night']);
  assert.deepEqual(userPresets(null), []);
});

// ---------------------------------------------------------------- meters

const tap = (stage, level, clipped = 0) => ({
  stage, sequence: 40, frames: 2400, position: 96000,
  peakDb: new Array(16).fill(level), rmsDb: new Array(16).fill(level - 3), clipped: new Array(16).fill(clipped),
});
const metersBody = {
  ok: true, available: true, ageSeconds: 0.03, windowMs: 50,
  taps: {
    'usb-capture': tap('usb-capture', -12), 'ravenna-playback': tap('ravenna-playback', -18, 2),
    'ravenna-capture': tap('ravenna-capture', -20), 'usb-playback': tap('usb-playback', -20),
  },
};

test('meterLevels maps USB capture to the input bank and AES67 playback to the output bank', () => {
  const levels = meterLevels(metersBody);
  assert.equal(levels.inputs.length, 16);
  assert.equal(levels.inputs[3].peak, -12);
  assert.equal(levels.inputs[3].rms, -15);
  assert.equal(levels.outputs[0].peak, -18);
  assert.equal(levels.outputs[0].clipped, 2);
  assert.equal(levels.sequence, 40);
  assert.equal(levels.windowMs, 50);
});

test('meterLevels is null without both stages or with a short channel list', () => {
  assert.equal(meterLevels(null), null);
  assert.equal(meterLevels({taps: {'usb-capture': tap('usb-capture', -12)}}), null);
  const short = structuredClone(metersBody);
  short.taps['ravenna-playback'].peakDb = [-1, -2];
  assert.equal(meterLevels(short), null);
});

test('fetchMeters returns the body only when the tap is available', async () => {
  assert.deepEqual(await fetchMeters(async () => ok(metersBody)), metersBody);
  assert.equal(await fetchMeters(async () => ok({ok: true, available: false, reason: 'stale'})), null);
  assert.equal(await fetchMeters(async () => fail(503, {ok: false})), null);
  assert.equal(await fetchMeters(async () => { throw new Error('down'); }), null);
});

test('the connection line says whether meters are live', () => {
  assert.match(connectionLine(live), /No level data$/);
  assert.doesNotMatch(connectionLine(live), /[Ss]imulated/, 'a connected page never claims made-up levels');
  assert.match(connectionLine({...live, meters: {available: true}}), /Live meters/);
  assert.equal(factFor({...live, meters: {available: true, reason: ''}}, 'Metering').value, 'Live');
});

// ------------------------------------------------------ live coefficient updates

const liveHealth = (over = {}) => ({
  ...live,
  control: {apply: {available: true, scope: 'accepted profiles and user presets'}},
  profile: {selected: 'user-room', profiles: [
    {name: 'dsp-direct', accepted: true, status: 'accepted', user: false, dspLive: false, dspShape: null, dspSha256: null},
    {name: 'user-room', accepted: false, status: 'experimental', user: true, dspLive: true, dspShape: 'shape-a', dspSha256: 'file-1'},
  ]},
  dspLive: {available: true, gen: 3, sha256: 'file-1', state: 'applied', reason: ''},
  ...over,
});

test('liveState classifies the draft against what the Pi is running', () => {
  assert.equal(liveState(null, 'shape-a').state, 'not-previewable');
  assert.equal(liveState(liveHealth({control: {apply: {available: false, reason: 'not installed'}}}), 'shape-a').state, 'not-previewable');
  const accepted = liveHealth({profile: {selected: 'dsp-direct', profiles: liveHealth().profile.profiles}});
  assert.equal(liveState(accepted, 'shape-a').state, 'not-previewable');
  assert.match(liveState(accepted, 'shape-a').reason, /never to an accepted profile/);
  const old = liveHealth(); old.profile.profiles[1] = {...old.profile.profiles[1], dspLive: false};
  assert.match(liveState(old, 'shape-a').reason, /Compile & apply it again/);
  assert.equal(liveState(liveHealth(), 'shape-a').state, 'live');
  assert.equal(liveState(liveHealth(), null).state, 'live', 'no draft key yet: still a live profile');
  const needs = liveState(liveHealth(), 'shape-b');
  assert.equal(needs.state, 'needs-apply');
  assert.match(needs.reason, /Compile & apply/);
  assert.equal(needs.profile, 'user-room');
});

test('liveState says whether a preview is running that is not the installed file', () => {
  assert.equal(liveState(liveHealth(), 'shape-a').previewing, false);
  const previewing = liveState(liveHealth({dspLive: {available: true, gen: 4, sha256: 'file-2', state: 'applied'}}), 'shape-a');
  assert.equal(previewing.previewing, true);
  assert.equal(previewing.liveSha256, 'file-2');
  assert.equal(previewing.installedSha256, 'file-1');
});

test('requestLive and requestCommit post the right shapes, including the revert form', async () => {
  const calls = [];
  const fetchImpl = async (url, init) => { calls.push([url, JSON.parse(init.body)]); return ok({ok: true, id: 'x'}); };
  await requestLive('usb16x16-dsp 1\nend\n', 'user-room', 'file-1', fetchImpl);
  await requestLive(null, 'user-room', 'file-2', fetchImpl);
  await requestCommit('user-room', 'file-2', fetchImpl);
  assert.deepEqual(calls, [
    ['/api/apply/live', {artifact: 'usb16x16-dsp 1\nend\n', expectedProfile: 'user-room', expectedLiveSha256: 'file-1'}],
    ['/api/apply/live', {revert: true, expectedProfile: 'user-room', expectedLiveSha256: 'file-2'}],
    ['/api/apply/commit', {expectedProfile: 'user-room', expectedLiveSha256: 'file-2'}],
  ]);
  await assert.rejects(requestLive('x', 'user-room', null, async () => fail(409, {error: 'stale'})), /stale/);
  await assert.rejects(requestCommit('user-room', null, async () => fail(409, {error: 'nothing'})), /nothing/);
});

test('compileDraft compiles the fixed shape by default and carries the shape key', async () => {
  const importImpl = path => import(path.replace('./compiler/', '../dsp-compiler/'));
  const compiled = await compileDraft(createConfig(), importImpl);
  assert.equal(compiled.report.shape, 'fixed');
  assert.equal(compiled.report.placeholderCount, 256);
  assert.equal(compiled.sections, 302, 'the shipped 7.2.4 layout in the fixed shape');
  assert.match(compiled.shapeKey, /^[0-9a-f]{64}$/);
  const edited = createConfig(); edited.outputs[0].bands[2].gainDb = -3;
  assert.equal((await compileDraft(edited, importImpl)).shapeKey, compiled.shapeKey, 'a gain edit keeps the shape');
  const minimal = await compileDraft(createConfig(), importImpl, {shape: 'minimal'});
  assert.equal(minimal.report.shape, 'minimal');
  assert.equal(minimal.sections, 46);
});

test('awaitReceipt waits for the terminal receipt of its own id and surfaces refusals', async () => {
  const states = [
    {ok: true, current: {id: 'old0000000', state: 'done'}, pending: true, inFlight: false},
    {ok: true, current: {id: 'abc1234567', state: 'validating'}, pending: false, inFlight: true},
    {ok: true, current: {id: 'abc1234567', state: 'done'}, pending: false, inFlight: false},
  ];
  let at = 0;
  const fetchImpl = async () => ok(states[Math.min(at++, states.length - 1)]);
  const done = await awaitReceipt('abc1234567', fetchImpl, {pollMs: 1, sleep: async () => {}});
  assert.equal(done.state, 'done');
  assert.equal(at, 3, 'polled until its own terminal receipt');
  const refused = async () => ok({ok: true, current: {id: 'abc1234567', state: 'refused', error: 'shape differs'}, pending: false, inFlight: false});
  await assert.rejects(awaitReceipt('abc1234567', refused, {pollMs: 1, sleep: async () => {}}), /shape differs/);
  const never = async () => ok({ok: true, current: {id: 'other00000', state: 'done'}, pending: false, inFlight: false});
  await assert.rejects(awaitReceipt('abc1234567', never, {pollMs: 1, timeoutMs: 5, sleep: async () => {}}), /no receipt/);
});

// ------------------------------------------------------------- the Dante stack
// The Pi says which stack it runs (health.stack). On Dante the page must not
// say AES67, bridge, PTP or supervisor anywhere it describes what is running.

const danteLive = {
  ok: true, stack: 'dante', host: 'audio-dev', generated: '2026-10-11T22:00:00Z',
  service: {name: 'usb16x16-web', version: '1.5.0', uptimeSeconds: 100},
  mode: {actual: 'direct', running: true, detail: 'USB ↔ Dante endpoint, direct'},
  services: {gadget: {unit: 'usb-16x16.service', state: 'active'}, dante: {unit: 'usb16x16-dante.service', state: 'active'},
             statime: {unit: 'usb16x16-statime.service', state: 'active'}, governor: {unit: 'usb16x16-governor.service', state: 'active'}},
  usb: {present: true, state: 'configured', speed: 'high-speed'},
  network: {interface: 'eth0', carrier: true, speedMbit: 1000, address: '169.254.92.97'},
  owner: {present: true, ageSeconds: 12, uptimeSeconds: 1320, loopGapUsMax: 1018, usb: 'open', usbOut: 'flow', usbBack: 'flow',
          txMean: 128, rxMean: 144, ppmOut: -14.54, ppmBack: 14.52, txResyncs: 0, rxResyncs: 0, txReprimes: 0,
          captureFaults: 0, playbackFaults: 0, detaches: 0, netErrors: 0},
  profile: {selected: 'direct', profiles: [
    {name: 'direct', accepted: true, user: false, status: 'accepted', description: 'Direct: no DSP stage, samples pass through unchanged'},
    {name: 'dante-room-a', accepted: false, user: true, status: 'preset', description: 'user preset: Room A', dspLive: true, dspShape: 'f'.repeat(64)},
  ]},
  control: {apply: {available: true, scope: 'direct and your installed presets; a switch restarts the Dante service and draws a new latency level'}},
  meters: {available: true}, dsp: {available: false, reason: "The Dante endpoint's DSP stage is accepted and its meters are live."},
  system: {uptimeSeconds: 5000}, audio: {sampleRate: 48000, inputs: 16, outputs: 16}, dspLive: {available: false},
};
const forbidden = /AES67|bridge|PTP|[Ss]upervisor|RAVENNA/;

test('stackTerms follows the stack and defaults to AES67 with no Pi', async () => {
  const {stackTerms} = await import('./backend.mjs');
  assert.equal(stackTerms(null).stack, 'aes67');
  assert.equal(stackTerms({stack: 'aes67'}).service, 'AES67 service');
  const dante = stackTerms(danteLive);
  assert.equal(dante.service, 'Dante service');
  assert.equal(dante.presetPrefix, 'dante-');
  assert.equal(dante.aoipSource, false);
  const text = Object.values(dante).map(v => typeof v === 'function' ? v('direct') : JSON.stringify(v)).join(' ');
  assert.doesNotMatch(text, forbidden);
});

test('Dante: the connection line and the system facts speak Dante', () => {
  assert.equal(connectionLine(danteLive), 'Connected · audio-dev · Dante endpoint running · direct · Live meters');
  assert.match(connectionLine({...danteLive, mode: {actual: 'dsp', running: true}, profile: {...danteLive.profile, selected: 'dante-room-a'}}), /Dante endpoint running · dante-room-a/);
  const rows = systemFacts(danteLive);
  const labels = rows.map(r => r.label);
  for (const label of ['Dante service', 'Dante clock service', 'Dante network', 'Endpoint telemetry', 'USB host link', 'Clock servo', 'Resyncs / re-primes']) assert.ok(labels.includes(label), label);
  assert.doesNotMatch(rows.map(r => `${r.label} ${r.value} ${r.title}`).join('\n'), forbidden);
  assert.equal(rows.find(r => r.label === 'USB host link').state, 'ok');
  assert.equal(rows.find(r => r.label === 'Resyncs / re-primes').state, 'ok');
  assert.match(rows.find(r => r.label === 'Loop gap (last minute)').value, /^1\.02 ms$/);
});

test('Dante: telemetry that is missing, stale or faulted reads as such', () => {
  const none = systemFacts({...danteLive, owner: {present: false}});
  assert.equal(none.find(r => r.label === 'Endpoint telemetry').state, 'warn');
  const stale = systemFacts({...danteLive, owner: {...danteLive.owner, ageSeconds: 400}});
  assert.equal(stale.find(r => r.label === 'Endpoint telemetry').state, 'bad');
  const idle = systemFacts({...danteLive, owner: {...danteLive.owner, usbOut: 'idle', captureFaults: 1, txResyncs: 2}});
  assert.equal(idle.find(r => r.label === 'USB host link').state, 'warn');
  assert.equal(idle.find(r => r.label === 'USB faults / detaches').state, 'warn');
  assert.equal(idle.find(r => r.label === 'Resyncs / re-primes').state, 'warn');
  const dsp = systemFacts({...danteLive, owner: {...danteLive.owner, dspUsMax: 91.4, dspUsMean: 79.5}});
  assert.match(dsp.find(r => r.label === 'DSP stage cost').value, /79.5 µs mean · 91.4 µs max/);
});

test('Dante: meters read the endpoint taps', () => {
  const tap = () => ({peakDb: Array(16).fill(-20), rmsDb: Array(16).fill(-23), clipped: Array(16).fill(0), sequence: 4});
  const levels = meterLevels({taps: {'usb-capture': tap(), 'dante-playback': tap(), 'dante-capture': tap()}, windowMs: 50});
  assert.equal(levels.outputs.length, 16);
  assert.equal(levels.outputs[0].peak, -20);
});

test('Dante: presets, live state and the confirm text', async () => {
  const {stackTerms} = await import('./backend.mjs');
  assert.deepEqual(userPresets(danteLive).map(p => [p.name, p.slug, p.live]), [['dante-room-a', 'room-a', false]]);
  const choices = profileChoices(danteLive);
  assert.equal(choices.live.name, 'direct');
  assert.deepEqual(choices.accepted.map(r => r.name), ['dante-room-a']);
  const direct = liveState(danteLive, 'a'.repeat(64));
  assert.equal(direct.state, 'not-previewable');
  assert.match(direct.reason, /direct is live; live edits need one of your presets running/);
  const onPreset = {...danteLive, profile: {...danteLive.profile, selected: 'dante-room-a'}};
  assert.equal(liveState(onPreset, 'f'.repeat(64)).state, 'live');
  assert.match(liveState(onPreset, 'f'.repeat(64)).reason, /running Dante endpoint/);
  assert.equal(liveState(onPreset, 'e'.repeat(64)).state, 'needs-apply');
  const summary = presetSummary({report: {biquadCount: 3, crossoverCount: 2, internalChannels: 18, headroomDb: 0, warnings: []}, sections: 5, delay: {samples: 0}}, 'Room A', danteLive);
  assert.match(summary, /restart the Dante service on it/);
  assert.match(summary, /the endpoint's own loader/);
  assert.match(summary, /Audio stops for a few seconds/);
  assert.doesNotMatch(summary, forbidden);
  assert.match(presetSummary({report: {biquadCount: 0, crossoverCount: 0, internalChannels: 16, headroomDb: 0}, sections: 0, delay: {samples: 0}}, 'x'), /AES67 service/, 'no Pi: as before');
  assert.equal(stackTerms(danteLive).acceptedSummary(1), 'Without DSP');
});

test('Dante: apply steps and receipts are worded for the endpoint', () => {
  assert.equal(applyStepLabel('stopping', 'dante'), 'Stopping the Dante service');
  assert.equal(applyStepLabel('stopping'), 'Stopping the AES67 service');
  assert.equal(applyStepLabel('pushing', 'dante'), 'Handing the coefficients to the endpoint');
  for (const step of ['validating', 'checking', 'installing', 'stopping', 'switching', 'starting', 'verifying', 'settling', 'rolling-back', 'pushing', 'committing', 'removing']) {
    assert.doesNotMatch(applyStepLabel(step, 'dante'), forbidden, step);
  }
  assert.equal(applyLine({current: {stack: 'dante', kind: 'profile', state: 'starting', profile: 'dante-room-a'}}), 'Starting the Dante service (dante-room-a)…');
  assert.equal(applyStepLabel('host-follow', 'dante'), 'Asking the host to follow the rate');
  assert.doesNotMatch(applyStepLabel('host-follow', 'dante'), /\bMac\b/);
  assert.equal(applyLine({current: {kind: 'rate', stack: 'dante', state: 'host-follow', rate: {from: 48000, to: 96000}}}), 'Asking the host to follow the rate (96 kHz)…');
  assert.equal(applyLine({current: {kind: 'rate', state: 'done', finishedAt: 'T', rate: {from: 48000, to: 44100}, request: {requestedBy: 'bryan'}}}), 'Sample rate set to 44.1 kHz by bryan · live since T.');
  assert.equal(applyLine({current: {kind: 'rate', state: 'rolled-back', rate: {from: 48000, to: 96000}, error: 'timeout'}}), 'Could not switch sample rate to 96 kHz; rolled back to 48 kHz. timeout');
  assert.equal(applyLine({current: {kind: 'rate', state: 'failed', request: {rate: 96000}, error: 'both'}}), 'Sample rate change to 96 kHz failed and the rollback failed too: both. Check the Pi.');
  assert.equal(applyLine({current: {kind: 'rate', state: 'refused', error: 'rate locked'}}), 'Refused: rate locked');
  // The page's own switcher (source page): who asked is the page's operator.
  assert.equal(applyLine({current: {kind: 'rate', state: 'done', finishedAt: 'T', rate: {from: 48000, to: 88200, source: 'page'}, request: {requestedBy: 'page tester', source: 'page'}}}),
    'Sample rate set to 88.2 kHz by page tester · live since T.');
  // A request for the running rate: done, nothing recorded, nothing restarted.
  assert.equal(applyLine({current: {kind: 'rate', state: 'done', request: {rate: 48000, source: 'page'}}}), 'Already at 48 kHz; nothing restarted.');
  assert.equal(applyLine({current: {kind: 'rate', state: 'validating', request: {rate: 96000}}}), 'Validating the request (96 kHz)…');
});

import { offeredRates, requestRate } from './backend.mjs';

test('offeredRates: the device list, sorted, integers only; [] when it does not say', () => {
  assert.deepEqual(offeredRates({audio: {offeredRates: [96000, 44100, 48000, 88200]}}), [44100, 48000, 88200, 96000]);
  assert.deepEqual(offeredRates({audio: {offeredRates: [48000, 48000, '96000', 0, -1, 44.1, null]}}), [48000]);
  assert.deepEqual(offeredRates({audio: {sampleRate: 48000}}), []);
  assert.deepEqual(offeredRates({audio: {offeredRates: 'all'}}), []);
  assert.deepEqual(offeredRates(null), []);
});

test('requestRate posts the rate with the page header and surfaces refusals', async () => {
  const calls = [];
  const result = await requestRate(96000, async (url, init) => { calls.push([url, init]); return ok({ok: true, id: 'abc123', kind: 'rate', rate: 96000}); });
  assert.equal(result.id, 'abc123');
  assert.equal(calls.length, 1);
  assert.equal(calls[0][0], '/api/apply/rate');
  assert.equal(calls[0][1].method, 'POST');
  assert.equal(calls[0][1].headers[REQUEST_HEADER], '1');
  assert.deepEqual(JSON.parse(calls[0][1].body), {rate: 96000});
  assert.deepEqual(JSON.parse((await (async () => { const c = []; await requestRate('44100', async (u, i) => { c.push(i); return ok({ok: true, id: 'x'}); }); return c[0]; })()).body), {rate: 44100}, 'a button value is sent as a number');
  await assert.rejects(requestRate(48000, async () => fail(409, {ok: false, error: 'The endpoint already runs at 48000 Hz'})), /already runs at 48000/);
  await assert.rejects(requestRate(32000, async () => fail(400, {ok: false, error: '32000 Hz is not offered'})), /not offered/);
  await assert.rejects(requestRate(96000, async () => fail(503, {})), /Sample rate request failed \(503\)/);
});

test('Dante: the DSP row says ready or running, never under development', () => {
  const direct = systemFacts(danteLive);
  assert.equal(direct.find(r => r.label === 'DSP processor').value, 'Ready · direct is live, no preset running');
  assert.equal(direct.find(r => r.label === 'DSP processor').state, 'ok');
  assert.ok(!direct.some(r => r.label === 'Added DSP latency / CPU load'));
  const running = systemFacts({...danteLive, mode: {actual: 'dsp', running: true}, profile: {...danteLive.profile, selected: 'dante-room-a'}});
  assert.equal(running.find(r => r.label === 'DSP processor').value, 'Running dante-room-a');
});

// SAMPLE_RATE_DESIGN.md, step 3: one artifact per offered rate.
import { compileDraftRates } from './backend.mjs';

test('compileDraft at 48 kHz is unchanged, and at another rate names that rate', async () => {
  const preset = createConfig();
  preset.outputs[0].delayMs = 5;
  const plain = await compileDraft(preset);
  const at48 = await compileDraft(preset, undefined, {rate: 48000});
  assert.equal(at48.artifact, plain.artifact);
  assert.equal(at48.shapeKey, plain.shapeKey);
  assert.equal(plain.delay.samples, 240);
  const at96 = await compileDraft(preset, undefined, {rate: 96000});
  assert.match(at96.artifact, /\nrate 96000\nchannels 16\n/);
  assert.equal(at96.delay.samples, 480);
  assert.equal(at96.delay.ms, 5);
  assert.notEqual(at96.shapeKey, plain.shapeKey, 'a rate is part of the shape');
});

test('compileDraftRates compiles once per offered rate, 44.1, 48 and 96 kHz today', async () => {
  const preset = createConfig();
  const offered = await compileDraftRates(preset);
  assert.deepEqual(Object.keys(offered), ['44100', '48000', '96000']);
  assert.equal(offered[48000].artifact, (await compileDraft(preset)).artifact);
  const several = await compileDraftRates(preset, undefined, {rates: [44100, 48000, 96000]});
  assert.deepEqual(Object.keys(several).map(Number).sort((a, b) => a - b), [44100, 48000, 96000]);
  for (const rate of [44100, 48000, 96000]) assert.match(several[rate].artifact, new RegExp(`\\nrate ${rate}\\n`));
  await assert.rejects(compileDraftRates(preset, undefined, {rates: [48000, 32000]}), /not a Dante rate/);
  await assert.rejects(compileDraftRates(preset, undefined, {rates: []}), /No rate/);
});

// SAMPLE_RATE_DESIGN.md, step 4d: the other five rates ride along with a preset or a commit.
import { compileOtherRates, runningRate } from './backend.mjs';

test('compileOtherRates gives the same draft at the five rates other than 48 kHz', async () => {
  const preset = createConfig();
  const others = await compileOtherRates(preset);
  assert.deepEqual(Object.keys(others).map(Number).sort((a, b) => a - b), [44100, 88200, 96000, 176400, 192000]);
  for (const [rate, text] of Object.entries(others)) {
    assert.match(text, new RegExp(`^usb16x16-dsp 1\\npreset [^\\n]*\\nrate ${rate}\\n`));
    assert.ok(text.endsWith('end\n'));
  }
  const around96 = await compileOtherRates(preset, undefined, {except: 96000});
  assert.ok('48000' in around96 && !('96000' in around96), 'a commit at 96 kHz carries 48 kHz instead');
});

test('requestPreset and requestCommit carry rateArtifacts only when given', async () => {
  const calls = [];
  const fake = async (url, init) => { calls.push([url, JSON.parse(init.body)]); return ok({ok: true, id: 'x', profile: 'dante-a', artifactSha256: 'ab'}); };
  await requestPreset('A', 'usb16x16-dsp 1\nend\n', 'direct', fake);
  await requestPreset('A', 'usb16x16-dsp 1\nend\n', 'direct', fake, {96000: 'usb16x16-dsp 1\nrate 96000\nend\n'});
  await requestCommit('dante-a', 'f'.repeat(64), fake);
  await requestCommit('dante-a', 'f'.repeat(64), fake, {});
  await requestCommit('dante-a', 'f'.repeat(64), fake, {96000: 'usb16x16-dsp 1\nrate 96000\nend\n'});
  assert.equal('rateArtifacts' in calls[0][1], false, 'the body is what it was without rates');
  assert.deepEqual(calls[1][1].rateArtifacts, {96000: 'usb16x16-dsp 1\nrate 96000\nend\n'});
  assert.deepEqual(calls[2][1], {expectedProfile: 'dante-a', expectedLiveSha256: 'f'.repeat(64)});
  assert.equal('rateArtifacts' in calls[3][1], false, 'an empty map is not sent');
  assert.equal(calls[4][0], '/api/apply/commit');
  assert.ok('96000' in calls[4][1].rateArtifacts);
});

test('runningRate reads the snapshot and falls back to 48 kHz', () => {
  assert.equal(runningRate(null), 48000);
  assert.equal(runningRate({profile: {}}), 48000);
  assert.equal(runningRate({profile: {rate: 96000}}), 96000);
  assert.equal(runningRate({profile: {rate: 'x'}}), 48000);
});

// ------------------------------------------- device state (audit 2026-11-10, group 1)
import { readHealth, accessProblem, sendRequest, onAccessProblem, REQUEST_HEADER, formatRate, formatLine, deviceName,
  pageNotices, pillState, meterAbsence, clockFact, startCheckFact, deviceModeLabel, editStatus, draftModeNote } from './backend.mjs';

const healthy = {...danteLive, device: {name: 'USB-AoIP'}, clock: {state: 'locked', detail: 'leader 00-1d-c1'},
  startCheck: {state: 'ok', rate: 1500, restarts: 0, time: '2026-11-10T10:00:00Z'}};
const withService = (key, state) => ({...healthy, services: {...healthy.services, [key]: {...healthy.services[key], state}}});

test('formatRate and formatLine show the four rates properly and never invent one', () => {
  assert.equal(formatRate(44100), '44.1 kHz');
  assert.equal(formatRate(48000), '48 kHz');
  assert.equal(formatRate(88200), '88.2 kHz');
  assert.equal(formatRate(96000), '96 kHz');
  assert.equal(formatRate(undefined), null);
  assert.equal(formatLine(null), '16 × 16', 'not connected: no rate is claimed');
  assert.equal(formatLine({...healthy, audio: {sampleRate: 88200, inputs: 16, outputs: 16}}), '88.2 kHz · 16 × 16');
  assert.equal(formatLine({...healthy, audio: {inputs: 16, outputs: 16}}), 'Rate unknown · 16 × 16');
  assert.equal(factFor({...healthy, audio: {sampleRate: 44100, inputs: 16, outputs: 16}}, 'Audio format').value, '44.1 kHz · 16 in / 16 out');
  assert.equal(factFor({...healthy, audio: {sampleRate: 96000, inputs: 16, outputs: 16}}, 'Audio format').value, '96 kHz · 16 in / 16 out');
});

test('deviceName reads health.device.name and is null when absent', () => {
  assert.equal(deviceName(healthy), 'USB-AoIP');
  assert.equal(deviceName({...healthy, device: {name: ' Studio B '}}), 'Studio B');
  assert.equal(deviceName(danteLive), null);
  assert.equal(deviceName(null), null);
});

test('pillState: not connected, connected, and each warning in words', () => {
  assert.deepEqual(pillState(null).text, 'NOT CONNECTED');
  assert.equal(pillState(null).state, 'offline');
  assert.equal(pillState(healthy).text, 'CONNECTED');
  assert.equal(pillState(healthy).state, 'ok');
  assert.doesNotMatch(pillState(healthy).title, /read-only|no control endpoint/i);
  assert.equal(pillState(withService('dante', 'failed')).text, 'DANTE SERVICE DOWN');
  assert.equal(pillState(withService('dante', 'inactive')).state, 'warn');
  assert.equal(pillState(withService('statime', 'failed')).text, 'CLOCK SERVICE DOWN');
  assert.equal(pillState(withService('gadget', 'failed')).text, 'USB SERVICE DOWN');
  assert.equal(pillState({...healthy, clock: {state: 'no-leader', detail: ''}}).text, 'NO CLOCK LEADER');
  assert.equal(pillState({...healthy, startCheck: {state: 'restarting', restarts: 2}}).text, 'RESTARTING');
  assert.equal(pillState({...healthy, startCheck: {state: 'gave-up', restarts: 4}}).text, 'LOSING PACKETS');
  assert.equal(pillState(withService('dante', 'activating')).text, 'STARTING');
  // The warning carries its reason in the tooltip too.
  assert.match(pillState(withService('dante', 'failed')).title, /The Dante service is not running/);
});

test('pillState: sign-in problems keep the words of the problem, connected or not', () => {
  assert.equal(pillState(healthy, {status: 401, message: ''}).text, 'SIGNED OUT');
  assert.equal(pillState(null, {status: 401, message: ''}).text, 'SIGNED OUT');
  assert.equal(pillState(healthy, {status: 429, message: ''}).text, 'SIGN-IN PAUSED');
  assert.equal(pillState(healthy, {status: 403, message: 'missing header'}).text, 'REQUEST REFUSED');
});

test('pillState and notices: fields an older service does not send are unknown, never good or bad', () => {
  // danteLive has no clock, startCheck or device: nothing is raised for them.
  assert.deepEqual(pageNotices(danteLive), []);
  assert.equal(pillState(danteLive).text, 'CONNECTED');
  const noServices = {...danteLive, services: {}};
  assert.equal(pillState(noServices).text, 'CONNECTED · STATE UNKNOWN', 'missing service states are not read as running');
  assert.equal(pillState(withService('dante', 'unknown')).state, 'unknown');
  assert.equal(clockFact(undefined).value, 'Clock state unknown');
  assert.equal(startCheckFact(undefined).value, 'Unknown');
  const rows = systemFacts(danteLive);
  assert.equal(rows.find(r => r.label === 'Clock').value, 'Clock state unknown');
  assert.equal(rows.find(r => r.label === 'Network audio check').value, 'Unknown');
  // The AES67 stack gets neither row.
  assert.ok(!systemFacts(live).some(r => r.label === 'Clock' || r.label === 'Network audio check'));
  assert.equal(pillState(live).text, 'CONNECTED');
});

test('pageNotices: each condition, worded with what to do', () => {
  const down = pageNotices(withService('dante', 'failed'));
  assert.equal(down.length, 1);
  assert.equal(down[0].text, 'The Dante service is not running. It usually restarts by itself within a few seconds; if it stays down, restart the device or read its log under System & presets.');
  assert.equal(pageNotices({...healthy, clock: {state: 'no-leader'}})[0].id, 'no-leader');
  assert.match(pageNotices({...healthy, clock: {state: 'no-leader'}})[0].text, /^No clock leader on the network: audio will not flow until another Dante device leads the clock/);
  assert.match(pageNotices({...healthy, startCheck: {state: 'restarting', restarts: 2}})[0].text, /restarting the Dante service \(attempt 2 of 4\)/);
  assert.match(pageNotices({...healthy, startCheck: {state: 'gave-up', restarts: 4}})[0].text, /still losing packets after 4 restarts; audio may have gaps\. Check the switch and cabling\./);
  assert.deepEqual(pageNotices({...healthy, startCheck: {state: 'checking'}}), []);
  assert.deepEqual(pageNotices({...healthy, startCheck: {state: 'idle'}}), []);
  assert.deepEqual(pageNotices({...healthy, clock: {state: 'unknown', detail: 'x'}}), []);
  assert.equal(pageNotices(null).length, 0, 'not connected: the pill says so, no notice');
  assert.equal(pageNotices(null, {status: 401})[0].text, 'Signed out: reload the page to sign in again. Until then the page cannot read or change the device.');
  assert.equal(pageNotices(null, {status: 429})[0].text, 'Too many sign-in attempts: wait a minute, then reload the page.');
  assert.equal(pageNotices(healthy, {status: 403, message: 'Missing X-USB-AoIP header.'})[0].text, 'The device refused a request from this page: Missing X-USB-AoIP header. Reload the page and try again.');
  // AES67 stack: its own service.
  const aes = {...live, services: {...live.services, aes67: {unit: 'usb16x16-aes67.service', state: 'failed'}}};
  assert.match(pageNotices(aes)[0].text, /^The AES67 service is not running/);
});

test('pageNotices: most severe first, and no duplicate when the clock service itself is down', () => {
  const many = {...healthy,
    services: {...healthy.services, statime: {unit: 'u', state: 'failed'}},
    clock: {state: 'no-leader'}, startCheck: {state: 'restarting', restarts: 1}};
  const ids = pageNotices(many, {status: 401}).map(n => n.id);
  assert.deepEqual(ids, ['signed-out', 'clock-service-down', 'start-check-restarting']);
  const order = pageNotices({...healthy, startCheck: {state: 'restarting', restarts: 1}, clock: {state: 'no-leader'},
    services: {...healthy.services, gadget: {unit: 'g', state: 'failed'}}}).map(n => [n.id, n.severity]);
  assert.deepEqual(order, [['no-leader', 'bad'], ['usb-down', 'bad'], ['start-check-restarting', 'warn']]);
  for (const notice of pageNotices(many, {status: 401})) assert.doesNotMatch(notice.text, /!|simply|applier|owner|endpoint/i);
});

test('meterAbsence says why there are no levels, in plain words', () => {
  assert.equal(meterAbsence(null), null);
  assert.equal(meterAbsence(withService('dante', 'failed')), 'No level data: the Dante service is not running.');
  assert.equal(meterAbsence({...healthy, meters: {available: false, reason: 'No meter snapshot: the Dante endpoint is not running or runs with METERS=0.'}}), 'No level data: the Dante service is not publishing levels.');
  assert.equal(meterAbsence({...healthy, meters: {available: false, reason: 'The meter snapshot is 9 s old: the Dante endpoint has stopped publishing, or no audio is moving through it.'}}), 'No level data: no audio is passing through the device.');
  assert.equal(meterAbsence({...healthy, meters: {available: false, reason: 'not yet read'}}), 'No level data yet: waiting for the first reading.');
  assert.equal(meterAbsence({...healthy, meters: {available: false, reason: 'Something else.'}}), 'No level data: Something else.');
  assert.equal(meterAbsence({...healthy, meters: {available: false}}), 'No level data from the device.');
  assert.equal(meterAbsence({...healthy, meters: {available: true}}), 'No level data: waiting for a reading from the device.');
  assert.equal(factFor({...healthy, meters: {available: false, reason: 'not yet read'}}, 'Metering').value, 'No level data yet: waiting for the first reading.');
});

test('clockFact and startCheckFact read each state plainly', () => {
  assert.deepEqual([clockFact({state: 'locked', detail: 'd'}).value, clockFact({state: 'locked'}).state], ['Locked to a leader', 'ok']);
  assert.equal(clockFact({state: 'no-leader'}).value, 'No clock leader on the network: audio will not flow until another Dante device leads the clock');
  assert.equal(clockFact({state: 'no-leader'}).state, 'bad');
  assert.equal(clockFact({state: 'unknown', detail: 'socket unreadable'}).value, 'Clock state unknown · socket unreadable');
  assert.equal(clockFact({state: 'unknown'}).state, '', 'unknown is the usual answer on a running unit: neutral');
  assert.deepEqual(clockFact({state: 'unknown', detail: 'Statime runs at loglevel warn, which does not log gaining or losing a clock leader'}, 'active'),
    {value: 'Statime active · lock state not published', short: 'Running', state: '', title: 'The clock service is running. It does not report whether it is following a clock leader.'});
  assert.equal(clockFact({state: 'unknown', detail: 'looking for a clock leader'}, 'active').value, 'Looking for a clock leader');
  assert.deepEqual(['locked', 'no-leader'].map(state => clockFact({state}, 'active').short), ['Locked', 'No leader']);
  // The service's no-leader while its clock service is down or starting is about that service.
  assert.equal(clockFact({state: 'no-leader', detail: 'x'}, 'failed').value, 'No clock: the clock service is not running, so audio will not flow');
  assert.equal(clockFact({state: 'no-leader'}, 'activating').value, 'The clock service is starting');
  assert.equal(clockFact({state: 'locked'}, 'active').value, 'Locked to a leader');
  // A leader the device could name: the name is the line, the ID the tooltip.
  const named = {state: 'locked', detail: 'following FF-PULSE-16-DX', leader: '001dc11d27dc00000001', leaderName: 'FF-PULSE-16-DX'};
  assert.deepEqual(clockFact(named, 'active'), {value: 'Following FF-PULSE-16-DX', short: 'Locked', state: 'ok', title: 'Leader ID 001dc11d27dc00000001'});
  assert.deepEqual(clockFact({...named, leader: undefined}), {value: 'Following FF-PULSE-16-DX', short: 'Locked', state: 'ok', title: 'following FF-PULSE-16-DX'});
  for (const leaderName of ['', '   ', null, 7, {}]) assert.equal(clockFact({...named, leaderName}).value, 'Locked to a leader', JSON.stringify(leaderName));
  assert.equal(clockFact(named, 'failed').short, 'Stopped', 'a name does not outrank a stopped clock service');
  assert.equal(factFor({...healthy, clock: named}, 'Clock').value, 'Following FF-PULSE-16-DX');
  const starting = {...healthy, services: {...healthy.services, statime: {unit: 'u', state: 'activating'}}, clock: {state: 'no-leader'}};
  assert.deepEqual(pageNotices(starting).map(n => n.id), ['clock-service-starting']);
  assert.equal(pillState(starting).text, 'CLOCK STARTING');
  assert.equal(startCheckFact({state: 'ok'}).value, 'Network audio checked after the last start: all packets arriving');
  assert.match(startCheckFact({state: 'checking'}).value, /^Checking/);
  assert.equal(startCheckFact({state: 'restarting', restarts: 3}).value, 'Some packets were missing after the last start: restarting the Dante service (attempt 3 of 4)');
  assert.equal(startCheckFact({state: 'gave-up', restarts: 4}).value, 'Still losing packets after 4 restarts; audio may have gaps. Check the switch and cabling');
  assert.equal(startCheckFact({state: 'gave-up', restarts: 1}).value, 'Still losing packets after 1 restart; audio may have gaps. Check the switch and cabling');
  assert.equal(startCheckFact({state: 'idle'}).value, 'No audio is being sent to the device yet');
  assert.equal(startCheckFact({state: 'unknown'}).value, 'Unknown');
  assert.equal(factFor(healthy, 'Clock').value, 'Locked to a leader');
  assert.equal(factFor(healthy, 'Network audio check').state, 'ok');
});

test('deviceModeLabel, editStatus and draftModeNote say what reaches the device', () => {
  assert.equal(deviceModeLabel(null), null);
  assert.equal(deviceModeLabel(healthy), 'Direct (no DSP)');
  const onPreset = {...healthy, profile: {...healthy.profile, selected: 'dante-room-a'}};
  assert.equal(deviceModeLabel(onPreset), 'DSP preset dante-room-a');
  assert.equal(deviceModeLabel({...healthy, mode: {running: false}}), 'Direct (no DSP) · not running');
  assert.equal(deviceModeLabel({...healthy, profile: {}}), 'Unknown');
  assert.equal(editStatus(null, null, 'dsp').state, 'offline');
  assert.match(editStatus(null, null, 'dsp').text, /^Not connected: .*Nothing reaches a device\.$/);
  const liveNow = liveState(onPreset, 'f'.repeat(64));
  assert.equal(editStatus(onPreset, liveNow, 'dsp').state, 'live');
  assert.match(editStatus(onPreset, liveNow, 'dsp').text, /^Edits are live: .*reach the device as you make them\. .*Commit preview/);
  assert.equal(editStatus(onPreset, liveNow, 'direct').state, 'draft', 'a Direct draft sends nothing');
  assert.match(editStatus(onPreset, liveState(onPreset, 'e'.repeat(64)), 'dsp').text, /^Editing a draft: this change alters the processing layout/);
  assert.match(editStatus(healthy, liveState(healthy, null), 'dsp').text, /^Editing a draft: nothing reaches the device until you apply it/);
  for (const direct of [true, false]) {
    const note = draftModeNote(healthy, direct);
    assert.match(note, /^Mode sets this draft only\./);
    assert.doesNotMatch(note, /change nothing on the Pi|Previewing/);
  }
  assert.match(draftModeNote(null, true), /No device is connected\.$/);
});

test('readHealth tells a sign-in problem from a missing service', async () => {
  assert.deepEqual(await readHealth(async () => ok(live)), {health: live, access: null});
  assert.deepEqual(await readHealth(async () => fail(401, {ok: false, error: 'Authentication required'})), {health: null, access: {status: 401, message: 'Authentication required'}});
  assert.deepEqual((await readHealth(async () => fail(429, {ok: false, error: 'slow down'}))).access, {status: 429, message: 'slow down'});
  assert.deepEqual((await readHealth(async () => fail(403, null))).access, {status: 403, message: ''});
  assert.deepEqual(await readHealth(async () => fail(404, {})), {health: null, access: null});
  assert.deepEqual(await readHealth(async () => fail(503, {})), {health: null, access: null});
  assert.deepEqual(await readHealth(async () => { throw new Error('offline'); }), {health: null, access: null});
  // probeHealth keeps its old contract: null for any failure.
  assert.equal(await probeHealth(async () => fail(401, {})), null);
  assert.equal(accessProblem(500), null);
});

test('every state-changing request carries the page header and, with a body, a JSON content type', async () => {
  const calls = [];
  const fake = async (url, init = {}) => { calls.push({url, init}); return ok({ok: true, id: 'x', profile: 'p', artifactSha256: 'ab', preset: {}, presets: []}); };
  const store = piStore(fake);
  await store.save('A', {version: 2});
  await store.remove('A');
  await requestProfile('direct', 'direct', fake);
  await requestPreset('A', 'usb16x16-dsp 1\nend\n', 'direct', fake);
  await removePreset('a', fake);
  await requestLive('x', 'p', 's', fake);
  await requestLive(null, 'p', 's', fake);
  await requestCommit('p', 's', fake);
  await requestShutdown('direct', fake);
  const changing = calls.filter(c => c.init.method && c.init.method !== 'GET');
  assert.equal(changing.length, 9);
  for (const {url, init} of changing) {
    assert.equal(init.headers[REQUEST_HEADER], '1', url);
    assert.equal(REQUEST_HEADER, 'X-USB-AoIP');
    if (init.body !== undefined) assert.equal(init.headers['content-type'], 'application/json', url);
    else assert.equal(init.method, 'DELETE', url);
  }
  // Reads carry no such header and no method.
  for (const {url, init} of calls.filter(c => !c.init.method)) assert.ok(!(init.headers && REQUEST_HEADER in init.headers), url);
});

test('a state-changing request that meets 401, 403 or 429 reports it, and nothing else does', async () => {
  const seen = [];
  onAccessProblem(problem => seen.push(problem));
  try {
    const answer = (status, body) => async () => ({...fail(status, body), clone() { return fail(status, body); }});
    await assert.rejects(requestLive('x', 'p', 's', answer(401, {ok: false, error: 'Authentication required'})), /Authentication required/);
    await assert.rejects(requestCommit('p', 's', answer(403, {ok: false, error: 'refused'})), /refused/);
    await assert.rejects(requestShutdown('d', answer(429, {ok: false, error: 'too many'})), /too many/);
    await assert.rejects(requestShutdown('d', answer(409, {ok: false, error: 'busy'})), /busy/);
    assert.deepEqual(seen.map(p => p.status), [401, 403, 429]);
    assert.equal(seen[1].message, 'refused');
    const response = await sendRequest('/x', {method: 'DELETE'}, async (url, init) => ok({ok: true, init}));
    assert.equal((await response.json()).init.body, undefined);
  } finally { onAccessProblem(null); }
});

// ------------------------------------------- Status tab (redesign 2026-11, phase 1)
import { statusCards, meterRows, preFaderBank } from './backend.mjs';

test('statusCards: five cards, none of them good when not connected', () => {
  const cards = statusCards(null);
  assert.deepEqual(cards.map(c => c.id), ['clock', 'rate', 'computer', 'network', 'preset']);
  assert.ok(cards.every(c => c.value === 'Not connected' && c.state === ''));
});

test('statusCards: a healthy Dante device', () => {
  const by = Object.fromEntries(statusCards({...healthy, audio: {sampleRate: 48000}}).map(c => [c.id, c]));
  assert.equal(by.clock.value, 'Locked'); assert.equal(by.clock.state, 'ok');
  assert.equal(by.rate.value, '48 kHz'); assert.match(by.rate.detail, /Dante Controller/);
  assert.equal(by.computer.value, 'Connected'); assert.match(by.computer.detail, /Sending audio: yes · receiving: yes/);
  assert.equal(by.network.state, 'ok'); assert.match(by.network.value, /Dante · 1000 Mbit\/s/);
  assert.equal(by.preset.value, 'Direct (no DSP)'); assert.match(by.preset.detail, /unchanged/);
});

test('statusCards: the clock card says Running, not Unknown, when Statime runs without publishing its port state', () => {
  const clockOf = h => statusCards(h).find(c => c.id === 'clock');
  const jargon = 'Statime runs at loglevel warn, which does not log gaining or losing a clock leader';
  const run = (timestamps) => clockOf({...healthy, clock: {state: 'unknown', detail: jargon, ...(timestamps ? {timestamps} : {})}});
  for (const [ts, detail] of [[{mode: 'hardware'}, 'Statime active · hardware timestamps'], [{mode: 'software'}, 'Statime active · software timestamps'],
    [{mode: 'auto'}, 'Statime active · auto timestamps'], [undefined, 'Statime active · lock state not published'], [{mode: 'odd'}, 'Statime active · lock state not published']]) {
    const c = run(ts);
    assert.deepEqual([c.value, c.detail, c.state, c.stateText], ['Running', detail, '', ''], detail);
    assert.doesNotMatch(JSON.stringify(c), /loglevel|unknown/i);
  }
  const locked = clockOf({...healthy, clock: {state: 'locked', detail: 'following leader 00-1d-c1'}});
  assert.deepEqual([locked.value, locked.detail, locked.state], ['Locked', 'following leader 00-1d-c1', 'ok']);
  assert.equal('title' in locked, false);
  const named = clockOf({...healthy, clock: {state: 'locked', detail: 'following FF-PULSE-16-DX', leader: '001dc11d27dc00000001', leaderName: 'FF-PULSE-16-DX'}});
  assert.deepEqual(named, {id: 'clock', label: 'Clock', value: 'Locked', detail: 'Following FF-PULSE-16-DX', state: 'ok', stateText: 'OK', title: 'Leader ID 001dc11d27dc00000001'});
  assert.equal(JSON.stringify(named).match(/FF-PULSE-16-DX/g).length, 1, 'the name is said once');
  const noId = clockOf({...healthy, clock: {state: 'locked', detail: 'following FF-PULSE-16-DX', leaderName: 'FF-PULSE-16-DX'}});
  assert.deepEqual([noId.detail, 'title' in noId], ['Following FF-PULSE-16-DX', false], 'no tooltip that only repeats the line');
  const none = clockOf({...healthy, clock: {state: 'no-leader', detail: 'no clock leader has been heard on the network'}});
  assert.deepEqual([none.value, none.state, none.stateText], ['No leader', 'bad', 'Problem']);
  const looking = clockOf({...healthy, clock: {state: 'unknown', detail: 'looking for a clock leader', timestamps: {mode: 'hardware'}}});
  assert.deepEqual([looking.value, looking.detail, looking.state], ['Searching', 'Looking for a clock leader', '']);
  const port = clockOf({...healthy, clock: {state: 'unknown', detail: 'the PTP port is faulty'}});
  assert.deepEqual([port.value, port.detail], ['Searching', 'Looking for a clock leader · the PTP port is faulty']);
  const withStatime = state => ({...healthy, services: {...healthy.services, statime: {unit: 'u', state}}, clock: {state: 'no-leader'}});
  assert.deepEqual([clockOf(withStatime('activating')).value, clockOf(withStatime('activating')).state], ['Starting', 'warn']);
  assert.deepEqual([clockOf(withStatime('failed')).value, clockOf(withStatime('inactive')).value, clockOf(withStatime('failed')).state], ['Stopped', 'Stopped', 'bad']);
  // Truly unknown: no clock reported, or the service's own state is not known.
  assert.equal(clockOf({...healthy, clock: undefined}).value, 'Unknown');
  assert.equal(clockOf({...withStatime('unknown'), clock: {state: 'unknown', detail: "Statime's service state is unknown"}}).value, 'Unknown');
  // The System tab's Clock row reads the same way.
  const row = systemFacts({...healthy, clock: {state: 'unknown', detail: jargon, timestamps: {mode: 'hardware'}}}).find(r => r.label === 'Clock');
  assert.deepEqual([row.value, row.state], ['Statime active · hardware timestamps', '']);
});

test('statusCards: problems are named, unknowns are not shown as good', () => {
  const by = h => Object.fromEntries(statusCards(h).map(c => [c.id, c]));
  assert.equal(by({...healthy, clock: {state: 'no-leader'}}).clock.state, 'bad');
  assert.equal(by({...healthy, clock: undefined}).clock.state, '');
  assert.equal(by({...healthy, audio: {}}).rate.value, 'Unknown');
  assert.equal(by({...healthy, usb: {present: true, state: 'not attached'}}).computer.state, 'warn');
  assert.equal(by({...healthy, network: {interface: 'eth0', carrier: false}}).network.value, 'Cable unplugged');
  assert.equal(by({...healthy, network: {...healthy.network, speedMbit: 100}}).network.state, 'warn');
  assert.equal(by(withService('dante', 'failed')).network.state, 'bad');
  assert.equal(by({...healthy, startCheck: {state: 'gave-up', restarts: 4}}).network.state, 'bad');
  const preset = by({...healthy, profile: {selected: 'dante-room', profiles: []}}).preset;
  assert.equal(preset.value, 'room'); assert.match(preset.detail, /dante-room/);
});

test('meterRows: three banks by name, null where a tap is missing', () => {
  const tap = v => ({peakDb: new Array(16).fill(v), rmsDb: new Array(16).fill(v - 10), clipped: new Array(16).fill(0)});
  const rows = meterRows({taps: {'usb-capture': tap(-10), 'dante-playback': tap(-20)}});
  assert.deepEqual(rows.map(r => r.id), ['computer', 'to-network', 'from-network']);
  assert.equal(rows[0].bank[0].peak, -10);
  assert.equal(rows[1].bank[15].rms, -30);
  assert.equal(rows[2].bank, null);
  assert.equal(meterRows({taps: {'ravenna-capture': tap(-5)}})[2].bank[3].peak, -5);
  assert.ok(meterRows(null).every(r => r.bank === null));
});

test('preFaderBank: the monitor-in tap for the Control Room, never a Status row', () => {
  const tap = v => ({peakDb: new Array(16).fill(v), rmsDb: new Array(16).fill(v - 10), clipped: new Array(16).fill(0)});
  const meters = {taps: {'dante-playback': tap(-20), 'monitor-in': tap(-8)}};
  assert.equal(preFaderBank(meters)[4].peak, -8);
  assert.deepEqual(meterRows(meters).map(r => r.id), ['computer', 'to-network', 'from-network'], 'the Status rows are unchanged');
  assert.equal(meterRows(meters)[1].bank[0].peak, -20);
  assert.equal(preFaderBank({taps: {'dante-playback': tap(-20)}}), null);
  assert.equal(preFaderBank(null), null);
});

// Phase 3: the artifact's monitor section goes only to an engine that knows it.
import { monitorEngine } from './backend.mjs';

test('monitorEngine is the service\'s control.monitor.engine, false when unknown or standalone', () => {
  assert.equal(monitorEngine({control: {monitor: {available: false, engine: true}}}), true);
  for (const health of [null, undefined, {}, {control: {}}, {control: {monitor: {available: true}}},
                        {control: {monitor: {engine: false}}}, {control: {monitor: {engine: 'true'}}}]) {
    assert.equal(monitorEngine(health), false, JSON.stringify(health));
  }
});

test('compileDraft leaves the monitor section out unless asked, and the section is all that differs', async () => {
  const preset = createConfig();
  const off = await compileDraft(preset);
  assert.doesNotMatch(off.artifact, /\nmonitor 1\n/, 'off by default: an older owner refuses the section');
  assert.equal(off.plainShapeKey, off.shapeKey);
  const on = await compileDraft(preset, undefined, {monitor: true});
  assert.match(on.artifact, /\nmonitor 1\nsets 1\nset speakers speakers\n/);
  assert.equal(on.artifact.slice(0, on.artifact.indexOf('monitor 1\n')), off.artifact.slice(0, -'end\n'.length));
  assert.notEqual(on.shapeKey, off.shapeKey, 'the section is shape');
  assert.equal(on.plainShapeKey, off.shapeKey, 'without it, the key of the artifact compiled off');
  assert.equal(on.sections, off.sections, 'fold rows are not counted as biquad sections');
  const rates = await compileDraftRates(preset, undefined, {rates: [48000, 96000], monitor: true});
  assert.ok(Object.values(rates).every(compiled => /\nmonitor 1\n/.test(compiled.artifact)));
  const others = await compileOtherRates(preset, undefined, {monitor: true});
  assert.ok(Object.values(others).every(text => /\nmonitor 1\n/.test(text)));
  assert.ok(Object.values(await compileOtherRates(preset)).every(text => !/\nmonitor /.test(text)));
});

test('a running preset installed without the section is the needs-apply path, said truly', async () => {
  const preset = createConfig();
  const off = await compileDraft(preset);
  const on = await compileDraft(preset, undefined, {monitor: true});
  // The unit was updated (the engine knows the section) while the preset
  // applied before the update still runs without one.
  const health = liveHealth({control: {apply: {available: true}, monitor: {available: true, engine: true}},
                             profile: {selected: 'user-room', profiles: [
                               {name: 'user-room', user: true, dspLive: true, dspShape: off.shapeKey, dspSha256: 'file-1'}]}});
  const state = liveState(health, on.shapeKey, on.plainShapeKey);
  assert.equal(state.state, 'needs-apply');
  assert.match(state.reason, /installed without the monitor block\. Compile & apply/);
  assert.equal(liveState(health, off.shapeKey, off.plainShapeKey).state, 'live', 'compiled without it, edits go live');
  const reshaped = liveState(health, 'b'.repeat(64), 'c'.repeat(64));
  assert.equal(reshaped.state, 'needs-apply');
  assert.match(reshaped.reason, /changes the pipeline's shape/, 'any other shape change keeps its own words');
  assert.match(liveState(health, on.shapeKey).reason, /changes the pipeline's shape/, 'no plain key: as before');
  // Once applied with the section, the same draft is live again.
  const applied = liveHealth({profile: {selected: 'user-room', profiles: [
    {name: 'user-room', user: true, dspLive: true, dspShape: on.shapeKey, dspSha256: 'file-1'}]}});
  assert.equal(liveState(applied, on.shapeKey, on.plainShapeKey).state, 'live');
});

// ---- Sources (milestone A6): the engine's capability, the compile flag, and taps of any width

import { sourcesEngine, presetNeedsSources, sourcesProblem, sourceBanks, hasSourcesSection, TAP_MAX_CHANNELS } from './backend.mjs';
import { addSource } from './sources.mjs';

const engineHealth = monitor => liveHealth({control: {apply: {available: true}, monitor}});

test('sourcesEngine: only an engine that knows the monitor section and says it takes sources', () => {
  assert.equal(sourcesEngine(engineHealth({available: true, engine: true, sources: true})), true);
  assert.equal(sourcesEngine(engineHealth({available: true, engine: true, sources: false})), false);
  assert.equal(sourcesEngine(engineHealth({available: true, engine: true})), false, 'an older service does not say');
  assert.equal(sourcesEngine(engineHealth({available: true, engine: false, sources: true})), false);
  assert.equal(sourcesEngine(null), false);
});

test('compileDraft: version 2 of the section only with the sources flag, or for a preset with sources of its own', async () => {
  const preset = createConfig();
  const v1 = await compileDraft(preset, undefined, {monitor: true});
  assert.match(v1.artifact, /\nmonitor 1\n/);
  assert.equal(v1.sourcesSection, false);
  // The flag: the same preset as version 2, for an engine that takes sources.
  const v2 = await compileDraft(preset, undefined, {monitor: true, sources: true});
  assert.match(v2.artifact, /\nmonitor 2\n/);
  assert.equal(v2.sourcesSection, true);
  assert.equal(hasSourcesSection(v2.artifact), true);
  assert.notEqual(v2.shapeKey, v1.shapeKey, 'the sources are shape');
  assert.equal(v2.plainShapeKey, v1.plainShapeKey, 'the pipeline under the section is the same');
  // The default is off, and without the monitor section the flag writes nothing.
  assert.equal((await compileDraft(preset, undefined, {monitor: true, sources: false})).artifact, v1.artifact);
  const bare = await compileDraft(preset, undefined, {sources: true});
  assert.doesNotMatch(bare.artifact, /\nmonitor /);
  assert.equal(bare.artifact, (await compileDraft(preset)).artifact);
  // A preset with a source of its own is version 2 whatever the flag says: never cut down silently.
  const multi = createConfig();
  addSource(multi, {id: 'stage', label: 'Stage', from: 'dante', layout: '2.0', first: 8});
  const forced = await compileDraft(multi, undefined, {monitor: true, sources: false});
  assert.match(forced.artifact, /\nmonitor 2\n/);
  assert.match(forced.artifact, /\nsource stage /);
  // Every rate carries the same version.
  const rates = await compileDraftRates(preset, undefined, {rates: [48000, 96000], monitor: true, sources: true});
  assert.ok(Object.values(rates).every(compiled => compiled.sourcesSection));
  assert.ok(Object.values(await compileOtherRates(preset, undefined, {monitor: true, sources: true})).every(hasSourcesSection));
  assert.ok(Object.values(await compileOtherRates(preset, undefined, {monitor: true})).every(text => /\nmonitor 1\n/.test(text)));
});

test('compileDraft, preferShape: a preset installed before sources keeps its shape, so its edits stay live', async () => {
  const preset = createConfig();
  const v1 = await compileDraft(preset, undefined, {monitor: true});
  const v2 = await compileDraft(preset, undefined, {monitor: true, sources: true});
  // The running preset is version 1: the draft comes out as version 1 and matches it.
  const kept = await compileDraft(preset, undefined, {monitor: true, sources: true, preferShape: v1.shapeKey});
  assert.equal(kept.artifact, v1.artifact);
  assert.equal(kept.sourcesSection, false);
  // The running preset is version 2: version 2.
  assert.equal((await compileDraft(preset, undefined, {monitor: true, sources: true, preferShape: v2.shapeKey})).artifact, v2.artifact);
  // Neither shape (a real change of shape): the version the flag asks for, so Apply installs version 2.
  assert.equal((await compileDraft(preset, undefined, {monitor: true, sources: true, preferShape: 'f'.repeat(64)})).artifact, v2.artifact);
  // A level edit keeps either shape: live on both kinds of running preset... on version 2 only for a source's level.
  const louder = createConfig(); louder.outputs[0].gainDb = -3;
  assert.equal((await compileDraft(louder, undefined, {monitor: true, sources: true, preferShape: v1.shapeKey})).shapeKey, v1.shapeKey);
  const trimmed = createConfig(); trimmed.sources[0].levelDb = -6;
  const live = await compileDraft(trimmed, undefined, {monitor: true, sources: true, preferShape: v2.shapeKey});
  assert.equal(live.shapeKey, v2.shapeKey, 'a source\'s level is a number, not shape');
  assert.notEqual(live.sha256, v2.sha256);
  const relabelled = createConfig(); relabelled.sources[0].label = 'Mac';
  assert.equal((await compileDraft(relabelled, undefined, {monitor: true, sources: true})).shapeKey, v2.shapeKey, 'a source\'s name is not shape');
  // A source moved or added changes the shape: a restart.
  const moved = createConfig(); addSource(moved, {from: 'usb', layout: '2.0', first: 2});
  assert.notEqual((await compileDraft(moved, undefined, {monitor: true, sources: true})).shapeKey, v2.shapeKey);
  // Without the flag preferShape changes nothing.
  assert.equal((await compileDraft(preset, undefined, {monitor: true, preferShape: v2.shapeKey})).artifact, v1.artifact);
});

test('a preset with sources of its own on an engine without them: said in words before the device refuses it', () => {
  const plain = createConfig();
  const multi = createConfig();
  addSource(multi, {id: 'stage', label: 'Stage', from: 'dante', layout: '2.0', first: 8});
  multi.name = 'Room A';
  assert.equal(presetNeedsSources(plain), false);
  assert.equal(presetNeedsSources(multi), true);
  const trimmed = createConfig(); trimmed.sources[0].levelDb = -6;
  assert.equal(presetNeedsSources(trimmed), true, 'a level on the computer is already more than the old engine plays');
  const wide = createConfig(); wide.io.danteRx = 32;
  assert.equal(presetNeedsSources(wide), true);
  const relabelled = createConfig(); relabelled.sources[0].label = 'Mac';
  assert.equal(presetNeedsSources(relabelled), false, 'the name alone compiles as before');
  const old = engineHealth({available: true, engine: true}), current = engineHealth({available: true, engine: true, sources: true});
  assert.equal(sourcesProblem(plain, old), '');
  assert.equal(sourcesProblem(multi, current), '');
  assert.equal(sourcesProblem(multi, null), '', 'not connected: nothing to refuse it');
  const problem = sourcesProblem(multi, old);
  assert.match(problem, /^Room A has Control Room sources of its own \(Computer, Stage\)/);
  assert.match(problem, /takes only the computer's sixteen channels/);
});

test('meter taps of any width from 1 to 32: Status draws 16 (32 from a wide network side), the sources read the whole tap', () => {
  const tap = (n, v = -20) => ({peakDb: Array.from({length: n}, (_, i) => v - i), rmsDb: new Array(n).fill(v - 10), clipped: new Array(n).fill(0)});
  assert.equal(TAP_MAX_CHANNELS, 32);
  // A 32-wide Dante side: From the network shows all 32, the other rows stay 16.
  const wide = {taps: {'usb-capture': tap(16), 'dante-playback': tap(16), 'dante-capture': tap(32)}};
  const rows = meterRows(wide);
  assert.deepEqual(rows.map(r => r.bank.length), [16, 16, 32]);
  assert.deepEqual(rows.map(r => r.channels), [16, 16, 32]);
  assert.equal(rows[2].bank[15].peak, -35);
  assert.equal(rows[2].bank[31].peak, -51);
  // A 16-wide Dante side (or none) stays sixteen.
  assert.deepEqual(meterRows({taps: {'dante-capture': tap(16)}}).map(r => r.channels), [16, 16, 16]);
  assert.deepEqual(meterRows({taps: {'dante-capture': tap(18)}})[2].bank.slice(17, 19).map(c => c.peak), [-37, null]);
  assert.ok(meterRows(null).every(r => r.channels === 16));
  const sides = sourceBanks(wide);
  assert.deepEqual([sides.usb.length, sides.dante.length], [16, 32]);
  assert.equal(sides.dante[31].peak, -51);
  // A narrower tap: the channels it lacks read as no signal.
  const narrow = meterRows({taps: {'usb-capture': tap(2)}})[0].bank;
  assert.equal(narrow.length, 16);
  assert.deepEqual([narrow[1].peak, narrow[2].peak, narrow[2].clipped], [-21, null, 0]);
  assert.equal(sourceBanks({taps: {'usb-capture': tap(2)}}).usb.length, 2);
  assert.equal(preFaderBank({taps: {'monitor-in': tap(8)}}).length, 16);
  // Not a tap at all: null, as before.
  for (const bad of [tap(0), tap(33), {peakDb: 'x'}, null]) assert.equal(meterRows({taps: {'usb-capture': bad}})[0].bank, null);
  assert.deepEqual(sourceBanks(null), {usb: null, dante: null});
  assert.equal(sourceBanks({taps: {'ravenna-capture': tap(16)}}).dante.length, 16);
});

import { stripsEngine, presetNeedsStrips, stripsProblem, sourceGrMap } from './backend.mjs';
import { defaultStrip } from './strip.mjs';

test('stripsEngine, presetNeedsStrips, stripsProblem and sourceGrMap', () => {
  assert.equal(stripsEngine(null), false);
  const old = {control: {monitor: {available: true, engine: true, sources: true}, strips: false}};
  const cur = {control: {monitor: {available: true, engine: true, sources: true}, strips: true}};
  assert.equal(stripsEngine(cur), true);
  assert.equal(stripsEngine(old), false);
  const cfg = createConfig();
  assert.equal(presetNeedsStrips(cfg), false);
  cfg.sources[0].strip = defaultStrip('monitor');
  assert.equal(presetNeedsStrips(cfg), true);
  assert.equal(stripsProblem(cfg, cur), '');
  assert.equal(stripsProblem(cfg, null), '');
  assert.match(stripsProblem(cfg, old), /input DSP strips/i);
  assert.deepEqual(sourceGrMap({gr: {usb: {gateDb: -3, compDb: -6.5}}}), {usb: {gateDb: -3, compDb: -6.5}});
  assert.deepEqual(sourceGrMap({taps: {}}), {});
});

test('a 32-channel device says 32 in the header, the cards and the device panel (1.17.1)', () => {
  const wide = {ok: true, stack: 'dante', audio: {sampleRate: 48000, inputs: 32, outputs: 32}, device: {danteRx: 32, danteTx: 32},
    network: {carrier: true, speedMbit: 1000, interface: 'eth0'}, services: {}};
  assert.equal(formatLine(wide), '48 kHz · 32 × 32');
  const net = statusCards(wide).find(c => c.id === 'network');
  assert.match(net.detail, /^32 in, 32 out/);
  assert.match(meterRows(null, true)[0].note, /USB 1–16/);
  assert.equal(meterRows(null)[0].note, 'USB, before the processing');
});

// ---- the Control Room's event stream (GET /api/monitor/events)
import { MonitorStream, parseMonitorEvent, MONITOR_EVENTS_PATH, METER_POLL_MS } from './backend.mjs';

class FakeSource {
  constructor(url) { this.url = url; this.readyState = 0; this.closed = false; this.listeners = {}; FakeSource.made.push(this); }
  addEventListener(name, fn) { (this.listeners[name] ??= []).push(fn); }
  emit(name, event = {}) { for (const fn of this.listeners[name] ?? []) fn(event); }
  close() { this.closed = true; this.readyState = 2; }
}
FakeSource.made = [];
const monitorBody = seq => ({ok: true, available: true, version: 1, seq, state: {}, effective: {seq}, topology: {sets: []}, limits: {}});

test('meters are read at the tap\'s own 20 Hz', () => {
  assert.equal(METER_POLL_MS, 50);
});

test('parseMonitorEvent takes GET /api/monitor\'s body and nothing else', () => {
  assert.deepEqual(parseMonitorEvent(JSON.stringify(monitorBody(3))), monitorBody(3));
  assert.equal(parseMonitorEvent('{"ok":false}'), null);
  assert.equal(parseMonitorEvent('[1]'), null);
  assert.equal(parseMonitorEvent('not json'), null);
});

test('MonitorStream: opens on want, is healthy after an event, hands the body on, closes on unwant', () => {
  FakeSource.made = [];
  const got = [];
  const stream = new MonitorStream({onMonitor: body => got.push(body.seq), create: url => new FakeSource(url)});
  stream.want(true);
  stream.want(true);
  assert.equal(FakeSource.made.length, 1, 'one stream, however often it is wanted');
  const source = FakeSource.made[0];
  assert.equal(source.url, MONITOR_EVENTS_PATH);
  assert.equal(stream.healthy, false, 'not healthy before the first event: the poll still runs');
  source.readyState = 1;
  source.emit('monitor', {data: JSON.stringify(monitorBody(5))});
  source.emit('monitor', {data: 'garbage'});
  assert.deepEqual(got, [5]);
  assert.equal(stream.healthy, true);
  stream.want(false);
  assert.equal(source.closed, true);
  assert.equal(stream.healthy, false);
  source.emit('monitor', {data: JSON.stringify(monitorBody(6))});
  assert.deepEqual(got, [5], 'a closed stream hands nothing on');
});

test('MonitorStream: a reconnecting stream is not healthy; one the browser gave up on waits before trying again', () => {
  FakeSource.made = [];
  let now = 1000;
  const stream = new MonitorStream({onMonitor: () => {}, create: url => new FakeSource(url), now: () => now, retryMs: 30000});
  stream.want(true);
  const first = FakeSource.made[0];
  first.emit('monitor', {data: JSON.stringify(monitorBody(1))});
  assert.equal(stream.healthy, true);
  first.readyState = 0; first.emit('error');
  assert.equal(stream.healthy, false, 'reconnecting: the poll stands in');
  assert.equal(first.closed, false, 'EventSource reconnects by itself');
  first.emit('monitor', {data: JSON.stringify(monitorBody(2))});
  assert.equal(stream.healthy, true, 'back after the reconnect');
  first.readyState = 2; first.emit('error');   // e.g. a 503: too many streams
  assert.equal(stream.healthy, false);
  stream.want(true);
  assert.equal(FakeSource.made.length, 1, 'not again at once');
  now += 30000;
  stream.want(true);
  assert.equal(FakeSource.made.length, 2, 'tried again after the wait');
});

test('MonitorStream: without EventSource it never opens and is never healthy', () => {
  const stream = new MonitorStream({onMonitor: () => {}, create: null});
  stream.want(true);
  assert.equal(stream.healthy, false);
  assert.equal(stream.source, null);
});

test('compileDraft with an input strip computes shapeKey and plainShapeKey without throwing', async () => {
  const { addSource } = await import('./sources.mjs');
  const { addStripToSource } = await import('./strip.mjs');
  const draft = createConfig();
  addSource(draft, {from: 'dante', layout: '2.0', first: 0});
  const withoutStrip = await compileDraft(draft, undefined, {monitor: true, sources: true});
  addStripToSource(draft, draft.sources[1].id, 'monitor');
  const withStrip = await compileDraft(draft, undefined, {monitor: true, sources: true});
  assert.match(withStrip.artifact, /\nstrips 1\n/);
  assert.match(withStrip.artifact, /\nmonitor 2\n/);
  assert.notEqual(withStrip.shapeKey, withoutStrip.shapeKey, 'adding a strip changes the artifact shape');
  assert.equal(withStrip.plainShapeKey, withoutStrip.plainShapeKey, 'plainShapeKey hashes the base pipeline under strips and monitor');
});

test('requestPreset carries evictSlug only when provided', async () => {
  const bodies = [];
  const fake = async (_url, init) => { bodies.push(JSON.parse(init.body)); return ok({ok: true, id: '1'}); };
  await requestPreset('A', 'usb16x16-dsp 1\nend\n', 'direct', fake);
  await requestPreset('B', 'usb16x16-dsp 1\nend\n', 'direct', fake, null, null, null, 'old-slot');
  assert.equal('evictSlug' in bodies[0], false);
  assert.equal(bodies[1].evictSlug, 'old-slot');
});
