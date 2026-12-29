// Client half of the Pi control service (work/web-control/usb16x16-web).
//
// The page runs unchanged with no backend: every probe failure leaves the UI in
// its prototype state rather than showing a blank or an invented value. When the
// service answers, live facts replace the "Not connected" placeholders and
// presets move from browser storage to the Pi.
//
// Formatting is pure and exported so it can be tested without a browser.

export const HEALTH_PATH = '/api/health';
export const POLL_MS = 2000;
// The bridge's meter tap (2026-09-11): one window every 50 ms on the Pi, read
// at up to 20 Hz (the tap's own rate) while a page with meters is visible.
// Absent or stale, the page draws its synthetic display activity, labelled as such.
export const METERS_PATH = '/api/meters';
export const METER_POLL_MS = 50;

import { actionNote, isActionReceipt } from './actions.mjs';
import { isDefaultUsbOnlySources, USB_RETURN_CHANNELS, DANTE_TX_CHANNELS } from './sources.mjs';

const isObject = value => value !== null && typeof value === 'object' && !Array.isArray(value);

// ------------------------------------------------------------- vocabulary
//
// The Pi runs one of two network stacks and the service says which
// (health.stack). Every word on the page that names the stack comes from
// here, so a Dante Pi never reads "AES67" or "bridge". With no backend the
// page speaks as it always did.
const TERMS = {
  aes67: {
    stack: 'aes67',
    network: 'AES67',
    service: 'AES67 service',
    engine: 'bridge',
    directButton: 'Direct bridge',
    directHeading: 'Direct bridge',
    transport: 'USB ↔ AoIP bridge',
    flowDetail: 'Existing duplex bridge · DSP bypassed',
    presetPrefix: 'user-',
    outage: 'audio stops for about a minute',
    loader: 'the bridge\'s own loader',
    presetNoun: 'user preset',
    logs: [['all', 'AES67 + USB'], ['stack', 'AES67'], ['usb', 'USB']],
    sourceLabel: 'AoIP / AES67',
    routing: 'Network stream subscriptions and device settings require the future backend. Native Dante control is outside this UI; the current transport uses AES67 interoperability.',
    notPreviewable: name => `${name} is live; live edits apply only to a user preset, never to an accepted profile.`,
    acceptedSummary: count => `Accepted profiles · ${count} measured points of record, no user DSP`,
    aoipSource: true,
  },
  dante: {
    stack: 'dante',
    network: 'Dante',
    service: 'Dante service',
    engine: 'Dante endpoint',
    directButton: 'Direct',
    directHeading: 'Direct',
    transport: 'USB ↔ Dante endpoint',
    flowDetail: 'Dante endpoint · DSP bypassed',
    presetPrefix: 'dante-',
    outage: 'audio stops for a few seconds, and some return channels can take about 20 seconds to come back',
    loader: 'the endpoint\'s own loader',
    presetNoun: 'preset',
    logs: [['all', 'Dante + USB'], ['stack', 'Dante'], ['usb', 'USB']],
    sourceLabel: 'AoIP / Dante',
    routing: 'The Pi is a Dante endpoint: subscriptions and device settings are made in Dante Controller, where it appears as its own device. This page sets what the endpoint does to the audio, not where it goes.',
    notPreviewable: name => `${name} is live; live edits need one of your presets running. Compile & apply this draft first.`,
    acceptedSummary: () => 'Without DSP',
    aoipSource: false,
  },
};

/** The vocabulary for the stack this Pi runs; AES67's when there is no Pi. */
export function stackTerms(health) {
  return TERMS[health?.stack] || TERMS.aes67;
}

/** Read a health snapshot, or null when no backend is reachable. */
export async function probeHealth(fetchImpl = globalThis.fetch, signal) {
  return (await readHealth(fetchImpl, signal)).health;
}

// HTTP statuses that mean "the service is there, but this browser may not
// talk to it right now": a lost or wrong sign-in, a refusal, or the sign-in
// limiter. None of them means the device is gone, so the page keeps its
// connected state and its preset store when it sees one.
const ACCESS_STATUSES = new Set([401, 403, 429]);

/** An access problem from a response status and its JSON body, or null. */
export function accessProblem(status, body = null) {
  if (!ACCESS_STATUSES.has(status)) return null;
  const message = isObject(body) && typeof body.error === 'string' ? body.error : '';
  return {status, message};
}

/**
 * Read a health snapshot and say why there is none. `health` is the snapshot
 * or null; `access` is an access problem (401, 403, 429) or null. A network
 * failure or any other status is "no backend" (both null).
 */
export async function readHealth(fetchImpl = globalThis.fetch, signal) {
  try {
    const response = await fetchImpl(HEALTH_PATH, { signal, headers: { accept: 'application/json' } });
    if (!response.ok) {
      const body = ACCESS_STATUSES.has(response.status) ? await response.json().catch(() => null) : null;
      return {health: null, access: accessProblem(response.status, body)};
    }
    const body = await response.json();
    return {health: isObject(body) && body.ok === true ? body : null, access: null};
  } catch { return {health: null, access: null}; }
}

// Every request that changes something on the device carries this header
// (and a JSON content type when it has a body): the service refuses a
// state-changing request without it, which a page on another site cannot add.
export const REQUEST_HEADER = 'X-USB-AoIP';
let accessListener = null;
/** Called with an access problem whenever a state-changing request meets one. */
export function onAccessProblem(listener) { accessListener = typeof listener === 'function' ? listener : null; }

/** The one place the page sends a POST, PUT or DELETE. */
export async function sendRequest(url, {method = 'POST', body} = {}, fetchImpl = globalThis.fetch) {
  const headers = {accept: 'application/json', [REQUEST_HEADER]: '1'};
  const init = {method, headers};
  if (body !== undefined) {
    headers['content-type'] = 'application/json';
    init.body = JSON.stringify(body);
  }
  const response = await fetchImpl(url, init);
  if (!response.ok && ACCESS_STATUSES.has(response.status) && accessListener) {
    const peek = typeof response.clone === 'function' ? await response.clone().json().catch(() => null) : null;
    const problem = accessProblem(response.status, peek);
    if (problem) accessListener(problem);
  }
  return response;
}

/** The bridge's latest meter window, or null when no tap is available. */
export async function fetchMeters(fetchImpl = globalThis.fetch, signal) {
  try {
    const response = await fetchImpl(METERS_PATH, { signal, headers: { accept: 'application/json' } });
    if (!response.ok) return null;
    const body = await response.json();
    return isObject(body) && body.ok === true && body.available === true ? body : null;
  } catch { return null; }
}

/**
 * The two banks the Outputs page draws, from the four stage taps: inputs are
 * what the host sends over USB, before the DSP stage; outputs are what leaves
 * on the network (AES67 or Dante), after it. Null unless both stages are
 * present with 16 channels.
 */
export function meterLevels(meters) {
  const taps = meters?.taps;
  const inputs = taps?.['usb-capture'], outputs = taps?.['ravenna-playback'] ?? taps?.['dante-playback'];
  const bank = tap => Array.isArray(tap?.peakDb) && tap.peakDb.length === 16
    ? tap.peakDb.map((peak, i) => ({peak, rms: tap.rmsDb?.[i] ?? null, clipped: tap.clipped?.[i] ?? 0}))
    : null;
  const ins = bank(inputs), outs = bank(outputs);
  if (!ins || !outs) return null;
  return {inputs: ins, outputs: outs, sequence: outputs.sequence ?? null,
          windowMs: meters.windowMs ?? null, ageSeconds: meters.ageSeconds ?? null};
}

export async function fetchLogs(service, lines = 200, fetchImpl = globalThis.fetch) {
  const response = await fetchImpl(`/api/logs?service=${encodeURIComponent(service)}&lines=${Number(lines) || 200}`);
  const body = await response.json().catch(() => null);
  if (!response.ok || !isObject(body) || body.ok !== true) {
    throw new Error(isObject(body) && body.error ? body.error : `Log request failed (${response.status})`);
  }
  return body.text;
}

// ------------------------------------------------------------- formatting

export function formatDuration(seconds) {
  if (!Number.isFinite(seconds) || seconds < 0) return '—';
  const total = Math.floor(seconds);
  const days = Math.floor(total / 86400), hours = Math.floor(total % 86400 / 3600);
  const minutes = Math.floor(total % 3600 / 60);
  if (days) return `${days}d ${hours}h`;
  if (hours) return `${hours}h ${minutes}m`;
  if (minutes) return `${minutes}m ${total % 60}s`;
  return `${total}s`;
}

const serviceWords = {active: 'running', inactive: 'stopped', failed: 'failed', activating: 'starting', deactivating: 'stopping'};
export const serviceLabel = state => serviceWords[state] || state || 'unknown';

/** A sample rate in kHz as people write it: 44.1, 48, 88.2, 96. Null when unknown. */
export function formatRate(rate) {
  if (!Number.isFinite(rate) || rate <= 0) return null;
  return `${Number((rate / 1000).toFixed(1))} kHz`;
}

/** The format line at the top of the page. No rate is shown that the device did not report. */
export function formatLine(health) {
  const channels = `${health?.audio?.inputs ?? 16} × ${health?.audio?.outputs ?? 16}`;
  if (!health) return channels;
  return `${formatRate(health.audio?.sampleRate) ?? 'Rate unknown'} · ${channels}`;
}

/** The device's own name from health, or null when the service does not say. */
export function deviceName(health) {
  const name = health?.device?.name;
  return typeof name === 'string' && name.trim() ? name.trim() : null;
}

// ------------------------------------------------------------- device state
//
// What is wrong with the device right now, most severe first. The header pill
// and the notice area at the top of both tabs are built from the same list,
// so they cannot disagree. A field the service does not send is unknown and
// raises nothing; it is never read as good.

export const START_CHECK_MAX = 4;
const unitState = (health, key) => health?.services?.[key]?.state;

/** The words for an access problem (see accessProblem). */
export function accessNotice(access) {
  if (!access) return null;
  if (access.status === 401) return {id: 'signed-out', severity: 'bad', pill: 'SIGNED OUT',
    text: 'Signed out: reload the page to sign in again. Until then the page cannot read or change the device.'};
  if (access.status === 429) return {id: 'sign-in-limit', severity: 'bad', pill: 'SIGN-IN PAUSED',
    text: 'Too many sign-in attempts: wait a minute, then reload the page.'};
  return {id: 'refused', severity: 'bad', pill: 'REQUEST REFUSED',
    text: `The device refused a request from this page${access.message ? `: ${access.message.replace(/[.\s]*$/, '')}` : ''}. Reload the page and try again.`};
}

/**
 * The current problems, most severe first: [{id, severity: 'bad'|'warn', pill, text}].
 * Empty when connected and nothing is known to be wrong, and when not connected
 * (the pill says that on its own).
 */
export function pageNotices(health, access = null) {
  const notices = [];
  const fromAccess = accessNotice(access);
  if (fromAccess) notices.push(fromAccess);
  if (!health) return notices;
  const dante = health.stack === 'dante';
  const service = stackTerms(health).service;
  const engine = unitState(health, dante ? 'dante' : 'aes67');
  if (engine === 'activating') {
    notices.push({id: 'service-starting', severity: 'warn', pill: 'STARTING',
      text: `The ${service} is starting. Audio returns when it is up, usually within a few seconds.`});
  } else if (engine && engine !== 'active' && engine !== 'unknown') {
    notices.push({id: 'service-down', severity: 'bad', pill: dante ? 'DANTE SERVICE DOWN' : 'AES67 SERVICE DOWN',
      text: `The ${service} is not running. It usually restarts by itself within a few seconds; if it stays down, restart the device or read its log under System & presets.`});
  }
  const statime = dante ? unitState(health, 'statime') : undefined;
  // The clock service's own state explains a missing leader better than the
  // network does: while it is starting or stopped, "no leader" is about it.
  const clockLocal = Boolean(statime) && statime !== 'active' && statime !== 'unknown';
  if (statime === 'activating') {
    notices.push({id: 'clock-service-starting', severity: 'warn', pill: 'CLOCK STARTING',
      text: 'The clock service is starting. Audio flows once it has found the network clock.'});
  } else if (clockLocal) {
    notices.push({id: 'clock-service-down', severity: 'bad', pill: 'CLOCK SERVICE DOWN',
      text: 'The clock service is not running, so audio will not flow. It usually restarts by itself; if it stays down, restart the device.'});
  }
  if (dante && !clockLocal && health.clock?.state === 'no-leader') {
    notices.push({id: 'no-leader', severity: 'bad', pill: 'NO CLOCK LEADER',
      text: 'No clock leader on the network: audio will not flow until another Dante device leads the clock. Check that another Dante device is on and connected to the same network.'});
  }
  const check = dante ? health.startCheck : null;
  if (check?.state === 'gave-up') {
    notices.push({id: 'start-check-gave-up', severity: 'bad', pill: 'LOSING PACKETS',
      text: `Network audio is still losing packets after ${restartCount(check.restarts)}; audio may have gaps. Check the switch and cabling.`});
  } else if (check?.state === 'restarting') {
    notices.push({id: 'start-check-restarting', severity: 'warn', pill: 'RESTARTING',
      text: `Some network audio was missing after the last start, so the device is restarting the Dante service${attempt(check.restarts)}. Audio stops for a few seconds.`});
  }
  const gadget = unitState(health, 'gadget');
  if (gadget && gadget !== 'active' && gadget !== 'unknown') {
    notices.push({id: 'usb-down', severity: 'bad', pill: 'USB SERVICE DOWN',
      text: 'The USB audio service is not running, so the computer cannot use the device. Restart the device; if that does not help, read the log under System & presets.'});
  }
  const rank = {bad: 0, warn: 1};
  return notices.map((notice, order) => ({notice, order}))
    .sort((a, b) => rank[a.notice.severity] - rank[b.notice.severity] || a.order - b.order)
    .map(({notice}) => notice);
}
const attempt = restarts => Number.isInteger(restarts) && restarts > 0 ? ` (attempt ${restarts} of ${START_CHECK_MAX})` : '';
const restartCount = restarts => Number.isInteger(restarts) ? `${restarts} restart${restarts === 1 ? '' : 's'}` : 'several restarts';

/**
 * The header pill: {state: 'offline'|'ok'|'unknown'|'warn', text, title}.
 * The words change with the state; colour only repeats them.
 */
export function pillState(health, access = null) {
  const notices = pageNotices(health, access);
  if (notices.length) {
    const first = notices[0];
    return {state: 'warn', text: first.pill, title: notices.map(n => n.text).join('\n')};
  }
  if (!health) return {state: 'offline', text: 'NOT CONNECTED',
    title: 'No device is answering. This page is a demonstration: edits and presets stay in this browser and nothing reaches a device.'};
  const keys = health.stack === 'dante' ? ['gadget', 'dante', 'statime'] : ['gadget', 'aes67'];
  const where = health.host ? ` to ${health.host}` : '';
  if (!keys.every(key => unitState(health, key) === 'active')) {
    return {state: 'unknown', text: 'CONNECTED · STATE UNKNOWN',
      title: `Connected${where}, but the device did not report whether its audio services are running.`};
  }
  return {state: 'ok', text: 'CONNECTED',
    title: `Connected${where}. This page acts on the device: switching presets, live edits and shutting down all change it.`};
}

/** Why the meters are empty while connected, in plain words; null when live levels are available. */
export function meterAbsence(health) {
  if (!health) return null;
  const service = stackTerms(health).service;
  const engine = unitState(health, health.stack === 'dante' ? 'dante' : 'aes67');
  if (engine && engine !== 'active' && engine !== 'unknown') return `No level data: the ${service} is not running.`;
  const meters = health.meters;
  if (!meters) return 'No level data: this device does not report levels.';
  if (meters.available) return 'No level data: waiting for a reading from the device.';
  const reason = String(meters.reason || '');
  if (/not yet read/.test(reason)) return 'No level data yet: waiting for the first reading.';
  if (/not running or runs with METERS=0/.test(reason)) return `No level data: the ${service} is not publishing levels.`;
  if (/no audio is moving|stopped publishing|s old/.test(reason)) return 'No level data: no audio is passing through the device.';
  if (/could not be parsed/.test(reason)) return 'No level data: the device\'s level reading could not be read.';
  return reason ? `No level data: ${reason.replace(/[.\s]*$/, '')}.` : 'No level data from the device.';
}

/** What the device runs now, for the line beside the draft's mode buttons; null when not connected. */
export function deviceModeLabel(health) {
  if (!health) return null;
  const selected = health.profile?.selected;
  let label;
  if (!selected) label = 'Unknown';
  else if (health.stack === 'dante') label = selected === 'direct' ? 'Direct (no DSP)' : `DSP preset ${selected}`;
  else label = `Profile ${selected}`;
  return health.mode?.running === false ? `${label} · not running` : label;
}

/**
 * The always-visible line at the top of the Channels page: whether an edit
 * here reaches the device. `live` is liveState's answer for the draft.
 */
export function editStatus(health, live, draftMode) {
  if (!health) return {state: 'offline', text: 'Not connected: edits stay in this page and its saved presets. Nothing reaches a device.'};
  if (draftMode !== 'direct' && live?.state === 'live') {
    return {state: 'live', text: 'Edits are live: gain, delay, mute, polarity and EQ changes reach the device as you make them. They are kept after a restart only once you choose Commit preview under System & presets.'};
  }
  if (draftMode !== 'direct' && live?.state === 'needs-apply') {
    return {state: 'draft', text: 'Editing a draft: this change alters the processing layout, so nothing reaches the device until you choose Compile & apply under System & presets.'};
  }
  return {state: 'draft', text: 'Editing a draft: nothing reaches the device until you apply it under System & presets.'};
}

/** The note under the signal path: what the draft's mode buttons mean. */
export function draftModeNote(health, isDirect) {
  const draft = isDirect
    ? 'Mode sets this draft only. The draft is set to Direct: its DSP settings are kept but greyed out.'
    : 'Mode sets this draft only. The draft is set to DSP processor.';
  if (!health) return `${draft} No device is connected.`;
  const dsp = isDirect ? '' : ` ${dspNote(health)}`;
  return `${draft} To change what the device runs, use Switch or Compile & apply under System & presets.${dsp}`;
}

/** The one-line connection status shown above the signal path. */
export function connectionLine(health) {
  if (!health) return 'Not connected · Demonstration only';
  const parts = [`Connected · ${health.host || 'Pi'}`];
  if (health.stack === 'dante') {
    const preset = health.mode?.actual === 'dsp' && health.profile?.selected ? ` · ${health.profile.selected}` : ' · direct';
    parts.push(health.mode?.running ? `Dante endpoint running${preset}` : (health.mode?.detail || 'Stack state unknown'));
  } else {
    parts.push(health.mode?.running ? 'Direct bridge running' : (health.mode?.detail || 'Stack state unknown'));
  }
  const ptp = health.ptp?.status;
  if (ptp && ptp !== 'unavailable') parts.push(`PTP ${ptp}${Number.isFinite(health.ptp?.jitter) ? ` · jitter ${health.ptp.jitter}` : ''}`);
  parts.push(health.meters?.available ? 'Live meters' : 'No level data');
  return parts.join(' · ');
}

/** Severity for a fact row: 'ok', 'warn', 'bad' or '' when it is neutral. */
function grade(value, good, bad) {
  if (value === undefined || value === null) return '';
  if (bad(value)) return 'bad';
  return good(value) ? 'ok' : 'warn';
}

/**
 * Rows for the System overview panel, built only from what the snapshot
 * actually carries. A missing reading reads "Unavailable", never zero.
 */
export function systemFacts(health) {
  if (!health) {
    return [
      {label: 'Connection', value: 'Not connected', state: 'warn'},
      {label: 'Control service', value: 'No backend answering on this origin'},
      {label: 'Clock / USB / queue health', value: 'Unavailable offline'},
      {label: 'Added DSP latency / CPU load', value: 'Not measured'},
    ];
  }
  const rows = [];
  const push = (label, value, state = '', title = '') => rows.push({label, value, state, title});

  push('Connection', `${health.host || 'Pi'} · service ${health.service?.version || '?'} · up ${formatDuration(health.system?.uptimeSeconds)}`, 'ok');
  push('Running mode', health.mode?.detail || 'Unknown', health.mode?.running ? 'ok' : 'warn');

  const dante = health.stack === 'dante';
  const serviceRows = dante
    ? [['gadget', 'USB gadget service'], ['dante', 'Dante service'], ['statime', 'Dante clock service'], ['governor', 'Governor service']]
    : [['gadget', 'USB gadget service'], ['aes67', 'AES67 service'], ['governor', 'Governor service']];
  for (const [key, label] of serviceRows) {
    const entry = health.services?.[key];
    if (!entry) continue;
    push(label, `${entry.unit} · ${serviceLabel(entry.state)}`, entry.state === 'active' ? 'ok' : entry.state === 'unknown' ? '' : 'bad');
  }

  const usb = health.usb;
  if (usb?.present) push('USB gadget link', `${usb.state || 'unknown'} · ${usb.speed || 'unknown'}`, usb.state === 'configured' ? 'ok' : 'warn');
  else if (usb) push('USB gadget link', 'No UDC present', 'bad');

  const ptp = health.ptp;
  if (ptp?.status === 'locked') {
    push('PTP', `locked · jitter ${ptp.jitter ?? '—'} · grandmaster ${ptp.gmid || 'unknown'}`, 'ok', ptp.gmid || '');
  } else if (ptp?.status === 'unavailable') {
    // Not the same as an unlocked clock: the daemon API did not answer, so the
    // clock state is unknown rather than known-bad.
    push('PTP', 'Unknown · the AES67 daemon API did not answer', 'warn');
  } else if (ptp?.status) {
    push('PTP', ptp.status, 'bad', ptp.gmid || '');
  }

  const net = health.network;
  if (net) {
    // A 100 Mbit fallback on this link has previously shown up as audio trouble,
    // so the expected speed is called out rather than merely displayed.
    const speed = Number.isFinite(net.speedMbit) ? `${net.speedMbit} Mbit/s` : 'unknown speed';
    push(dante ? 'Dante network' : 'AoIP network', net.carrier ? `${net.interface} up · ${speed}${net.address ? ` · ${net.address}` : ''}` : `${net.interface} link down`,
      !net.carrier ? 'bad' : net.speedMbit === 1000 ? 'ok' : 'warn',
      net.speedMbit !== 1000 && net.carrier ? 'Expected 1000 Mbit/s on this link' : '');
  }

  if (dante) {
    const clock = clockFact(health.clock, health.services?.statime?.state);
    push('Clock', clock.value, clock.state, clock.title);
    const ts = health.clock?.timestamps;
    if (ts?.mode) {
      const modeLabel = {software: 'Software', auto: 'Auto', hardware: 'Hardware'}[ts.mode] || ts.mode;
      const hwNote = ts.hardwareAvailable ? `${ts.interface || 'eth0'} hardware clock available` : `no hardware clock on ${ts.interface || 'eth0'}`;
      push('Clock timestamps', `${modeLabel} · ${hwNote}`, ts.mode === 'hardware' ? 'ok' : '');
    }
    const check = startCheckFact(health.startCheck);
    push('Network audio check', check.value, check.state, check.title);
  }

  const bridge = health.bridge;
  if (dante) {
    ownerFacts(health.owner, push);
  } else if (bridge?.present) {
    const stale = Number.isFinite(bridge.ageSeconds) && bridge.ageSeconds > 15;
    push('Bridge telemetry', stale ? `Last line ${formatDuration(bridge.ageSeconds)} ago` : `Live · ${formatDuration(bridge.ageSeconds)} old`, stale ? 'bad' : 'ok');
    push('Clock servo', `${bridge.ppm ?? '—'} ppm · phase ${bridge.phaseErrorUs ?? '—'} µs`, '');
    push('Queue depth', `TX ${bridge.txQueue ?? '—'} / RX ${bridge.rxQueue ?? '—'} frames`, '');
    push('Queue floor', `TX ${bridge.txQueueFloor ?? '—'} / RX ${bridge.rxQueueFloor ?? '—'} frames`,
      grade(bridge.txQueueFloor, v => v > 8, v => v <= 0));
    push('PCM restarts', `TX ${bridge.txRestarts ?? '—'} / RX ${bridge.rxRestarts ?? '—'}`, '');
    push('Dropped / clipped', `${(bridge.txDropped ?? 0) + (bridge.rxDropped ?? 0)} dropped · ${(bridge.txClip ?? 0) + (bridge.rxClip ?? 0)} clipped`,
      ((bridge.txDropped ?? 0) + (bridge.rxDropped ?? 0) + (bridge.txClip ?? 0) + (bridge.rxClip ?? 0)) ? 'bad' : 'ok');
  } else {
    push('Bridge telemetry', 'No BRIDGE line yet', 'warn');
  }

  if (Number.isFinite(health.recovers)) push('Recoveries this session', String(health.recovers), health.recovers ? 'warn' : 'ok');
  if (health.stage?.text) push('Supervisor stage', `${health.stage.text}${Number.isFinite(health.stage.secondsAgo) ? ` · ${formatDuration(health.stage.secondsAgo)} ago` : ''}`, '');

  const sinks = health.streams?.sinks || [], sources = health.streams?.sources || [];
  if (sinks.length || sources.length) {
    push('AoIP streams', `${sources.length} transmit · ${sinks.length} receive`, 'ok');
    const delays = [...new Set(sinks.map(s => s.delay).filter(Number.isFinite))];
    if (delays.length) push('Sink delay', `${delays.join(' / ')} samples`, '');
  }

  const system = health.system;
  if (system) {
    if (Number.isFinite(system.tempC)) push('CPU temperature', `${system.tempC.toFixed(1)} °C`, system.tempC < 70 ? 'ok' : 'warn');
    if (system.throttled !== undefined) push('Throttling', system.throttledNow ? `Throttled now (${system.throttled})` : `None (${system.throttled})`, system.throttledNow ? 'bad' : 'ok');
    if (Array.isArray(system.load)) push('Load average', system.load.map(v => v.toFixed(2)).join(' · '), '');
  }

  push('Audio format', `${formatRate(health.audio?.sampleRate) ?? 'Rate unknown'} · ${health.audio?.inputs ?? 16} in / ${health.audio?.outputs ?? 16} out`, '');
  push('Metering', health.meters?.available ? 'Live' : meterAbsence(health), health.meters?.available ? 'ok' : 'warn', health.meters?.reason || '');
  if (dante) {
    // The endpoint's stage is in service: say whether a preset is using it, not that it is unfinished.
    const preset = health.mode?.actual === 'dsp' ? health.profile?.selected : null;
    push('DSP processor', preset ? `Running ${preset}` : 'Ready · direct is live, no preset running', 'ok', health.dsp?.reason || '');
  } else {
    push('DSP processor', health.dsp?.available ? 'Available' : 'Under development', health.dsp?.available ? 'ok' : 'warn', health.dsp?.reason || '');
    push('Added DSP latency / CPU load', 'Not measured', '');
  }
  return rows;
}

const LOCKED_UNNAMED = 'Locked to a leader';

/** The network clock in words: {value, short, state, title}; `short` is the
 *  Status card's headline. Absent means unknown.
 *  `statime` is the clock service's unit state: while it is not running, the
 *  missing leader is the service, not the network. */
export function clockFact(clock, statime) {
  const detail = typeof clock?.detail === 'string' ? clock.detail : '';
  if (statime === 'activating') return {value: 'The clock service is starting', short: 'Starting', state: 'warn', title: detail};
  if (statime && statime !== 'active' && statime !== 'unknown') return {value: 'No clock: the clock service is not running, so audio will not flow', short: 'Stopped', state: 'bad', title: detail};
  switch (clock?.state) {
    case 'locked': {
      // The device names the leader when the leader answers to its name.
      const name = typeof clock.leaderName === 'string' ? clock.leaderName.trim() : '';
      if (name) return {value: `Following ${name}`, short: 'Locked', state: 'ok', title: typeof clock.leader === 'string' && clock.leader ? `Leader ID ${clock.leader}` : detail};
      return {value: LOCKED_UNNAMED, short: 'Locked', state: 'ok', title: detail};
    }
    case 'no-leader': return {value: 'No clock leader on the network: audio will not flow until another Dante device leads the clock', short: 'No leader', state: 'bad', title: detail};
  }
  if (clock?.state === 'unknown' && statime === 'active') {
    // The port is between states: said as it is, and it passes.
    if (/^looking for/i.test(detail)) return {value: 'Looking for a clock leader', short: 'Searching', state: '', title: ''};
    if (/^the PTP port is/i.test(detail)) return {value: `Looking for a clock leader · ${detail}`, short: 'Searching', state: '', title: ''};
    // The usual answer on a running unit: the clock service runs but does not
    // publish whether it follows a leader. Neutral: running, not proven locked.
    const mode = clock.timestamps?.mode;
    const what = ['hardware', 'software', 'auto'].includes(mode) ? `${mode} timestamps` : 'lock state not published';
    return {value: `Statime active · ${what}`, short: 'Running', state: '',
      title: 'The clock service is running. It does not report whether it is following a clock leader.'};
  }
  return {value: `Clock state unknown${detail ? ` · ${detail}` : ''}`, short: 'Unknown', state: '', title: clock ? '' : 'This version of the device service does not report the clock'};
}

/** The check made after each start of the Dante service, in words: {value, state, title}. */
export function startCheckFact(check) {
  const title = check?.time ? `Last checked ${check.time}` : '';
  switch (check?.state) {
    case 'ok': return {value: 'Network audio checked after the last start: all packets arriving', state: 'ok', title};
    case 'checking': return {value: 'Checking that network audio is arriving after the last start', state: '', title};
    case 'restarting': return {value: `Some packets were missing after the last start: restarting the Dante service${attempt(check.restarts)}`, state: 'warn', title};
    case 'gave-up': return {value: `Still losing packets after ${restartCount(check.restarts)}; audio may have gaps. Check the switch and cabling`, state: 'bad', title};
    case 'idle': return {value: 'No audio is being sent to the device yet', state: '', title};
    default: return {value: 'Unknown', state: '', title: check ? title : 'This version of the device service does not report the check'};
  }
}

/** The Dante endpoint's own account of itself: its once-a-minute telemetry. */
function ownerFacts(owner, push) {
  if (!owner?.present) { push('Endpoint telemetry', 'No telemetry line yet (the endpoint reports once a minute)', 'warn'); return; }
  const stale = Number.isFinite(owner.ageSeconds) && owner.ageSeconds > 150;
  push('Endpoint telemetry', stale ? `Last line ${formatDuration(owner.ageSeconds)} ago` : `Live · ${formatDuration(owner.ageSeconds)} old · up ${formatDuration(owner.uptimeSeconds)}`, stale ? 'bad' : 'ok');
  const flowing = owner.usb === 'open' && owner.usbOut === 'flow' && owner.usbBack === 'flow';
  push('USB host link', owner.usb === 'open' ? `to Dante ${owner.usbOut || '—'} · from Dante ${owner.usbBack || '—'}` : `gadget ${owner.usb || 'unknown'}`,
    flowing ? 'ok' : 'warn', flowing ? '' : 'idle means no host is sending or pulling audio in that direction');
  push('Clock servo', `${owner.ppmOut ?? '—'} ppm out · ${owner.ppmBack ?? '—'} ppm back`, '', 'The host\'s clock against the Dante clock, as each direction has learned it');
  push('Depth', `${owner.txMean ?? '—'} frames to Dante · ${owner.rxMean ?? '—'} frames to the host`, '');
  const resyncs = (owner.txResyncs ?? 0) + (owner.rxResyncs ?? 0), reprimes = owner.txReprimes ?? 0;
  push('Resyncs / re-primes', `${resyncs} / ${reprimes} since the endpoint started`, resyncs + reprimes ? 'warn' : 'ok');
  const faults = (owner.captureFaults ?? 0) + (owner.playbackFaults ?? 0), detaches = owner.detaches ?? 0;
  push('USB faults / detaches', `${faults} / ${detaches}`, faults + detaches ? 'warn' : 'ok', 'A restart of the USB gadget counts one of each');
  if (Number.isFinite(owner.loopGapUsMax)) push('Loop gap (last minute)', `${(owner.loopGapUsMax / 1000).toFixed(2)} ms`, owner.loopGapUsMax < 2000 ? 'ok' : 'warn');
  if (Number.isFinite(owner.dspUsMax)) push('DSP stage cost', `${owner.dspUsMean ?? '—'} µs mean · ${owner.dspUsMax} µs max per block`, owner.dspUsMax < 500 ? 'ok' : 'warn');
  if (Number.isFinite(owner.netErrors) && owner.netErrors) push('Network errors', String(owner.netErrors), 'bad');
}

/** What to say about DSP mode, connected or not. */
export function dspNote(health) {
  if (!health) return 'DSP processor mode is a design draft. No engine is connected.';
  const dsp = health.dsp || {};
  if (dsp.available) return 'DSP engine connected.';
  const missing = Array.isArray(dsp.missing) && dsp.missing.length ? ` Still missing: ${dsp.missing.join(', ')}.` : '';
  return `${dsp.reason || 'DSP processor mode is under development.'}${missing}${dsp.engine ? ` Engine staged on the Pi: ${dsp.engine}.` : ''}`;
}

// ---------------------------------------------------------- preset stores

/**
 * Presets live on the Pi when the backend answers and in browser storage
 * otherwise. Both stores expose the same shape, and a synchronous `cache` so
 * the existing render path can stay synchronous.
 */
export function browserStore(storageKey, storage = globalThis.localStorage) {
  const readAll = () => {
    try {
      const stored = JSON.parse(storage.getItem(storageKey) || '{}');
      return isObject(stored) ? stored : {};
    } catch { return {}; }
  };
  return {
    kind: 'browser',
    label: 'this browser',
    note: 'Local design only. Presets are stored in this browser and are not sent to the Pi.',
    cache: readAll(),
    async refresh() { this.cache = readAll(); return this.cache; },
    async save(name, document) {
      const all = readAll();
      // defineProperty rather than assignment: a preset named __proto__ must
      // become an own key, not a prototype write.
      Object.defineProperty(all, name, {value: document, enumerable: true, configurable: true, writable: true});
      storage.setItem(storageKey, JSON.stringify(all));
      this.cache = all;
    },
    async remove(name) {
      const all = readAll();
      delete all[name];
      storage.setItem(storageKey, JSON.stringify(all));
      this.cache = all;
    },
  };
}

export function piStore(fetchImpl = globalThis.fetch) {
  const check = async (response) => {
    const body = await response.json().catch(() => null);
    if (!response.ok || !isObject(body) || body.ok !== true) {
      throw new Error(isObject(body) && body.error ? body.error : `Request failed (${response.status})`);
    }
    return body;
  };
  return {
    kind: 'pi',
    label: 'the Pi',
    note: 'Presets are saved on the Pi and are available to any browser on this appliance. They are UI configuration; nothing is applied to audio.',
    cache: {},
    async refresh() {
      const listing = await check(await fetchImpl('/api/presets'));
      const entries = await Promise.all((listing.presets || []).map(async item => {
        try {
          const one = await check(await fetchImpl(`/api/presets/${encodeURIComponent(item.name)}`));
          return [item.name, one.preset];
        } catch { return null; }
      }));
      this.cache = Object.fromEntries(entries.filter(Boolean));
      return this.cache;
    },
    async save(name, document) {
      await check(await sendRequest(`/api/presets/${encodeURIComponent(name)}`, {method: 'PUT', body: document}, fetchImpl));
      Object.defineProperty(this.cache, name, {value: structuredClone(document), enumerable: true, configurable: true, writable: true});
    },
    async remove(name) {
      await check(await sendRequest(`/api/presets/${encodeURIComponent(name)}`, {method: 'DELETE'}, fetchImpl));
      delete this.cache[name];
    },
  };
}

// ------------------------------------------------------------- apply

// Step 5 of the README's sequence: a staged profile switch. The browser asks
// (POST /api/apply/profile), the unprivileged service writes one request file,
// a root path unit on the Pi runs usb16x16-apply, and the browser polls
// /api/apply/status for the receipt. Nothing here changes device state; the
// applier does, and it verifies and rolls back on its own.

export const APPLY_STATUS_PATH = '/api/apply/status';
export const APPLY_POLL_MS = 2000;
const APPLY_TERMINAL = new Set(['done', 'rolled-back', 'failed', 'refused']);

export async function requestProfile(profile, expectedProfile, fetchImpl = globalThis.fetch) {
  const response = await sendRequest('/api/apply/profile', {body: {profile, expectedProfile}}, fetchImpl);
  const body = await response.json().catch(() => null);
  if (!response.ok || !isObject(body) || body.ok !== true) {
    throw new Error(isObject(body) && body.error ? body.error : `Apply request failed (${response.status})`);
  }
  return body;
}

export async function fetchApplyStatus(fetchImpl = globalThis.fetch) {
  const response = await fetchImpl(APPLY_STATUS_PATH, {headers: {accept: 'application/json'}});
  const body = await response.json().catch(() => null);
  if (!response.ok || !isObject(body) || body.ok !== true) {
    throw new Error(isObject(body) && body.error ? body.error : `Status request failed (${response.status})`);
  }
  return body;
}

export const applyFinished = status => Boolean(status?.current) && APPLY_TERMINAL.has(status.current.state) && !status.pending;

const stepWords = {
  validating: 'Validating the request', stopping: 'Stopping the AES67 service', switching: 'Switching the profile',
  starting: 'Starting the AES67 service', verifying: 'Waiting for the stack to run', settling: 'Settling with zero recoveries',
  'rolling-back': 'Rolling back to the previous profile', 'powering-off': 'Powering off the Pi',
  rebooting: 'Rebooting the Pi', 'writing-clock': 'Writing the clock configuration', 'restarting-clock': 'Restarting the clock service',
  done: 'Applied', 'rolled-back': 'Rolled back', failed: 'Failed', refused: 'Refused',
};
const danteStepWords = {
  ...stepWords,
  stopping: 'Stopping the Dante service', starting: 'Starting the Dante service',
  verifying: 'Waiting for the endpoint to start', settling: 'Settling on one clean start',
  checking: 'Loading the preset through the endpoint\'s loader', installing: 'Installing the preset',
  removing: 'Removing the preset', pushing: 'Handing the coefficients to the endpoint', committing: 'Committing the preview',
  'host-follow': 'Asking the host to follow the rate',
};
const ACTION_LABELS = {'restart-audio': 'restart audio', 'restart-clock': 'restart clock service', 'ptp-timestamps': 'clock timestamps', bundle: 'support bundle', password: 'page password', reboot: 'reboot',
  'monitor-limits': 'level safety', 'monitor-reference': 'reference level'};
/** A step of an Apply receipt in words. `stack` is the receipt's own (current.stack), or the Pi's. */
export const applyStepLabel = (name, stack) => (stack === 'dante' ? danteStepWords : stepWords)[name] || name;

/** One line describing an Apply status for the panel and the toast. */
export function applyLine(status) {
  if (!status) return 'No Apply operation recorded.';
  const current = status.current;
  if (status.pending && !status.inFlight) return 'Request queued; waiting for the applier to pick it up.';
  if (!current) return 'No Apply operation recorded.';
  const who = current.request?.requestedBy ? ` by ${current.request.requestedBy}` : '';
  const target = current.profile || current.request?.profile || '?';
  if (current.kind === 'shutdown') {
    switch (current.state) {
      case 'done': return `Shutdown issued${who} at ${current.finishedAt || '?'}: the Pi is powering off. Unplug USB data first, then PoE, once activity stops.`;
      case 'failed': return `Shutdown failed: ${current.error || 'no detail'}. Check the Pi.`;
      case 'refused': return `Refused: ${current.error || 'no detail'}`;
      default: return `${applyStepLabel(current.state, current.stack)} (shutdown)…`;
    }
  }
  if (current.kind === 'monitor-limits' || current.kind === 'monitor-reference') {
    // The monitor's limits and references: no restart, nothing to roll back.
    const what = current.kind === 'monitor-limits' ? 'Level safety changed' : `Reference level of ${current.request?.set || 'a set'} stored`;
    switch (current.state) {
      case 'done': return `${what}${who} at ${current.finishedAt || '?'}.`;
      case 'refused': return `Refused: ${current.error || 'no detail'}`;
      case 'failed': case 'rolled-back': return `${ACTION_LABELS[current.kind].replace(/^./, c => c.toUpperCase())} failed: ${current.error || 'no detail'}`;
      default: return `${applyStepLabel(current.state, current.stack)} (${ACTION_LABELS[current.kind]})…`;
    }
  }
  if (current.kind === 'ptp-timestamps') {
    const mode = current.ptpTimestamps?.mode || current.request?.mode || '?';
    switch (current.state) {
      case 'done': return `Clock timestamps set to ${mode}${who} at ${current.finishedAt || '?'}.`;
      case 'rolled-back': return `Could not switch clock timestamps to ${mode}; rolled back to ${current.ptpTimestamps?.previous || 'previous'}. ${current.error || ''}`.trim();
      case 'refused': return `Refused: ${current.error || 'no detail'}`;
      case 'failed': return `Clock timestamps change failed: ${current.error || 'no detail'}`;
      default: return `${applyStepLabel(current.state, current.stack)} (clock timestamps)…`;
    }
  }
  if (current.kind === 'rate') {
    const rate = current.rate?.to ?? current.request?.rate;
    const rateLabel = formatRate(rate) || (rate ? `${rate} Hz` : '?');
    const prev = current.rate?.from;
    const prevLabel = formatRate(prev) || (prev ? `${prev} Hz` : 'previous');
    switch (current.state) {
      // A request for the running rate finishes done with no change recorded.
      case 'done': return current.rate ? `Sample rate set to ${rateLabel}${who} · live since ${current.finishedAt || '?'}.`
        : `Already at ${rateLabel}${who}; nothing restarted.`;
      case 'rolled-back': return `Could not switch sample rate to ${rateLabel}; rolled back to ${prevLabel}. ${current.error || ''}`.trim();
      case 'failed': return `Sample rate change to ${rateLabel} failed and the rollback failed too: ${current.error || 'no detail'}. Check the Pi.`;
      case 'refused': return `Refused: ${current.error || 'no detail'}`;
      default: return `${applyStepLabel(current.state, current.stack)} (${rateLabel})…`;
    }
  }
  if (isActionReceipt(current)) {
    // Reboot, restart audio or the clock, the support bundle, the password:
    // the Actions panel's words, with who asked and the step in progress.
    const note = actionNote(current);
    if (note.tone !== 'busy') return note.tone === 'ok' && who ? note.text.replace(/ at /, `${who} at `) : note.text;
    return `${applyStepLabel(current.state, current.stack)} (${ACTION_LABELS[current.kind]})…`;
  }
  switch (current.state) {
    case 'done': return `Applied ${target}${who} · live since ${current.finishedAt || '?'}.`;
    case 'rolled-back': return `Could not run ${target}; rolled back to ${current.previousProfile || '?'}. ${current.error || ''}`.trim();
    case 'failed': return `Apply of ${target} failed and the rollback failed too: ${current.error || 'no detail'}. Check the Pi.`;
    case 'refused': return `Refused: ${current.error || 'no detail'}`;
    default: return `${applyStepLabel(current.state, current.stack)} (${target})…`;
  }
}

/** The profile facts the Settings panel shows: what is live, what can be chosen. */
export function profileChoices(health) {
  const profile = health?.profile || {};
  const control = health?.control?.apply || {};
  const rows = Array.isArray(profile.profiles) ? profile.profiles : [];
  const live = rows.find(row => row.name === profile.selected) || (profile.selected ? {name: profile.selected} : null);
  return {
    live,
    accepted: rows.filter(row => (row.accepted || row.user) && row.name !== profile.selected),
    available: Boolean(control.available),
    reason: control.available ? (control.scope || '') : (control.reason || 'Apply is not installed on this Pi.'),
  };
}

// ------------------------------------------------------------- user presets

// The page compiles its own draft with the verified compiler (work/dsp-compiler,
// served under ./compiler/ as the same ES modules) and posts the bridge
// artifact; the Pi validates it by loading it and never trusts anything the
// browser says about it. The compiler is imported on demand so the page loads
// without it and reports a missing copy honestly.

let compilerPromise = null;
function loadCompiler(importImpl = path => import(path)) {
  if (!compilerPromise) {
    compilerPromise = Promise.all([importImpl('./compiler/compile.mjs'), importImpl('./compiler/bridge-artifact.mjs')])
      .then(([compileModule, artifactModule]) => ({...compileModule, ...artifactModule}))
      .catch(error => { compilerPromise = null; throw new Error(`The compiler is not served with this page: ${error.message}`); });
  }
  return compilerPromise;
}

/** Compile a UI draft to the bridge artifact plus the report the confirm shows.
 *  The fixed shape (LIVE_COEFFICIENTS_DESIGN.md) since 2026-09-13: a user
 *  preset is the base of live coefficient updates, so every band and row is
 *  present and a value edit changes only numbers. `shapeKey` is the key the
 *  Pi compares against the installed preset's.
 *  `monitor` writes the artifact's monitor section (phase 3); off by default,
 *  and the page turns it on only for an engine that knows it
 *  (monitorEngine(health)): an older owner refuses the whole file. Off, the
 *  artifact is byte for byte what it was before the section existed.
 *  `plainShapeKey` is the key of the same artifact without the section (the
 *  same as `shapeKey` when it has none), so liveState can tell an edit that
 *  changes the pipeline from a running preset installed before the section.
 *  `sources` writes the section as version 2 (the Control Room's sources)
 *  even for a preset with only the computer as its source; the page turns it
 *  on only for an engine that takes it (sourcesEngine(health)). A preset
 *  with other sources is version 2 whatever the flag says: sourcesProblem
 *  says so before it is sent to an engine that would refuse it.
 *  `preferShape` (the running preset's shape key) keeps live edits going on
 *  a preset installed before sources: when the version 2 artifact does not
 *  have that shape and the same preset without the flag does, the one
 *  without is returned. `sourcesSection` says which version came out. */
function compileArtifact(compiler, config, {shape = 'fixed', rate = 48000, monitor = false, sources = false} = {}) {
  const result = compiler.compile(config, compiler.fileDevices('in.raw', 'out.raw', 'S32_LE', 1024, rate), {shape, monitor, sources: Boolean(monitor && sources)});
  const artifact = compiler.bridgeArtifact(result, {presetName: config.name});
  return {result, artifact};
}

/** Whether a compiled artifact carries version 2 of the monitor section. */
export const hasSourcesSection = artifact => /\nmonitor 2\n/.test(artifact);

export async function compileDraft(config, importImpl, {shape = 'fixed', rate = 48000, monitor = false, sources = false, preferShape = null} = {}) {
  const compiler = await loadCompiler(importImpl);
  if (monitor && sources && preferShape) {
    const first = await compileDraft(config, importImpl, {shape, rate, monitor, sources});
    if (first.shapeKey === preferShape || !first.sourcesSection) return first;
    const plain = await compileDraft(config, importImpl, {shape, rate, monitor, sources: false});
    return plain.shapeKey === preferShape && !plain.sourcesSection ? plain : first;
  }
  const {result, artifact} = compileArtifact(compiler, config, {shape, rate, monitor, sources});
  const delay = compiler.delayLatency(config, rate);
  // Coefficient rows only: five numbers, of which the first is not an index.
  const sections = (artifact.match(/^-?\d*\.?\d+(e[-+]?\d+)? -?\S+ -?\S+ -?\S+ -?\S+$/gm) || [])
    .filter(line => !/^preset /.test(line)).length;
  const shapeKey = await compiler.artifactShapeKey(artifact);
  // Strip any optional `strips 1` and/or `monitor` tail so plainShapeKey hashes
  // the base DSP pipeline alone (strips precede monitor in the artifact).
  const stripsAt = artifact.indexOf('\nstrips ');
  const monitorAt = artifact.indexOf('\nmonitor ');
  const cut = stripsAt >= 0 && (monitorAt < 0 || stripsAt < monitorAt) ? stripsAt : monitorAt;
  const plainShapeKey = cut < 0 ? shapeKey : await compiler.artifactShapeKey(`${artifact.slice(0, cut + 1)}end\n`);
  const sha256 = await compiler.sha256Hex(artifact);
  return {artifact, report: result.report, delay, sections, shapeKey, plainShapeKey, sha256, sourcesSection: hasSourcesSection(artifact)};
}

/** Whether the device's engine knows the artifact's monitor section: the
 *  service's control.monitor.engine (the owner's monitor status reads whole,
 *  or the installed owner binary knows the section).
 *  False when unknown, on an older service and standalone. */
export const monitorEngine = health => health?.control?.monitor?.engine === true;

/** Whether the device's engine takes Control Room sources (version 2 of the
 *  monitor section): the service's control.monitor.sources. False when
 *  unknown, on an older service or owner, and standalone. */
export const sourcesEngine = health => monitorEngine(health) && health?.control?.monitor?.sources === true;

/** Whether the device's engine takes input strips (`strips 1` section):
 *  the service's control.strips. */
export const stripsEngine = health => sourcesEngine(health) && health?.control?.strips === true;

/** Whether a preset has any input strip configured on any source. */
export const presetNeedsStrips = config =>
  Array.isArray(config?.sources) && config.sources.some(s => s.strip !== null && s.strip !== undefined);

/** Why a preset with input strips cannot go to this device, or '' when it can. */
export function stripsProblem(config, health) {
  if (!health || !presetNeedsStrips(config) || stripsEngine(health)) return '';
  return `${config.name || 'This preset'} uses input DSP strips, and this device's audio engine does not support them yet. Update the audio engine, or remove the input strips from the preset.`;
}

// ------------------------------------------------- the USB return (Milestone D2)

/** The device's io widths from health (device.danteRx / danteTx), or null
 *  when not connected or an older service does not say. */
export function deviceIo(health) {
  const device = health?.device;
  if (!isObject(device) || !Number.isInteger(device.danteRx)) return null;
  return {usb: 16, danteRx: device.danteRx, danteTx: Number.isInteger(device.danteTx) ? device.danteTx : 16};
}

/** Whether the device takes USB return maps now (control.usbReturn.available):
 *  the Dante stack, Apply available, an owner with the selector. */
export const usbReturnEngine = health => health?.control?.usbReturn?.available === true;

/** The map the device holds (control.usbReturn.map), or null. */
export function deviceUsbReturn(health) {
  const map = health?.control?.usbReturn?.map;
  return Array.isArray(map) && map.length === USB_RETURN_CHANNELS ? map : null;
}

/** Send one USB return map: POST /api/apply/usb-return {map}, 16 entries or,
 *  on a 32-channel device (usb-wide.mjs), 32. No restart. */
export async function requestUsbReturn(map, fetchImpl = globalThis.fetch) {
  if (!Array.isArray(map) || (map.length !== USB_RETURN_CHANNELS && map.length !== 32)) throw new Error(`The USB return needs ${USB_RETURN_CHANNELS} entries (32 on a 32-channel device)`);
  const response = await sendRequest('/api/apply/usb-return', {body: {map}}, fetchImpl);
  const result = await response.json().catch(() => null);
  if (!response.ok || !isObject(result) || result.ok !== true) {
    throw new Error(isObject(result) && result.error ? result.error : `USB return request failed (${response.status})`);
  }
  return result;
}

/**
 * Why this preset cannot go to this device, or '' when it can: it is made
 * for more Dante receive channels than the device has (io.danteRx against
 * device.danteRx). Not connected, or a service that does not say, is no
 * problem: nothing is known to refuse.
 */
export function danteRxProblem(config, health) {
  const device = deviceIo(health), want = config?.io?.danteRx;
  if (!device || !Number.isInteger(want) || want <= device.danteRx) return '';
  return `${config.name || 'This preset'} is made for ${want} Dante receive channels and this device receives ${device.danteRx}. Set the preset's Dante receive channels to ${device.danteRx}, or open the device's receive side to ${want} first.`;
}

/** Whether the device takes Dante TX maps now (control.danteTx.available). */
export const danteTxEngine = health => health?.control?.danteTx?.available === true;

/** The Dante TX map the device holds (control.danteTx.map), or null. */
export function deviceDanteTx(health) {
  const map = health?.control?.danteTx?.map;
  return Array.isArray(map) && map.length === DANTE_TX_CHANNELS ? map : null;
}

/** Send one Dante TX map: POST /api/apply/dante-tx {map}, 16 entries or, on a
 *  32-channel device (usb-wide.mjs), 32 (17-32: USB 17-32 direct). No restart. */
export async function requestDanteTx(map, fetchImpl = globalThis.fetch) {
  if (!Array.isArray(map) || (map.length !== DANTE_TX_CHANNELS && map.length !== 32)) throw new Error(`The Dante outputs map needs ${DANTE_TX_CHANNELS} entries (32 on a 32-channel device)`);
  const response = await sendRequest('/api/apply/dante-tx', {body: {map}}, fetchImpl);
  const result = await response.json().catch(() => null);
  if (!response.ok || !isObject(result) || result.ok !== true) {
    throw new Error(isObject(result) && result.error ? result.error : `Dante TX request failed (${response.status})`);
  }
  return result;
}

/**
 * Why this preset cannot go to this device, or '' when it can: it is made
 * for more Dante transmit channels than the device has (io.danteTx against
 * device.danteTx).
 */
export function danteTxProblem(config, health) {
  const device = deviceIo(health), want = config?.io?.danteTx;
  if (!device || !Number.isInteger(want) || want <= device.danteTx) return '';
  return `${config.name || 'This preset'} is made for ${want} Dante transmit channels and this device transmits ${device.danteTx}. Set the preset's Dante transmit channels to ${device.danteTx}, or open the device's transmit side to ${want} first.`;
}

/** Whether a preset needs an engine that takes sources: anything but the
 *  computer's sixteen channels as its one source, or 32 Dante channels. */
export function presetNeedsSources(config) {
  const io = config?.io;
  const plainIo = !io || (io.usb === 16 && io.danteRx === 16 && io.danteTx === 16);
  return !plainIo || (Array.isArray(config?.sources) && !isDefaultUsbOnlySources(config.sources));
}

/**
 * Why this preset cannot go to this device, or '' when it can: it has
 * sources of its own and the device's engine takes none. The compiler would
 * still write them (a preset is never silently cut down to the computer),
 * and the device would refuse the file; this says why first, in words.
 * Not connected is not a problem: there is nothing to refuse it.
 */
export function sourcesProblem(config, health) {
  if (!health || !presetNeedsSources(config) || sourcesEngine(health)) return '';
  return `${config.name || 'This preset'} has Control Room sources of its own (${(config.sources || []).map(s => s.label).join(', ')}), and this device's engine takes only the computer's sixteen channels. Update the device's audio engine to one that takes sources, or go back to the one Computer source.`;
}

/** One compiled draft per rate (SAMPLE_RATE_DESIGN.md, step 3): the Pi has
 *  no compiler, so a preset is compiled here at every rate the endpoint
 *  offers and the store keeps one artifact per rate, so a rate change finds
 *  the preset ready or refuses. `rates` defaults to the compiler's
 *  OFFERED_RATES (44.1 and 48 kHz since 2026-10-28, 96 since 2026-10-31). A rate the preset cannot
 *  compile at fails the whole call: a preset is never stored with a rate
 *  missing. The page itself sends every Dante rate (compileOtherRates). */
export async function compileDraftRates(config, importImpl, {shape = 'fixed', rates, monitor = false, sources = false} = {}) {
  const compiler = await loadCompiler(importImpl);
  const wanted = rates ?? compiler.OFFERED_RATES;
  if (!Array.isArray(wanted) || !wanted.length) throw new Error('No rate to compile at');
  const byRate = {};
  for (const rate of wanted) byRate[rate] = await compileDraft(config, importImpl, {shape, rate, monitor, sources});
  return byRate;
}

/** The rates the device offers (health audio.offeredRates, from the Inferno
 *  config's SUPPORTED_SAMPLE_RATES), sorted, positive integers only; [] when
 *  the device does not say (AES67, an older service, an unreadable config). */
export function offeredRates(health) {
  const list = health?.audio?.offeredRates;
  if (!Array.isArray(list)) return [];
  return [...new Set(list.filter(rate => Number.isInteger(rate) && rate > 0))].sort((a, b) => a - b);
}

/** The rate the endpoint runs at, from the health snapshot (owner.conf's RATE;
 *  48 kHz when the snapshot does not say, as before rates existed). */
export function runningRate(health) {
  const rate = health?.profile?.rate;
  return Number.isInteger(rate) && rate > 0 ? rate : 48000;
}

/** The same draft at every Dante rate except `except` (48 kHz unless given),
 *  as {rate: artifact text} for requestPreset / requestCommit's rateArtifacts:
 *  the Dante applier stores one artifact per rate and the endpoint runs the one
 *  for its rate (SAMPLE_RATE_DESIGN.md, step 4d). All six, not only the
 *  offered ones, so a rate offered later finds every saved preset ready. */
export async function compileOtherRates(config, importImpl, {shape = 'fixed', except = 48000, monitor = false, sources = false} = {}) {
  const compiler = await loadCompiler(importImpl);
  const rates = compiler.DANTE_RATES.filter(rate => rate !== except);
  if (!rates.length) throw new Error('No rate to compile at');
  const out = {};
  for (const rate of rates) out[rate] = compileArtifact(compiler, config, {shape, rate, monitor, sources}).artifact;
  return out;
}

/** The confirm text for a compiled draft: what will run and what the compiler warns about. */
export function presetSummary(compiled, name, health = null) {
  const r = compiled.report, terms = stackTerms(health);
  const lines = [
    `Install "${name}" on the Pi and restart the ${terms.service} on it?`,
    '',
    `${compiled.sections} biquad sections (${r.biquadCount} EQ bands shaping, ${r.placeholderCount ?? 0} held at unity, ${r.crossoverCount} crossover filters) across ${r.internalChannels} internal channels; headroom ${r.headroomDb} dB.`,
    compiled.delay.samples ? `Alignment delay adds ${compiled.delay.ms} ms (${compiled.delay.samples} samples) of latency.` : 'No alignment delay.',
  ];
  if (r.warnings?.length) lines.push('', ...r.warnings.map(w => `• ${w}`));
  const outage = terms.outage.charAt(0).toUpperCase() + terms.outage.slice(1);
  lines.push('', `The preset has not been soaked: the Pi loads it through ${terms.loader}, checks every section is stable, and rolls back if the stack does not come up clean. ${outage}. Stop playback first.`);
  return lines.join('\n');
}

export async function requestPreset(name, artifact, expectedProfile, fetchImpl = globalThis.fetch, rateArtifacts = null, usbReturn = null, danteTx = null, evictSlug = null) {
  const payload = {name, artifact, expectedProfile};
  if (rateArtifacts && Object.keys(rateArtifacts).length) payload.rateArtifacts = rateArtifacts;
  // The preset's USB return and Dante TX maps go with it: the applier writes them before the restart.
  if (Array.isArray(usbReturn)) payload.usbReturn = usbReturn;
  if (Array.isArray(danteTx)) payload.danteTx = danteTx;
  if (evictSlug) payload.evictSlug = evictSlug;
  const response = await sendRequest('/api/apply/preset', {body: payload}, fetchImpl);
  const body = await response.json().catch(() => null);
  if (!response.ok || !isObject(body) || body.ok !== true) {
    throw new Error(isObject(body) && body.error ? body.error : `Preset request failed (${response.status})`);
  }
  return body;
}

export async function removePreset(slug, fetchImpl = globalThis.fetch) {
  const response = await sendRequest(`/api/apply/preset/${encodeURIComponent(slug)}`, {method: 'DELETE'}, fetchImpl);
  const body = await response.json().catch(() => null);
  if (!response.ok || !isObject(body) || body.ok !== true) {
    throw new Error(isObject(body) && body.error ? body.error : `Remove failed (${response.status})`);
  }
  return body;
}

/** The user presets the Pi holds, from the health snapshot. */
export function userPresets(health) {
  const rows = Array.isArray(health?.profile?.profiles) ? health.profile.profiles : [];
  return rows.filter(row => row.user).map(row => ({
    name: row.name, slug: row.name.replace(/^(user|dante)-/, ''), description: row.description || '',
    live: row.name === health?.profile?.selected,
  }));
}

/** The maximum number of user presets the device can install, from health (32 by default). */
export function userPresetCap(health) {
  const cap = health?.profile?.userPresetCap;
  return Number.isInteger(cap) && cap > 0 ? cap : 32;
}

// ------------------------------------------------------- live coefficient updates
// LIVE_COEFFICIENTS_DESIGN.md step 5. The page decides from the shape key alone
// whether an edit can go to the running bridge without a restart.

/**
 * One of three states for the draft against what the Pi is running:
 *   live            the live profile is a user preset the bridge takes live
 *                   updates on, and the draft has its shape
 *   needs-apply     same, but the draft's shape differs (a routing, slope,
 *                   bass-redirection or first-send change): Compile & apply
 *   not-previewable no Pi, Apply not installed, an accepted profile live, or
 *                   a user preset installed before live updates existed
 */
export function liveState(health, draftShapeKey, draftPlainShapeKey = null) {
  if (!health) return {state: 'not-previewable', reason: 'Not connected to the Pi.', profile: null};
  const choices = profileChoices(health);
  if (!choices.available) return {state: 'not-previewable', reason: choices.reason || 'Apply is not installed.', profile: null};
  const live = choices.live;
  const terms = stackTerms(health);
  if (!live?.user) return {state: 'not-previewable', reason: terms.notPreviewable(live?.name || 'No profile'), profile: live?.name || null};
  if (!live.dspLive) return {state: 'not-previewable', reason: `${live.name} was installed before live updates existed. Compile & apply it again.`, profile: live.name};
  if (!live.dspShape) return {state: 'not-previewable', reason: `${live.name}'s installed file could not be read for its shape.`, profile: live.name};
  const dspLive = health.dspLive || {};
  const base = {profile: live.name, liveSha256: dspLive.sha256 || null, installedSha256: live.dspSha256 || null,
                previewing: Boolean(dspLive.sha256) && dspLive.sha256 !== live.dspSha256, liveShape: live.dspShape};
  if (!draftShapeKey) return {...base, state: 'live', reason: `Edits go to the running ${terms.engine} as you make them.`};
  // The draft has the monitor section and the running preset was installed
  // before it (or by an engine without it): the same needs-apply, said truly.
  if (draftShapeKey !== live.dspShape && draftPlainShapeKey && draftPlainShapeKey !== draftShapeKey && draftPlainShapeKey === live.dspShape) {
    return {...base, state: 'needs-apply', reason: `${live.name} was installed without the monitor block. Compile & apply it to add the monitor; edits then go live again.`};
  }
  if (draftShapeKey !== live.dspShape) return {...base, state: 'needs-apply', reason: 'This edit changes the pipeline\'s shape (routing, a speaker layout, a speaker set or headphones added or removed, a source added, removed or moved, a subwoofer choice, a 48 dB/oct slope, or an input\'s first send). Compile & apply to run it.'};
  return {...base, state: 'live', reason: `Edits go to the running ${terms.engine} as you make them; not kept across a restart until committed.`};
}

export async function requestLive(artifact, expectedProfile, expectedLiveSha256, fetchImpl = globalThis.fetch) {
  const body = artifact === null
    ? {revert: true, expectedProfile, expectedLiveSha256}
    : {artifact, expectedProfile, expectedLiveSha256};
  const response = await sendRequest('/api/apply/live', {body}, fetchImpl);
  const result = await response.json().catch(() => null);
  if (!response.ok || !isObject(result) || result.ok !== true) {
    throw new Error(isObject(result) && result.error ? result.error : `Live update failed (${response.status})`);
  }
  return result;
}

export async function requestCommit(expectedProfile, expectedLiveSha256, fetchImpl = globalThis.fetch, rateArtifacts = null) {
  const payload = {expectedProfile, expectedLiveSha256};
  if (rateArtifacts && Object.keys(rateArtifacts).length) payload.rateArtifacts = rateArtifacts;
  const response = await sendRequest('/api/apply/commit', {body: payload}, fetchImpl);
  const result = await response.json().catch(() => null);
  if (!response.ok || !isObject(result) || result.ok !== true) {
    throw new Error(isObject(result) && result.error ? result.error : `Commit failed (${response.status})`);
  }
  return result;
}

/** Power the Pi off through the applier. The confirm word is the service's guard against a stray POST. */
export async function requestShutdown(expectedProfile, fetchImpl = globalThis.fetch) {
  const response = await sendRequest('/api/apply/shutdown', {body: {confirm: 'shutdown', expectedProfile}}, fetchImpl);
  const result = await response.json().catch(() => null);
  if (!response.ok || !isObject(result) || result.ok !== true) {
    throw new Error(isObject(result) && result.error ? result.error : `Shutdown request failed (${response.status})`);
  }
  return result;
}

// The System tab's Actions (phase 2): each is one request to the applier,
// answered 202 with the request id; the receipt says how it went.
async function requestAction(path, body, what, fetchImpl) {
  const response = await sendRequest(path, {body}, fetchImpl);
  const result = await response.json().catch(() => null);
  if (!response.ok || !isObject(result) || result.ok !== true) {
    throw new Error(isObject(result) && result.error ? result.error : `${what} request failed (${response.status})`);
  }
  return result;
}
export const requestReboot = (fetchImpl = globalThis.fetch) => requestAction('/api/apply/reboot', {confirm: 'reboot'}, 'Reboot', fetchImpl);
export const requestRestartAudio = (fetchImpl = globalThis.fetch) => requestAction('/api/apply/restart-audio', {confirm: 'restart-audio'}, 'Restart audio', fetchImpl);
export const requestRestartClock = (fetchImpl = globalThis.fetch) => requestAction('/api/apply/restart-clock', {confirm: 'restart-clock'}, 'Restart clock service', fetchImpl);
/** Switch Statime's PTP timestamping mode (software | auto | hardware). */
export const requestPtpTimestamps = (mode, fetchImpl = globalThis.fetch) => requestAction('/api/apply/ptp-timestamps', {mode: String(mode)}, 'Clock timestamps', fetchImpl);
/** The operator's sample-rate switcher (web 1.23.0): one offered rate, queued as a page rate change. */
export const requestRate = (rate, fetchImpl = globalThis.fetch) => requestAction('/api/apply/rate', {rate: Number(rate)}, 'Sample rate', fetchImpl);
/** Whether the managed Dante devices follow a USB or page rate change (web 1.24.0). */
export const requestDanteFollow = (enabled, fetchImpl = globalThis.fetch) => requestAction('/api/dante/follow', {enabled: Boolean(enabled)}, 'Dante follow', fetchImpl);
export const requestBundle = (fetchImpl = globalThis.fetch) => requestAction('/api/apply/bundle', {}, 'Support bundle', fetchImpl);
/** The password goes to the service, which hashes it; it is never kept by the page. */
export const requestPassword = (password, fetchImpl = globalThis.fetch) => requestAction('/api/apply/password', {password: String(password)}, 'Password', fetchImpl);

// The monitor (phase 3). A knob move is not an Apply: POST /api/monitor
// writes the owner's state file at once and answers with the new seq. The
// limits and the references are root's: applier kinds with a receipt. The
// standalone page has no monitor: these are called only while connected.
export const MONITOR_PATH = '/api/monitor';

/** GET /api/monitor's answer, or null when nothing (or no usable answer) comes back. */
export async function fetchMonitor(fetchImpl = globalThis.fetch, signal) {
  try {
    const response = await fetchImpl(MONITOR_PATH, {signal, cache: 'no-store', headers: {accept: 'application/json'}});
    if (!response.ok) return null;
    const body = await response.json();
    return isObject(body) && body.ok === true ? body : null;
  } catch { return null; }
}

// GET /api/monitor/events: Server-Sent Events, each `monitor` event's data
// the same body as GET /api/monitor, sent at once and on every change (a knob
// move from any browser or the Grid, the owner's status, the limits). The
// page polls GET /api/monitor only while no stream is healthy. A stream the
// service refused (503: too many open) or that closed for good is tried again
// after MONITOR_STREAM_RETRY_MS; a dropped one EventSource reconnects itself.
export const MONITOR_EVENTS_PATH = '/api/monitor/events';
export const MONITOR_STREAM_RETRY_MS = 30000;

/** A monitor event's data as the body fetchMonitor would give, or null. */
export function parseMonitorEvent(data) {
  try {
    const body = JSON.parse(String(data));
    return isObject(body) && body.ok === true ? body : null;
  } catch { return null; }
}

/** The Control Room's event stream. `want(true)` opens it (unless a recent
 * failure says wait), `want(false)` closes it; `healthy` is true only while
 * it is open and has delivered an event, so the caller's poll stands in
 * otherwise. `create(url)` makes the EventSource (injectable for tests);
 * without EventSource in the browser the stream is never healthy. */
export class MonitorStream {
  constructor({onMonitor, create, now = () => Date.now(), retryMs = MONITOR_STREAM_RETRY_MS} = {}) {
    this.onMonitor = onMonitor;
    this.create = create ?? (globalThis.EventSource ? url => new globalThis.EventSource(url) : null);
    this.now = now; this.retryMs = retryMs;
    this.source = null; this.live = false; this.failedAt = null;
  }

  get healthy() { return Boolean(this.source && this.live); }

  want(on) {
    if (!on) { this.close(); return; }
    if (this.source || !this.create) return;
    if (this.failedAt !== null && this.now() - this.failedAt < this.retryMs) return;
    let source;
    try { source = this.create(MONITOR_EVENTS_PATH); } catch { this.failedAt = this.now(); return; }
    this.source = source; this.live = false;
    source.addEventListener('monitor', event => {
      if (this.source !== source) return;
      const body = parseMonitorEvent(event.data);
      if (!body) return;
      this.live = true; this.failedAt = null;
      this.onMonitor?.(body);
    });
    source.addEventListener('error', () => {
      if (this.source !== source) return;
      this.live = false;
      // CLOSED (2): the browser gives up (a 503, a 401, a wrong type): wait, then try again.
      if (source.readyState === 2) { this.failedAt = this.now(); this.close(); }
    });
  }

  close() {
    const source = this.source;
    this.source = null; this.live = false;
    try { source?.close(); } catch { /* already closed */ }
  }
}

/** One change to the monitor ({set|sets, levelDb, ...}, {active}, {solo}, ...). Resolves with {seq, state}. */
export async function postMonitor(patch, fetchImpl = globalThis.fetch) {
  const response = await sendRequest(MONITOR_PATH, {body: patch}, fetchImpl);
  const result = await response.json().catch(() => null);
  if (!response.ok || !isObject(result) || result.ok !== true || !Number.isInteger(result.seq)) {
    throw new Error(isObject(result) && result.error ? result.error : `The monitor did not take the change (${response.status})`);
  }
  return result;
}

/** The knobs' maximum, the start rule and level, the reference lock: any of them. */
export const requestMonitorLimits = (fields, fetchImpl = globalThis.fetch) => requestAction('/api/apply/monitor-limits', {...fields}, 'Level safety', fetchImpl);
/** One set's reference level and note. */
export const requestMonitorReference = (set, levelDb, note = '', fetchImpl = globalThis.fetch) =>
  requestAction('/api/apply/monitor-reference', {set: String(set), levelDb, note: String(note)}, 'Reference level', fetchImpl);

/** The support bundle the applier made, as a Blob, from its path (actions.mjs bundlePath). */
export async function fetchSupportBundle(path, fetchImpl = globalThis.fetch) {
  if (!/^\/api\/support\/[a-f0-9]{8,32}$/.test(String(path))) throw new Error('the receipt names no bundle');
  const response = await fetchImpl(path, {credentials: 'same-origin', cache: 'no-store', headers: {accept: 'application/json'}});
  if (!response.ok) {
    const body = await response.json().catch(() => null);
    throw new Error(isObject(body) && body.error ? body.error : response.status === 404 ? 'the bundle is no longer on the device' : `Bundle download failed (${response.status})`);
  }
  return response.blob();
}

/**
 * Wait for the applier's receipt for one request id: the live path is one
 * process per request, and the web service refuses a new request while the
 * previous one is pending, so the page must not send the next edit before
 * the receipt lands. Resolves with the terminal status; throws with the
 * applier's reason on refused / failed; throws on timeout.
 */
export async function awaitReceipt(id, fetchImpl = globalThis.fetch, {pollMs = 250, timeoutMs = 8000, sleep = ms => new Promise(r => setTimeout(r, ms))} = {}) {
  const deadline = Date.now() + timeoutMs;
  for (;;) {
    const status = await fetchApplyStatus(fetchImpl);
    const current = status.current;
    if (current && current.id === id && APPLY_TERMINAL.has(current.state) && !status.pending) {
      if (current.state !== 'done') throw new Error(current.error || current.state);
      return current;
    }
    if (Date.now() >= deadline) throw new Error(`no receipt for ${id.slice(0, 8)} within ${Math.round(timeoutMs / 1000)} s`);
    await sleep(pollMs);
  }
}

// ------------------------------------------------------------- Status tab

/**
 * The five cards at the top of Status: clock, sample rate, computer, network
 * audio, running preset. Each is {id, label, value, detail, state, stateText}
 * with state 'ok' | 'warn' | 'bad' | ''. A fact the device did not report is
 * said to be unknown; it is never shown as good.
 */
export function statusCards(health) {
  const none = (id, label) => ({id, label, value: 'Not connected', detail: 'No device is answering this page', state: '', stateText: ''});
  const labels = [['clock', 'Clock'], ['rate', 'Sample rate'], ['computer', 'Computer'], ['network', 'Network audio'], ['preset', 'Running']];
  if (!health) return labels.map(([id, label]) => none(id, label));
  const dante = health.stack === 'dante';
  const cards = [];
  const card = (id, label, value, detail, state = '', stateText = '') => cards.push({id, label, value, detail, state, stateText});
  const words = {ok: 'OK', warn: 'Check', bad: 'Problem'};

  if (dante) {
    const clock = clockFact(health.clock, unitState(health, 'statime'));
    // A named leader is the card's line and its ID the tooltip; unnamed, the device's own detail is the line.
    const named = clock.state === 'ok' && clock.value !== LOCKED_UNNAMED;
    card('clock', 'Clock', clock.short, named ? clock.value : clock.state === 'ok' ? (clock.title || 'Following the network clock leader') : clock.value, clock.state, words[clock.state] || '');
    if (named && clock.title && clock.title.toLowerCase() !== clock.value.toLowerCase()) cards[cards.length - 1].title = clock.title;
  } else {
    const ptp = health.ptp?.status;
    card('clock', 'Clock', ptp === 'locked' ? 'Locked' : ptp ? (ptp === 'unavailable' ? 'Unknown' : ptp) : 'Unknown',
      ptp === 'locked' ? `Grandmaster ${health.ptp.gmid || 'unknown'}` : 'The clock state was not reported', ptp === 'locked' ? 'ok' : ptp && ptp !== 'unavailable' ? 'bad' : '', ptp === 'locked' ? 'OK' : '');
  }

  const rate = formatRate(health.audio?.sampleRate);
  card('rate', 'Sample rate', rate ?? 'Unknown', dante ? 'Set from the computer or Dante Controller' : 'Fixed by the running profile', '', '');

  const usb = health.usb, owner = health.owner;
  if (usb && !usb.present) card('computer', 'Computer', 'No USB port', 'The device has no USB connection to offer', 'bad', 'Problem');
  else if (usb?.state === 'configured') {
    const flow = dante && owner?.present
      ? `Sending audio: ${owner.usbOut === 'flow' ? 'yes' : 'no'} · receiving: ${owner.usbBack === 'flow' ? 'yes' : 'no'}`
      : 'Connected over USB';
    card('computer', 'Computer', 'Connected', flow, 'ok', 'OK');
  } else card('computer', 'Computer', usb ? 'Not connected' : 'Unknown', usb ? 'No computer is using the USB port' : 'The USB state was not reported', usb ? 'warn' : '', usb ? 'Check' : '');

  const net = health.network, engine = unitState(health, dante ? 'dante' : 'aes67');
  if (engine && engine !== 'active' && engine !== 'unknown') {
    card('network', 'Network audio', engine === 'activating' ? 'Starting' : 'Stopped', `The ${stackTerms(health).service} is ${serviceLabel(engine)}`, engine === 'activating' ? 'warn' : 'bad', engine === 'activating' ? 'Check' : 'Problem');
  } else if (net && !net.carrier) card('network', 'Network audio', 'Cable unplugged', `${net.interface} has no link`, 'bad', 'Problem');
  else {
    const check = dante ? startCheckFact(health.startCheck) : null;
    const speed = Number.isFinite(net?.speedMbit) ? `${net.speedMbit} Mbit/s` : null;
    const slow = Boolean(net?.carrier) && Number.isFinite(net.speedMbit) && net.speedMbit !== 1000;
    const state = check?.state === 'bad' ? 'bad' : slow || check?.state === 'warn' ? 'warn' : engine === 'active' ? 'ok' : '';
    card('network', 'Network audio', `${dante ? 'Dante' : 'AES67'}${speed ? ` · ${speed}` : ''}`,
      slow ? 'Expected 1000 Mbit/s on this link' : check && check.state ? check.value : `${dante ? health.device?.danteRx ?? 16 : 16} in, ${dante ? health.device?.danteTx ?? 16 : 16} out${dante ? ' · routed in Dante Controller' : ''}`, state, words[state] || '');
  }

  const running = deviceModeLabel(health);
  const stopped = health.mode?.running === false;
  card('preset', 'Running', (running || 'Unknown').replace(/^DSP preset (user|dante)-/, '').replace(/ · not running$/, ''),
    stopped ? 'Audio is not running' : health.profile?.selected === 'direct' ? 'Audio passes through unchanged' : health.profile?.selected ? `On the device as ${health.profile.selected}` : 'The device did not say what it runs',
    stopped ? 'bad' : '', stopped ? 'Problem' : '');
  return cards;
}

/**
 * The three meter rows of Status, each a bank of 16 or null when the tap is
 * missing: what the computer sends, what goes to the network (after the
 * processing), what comes from the network (on its way to the computer).
 */
// A tap is as wide as what it meters: 16 for the computer and the outputs,
// up to 32 for the Dante side of an owner with 32 channels (1 to 32 in all).
export const TAP_MAX_CHANNELS = 32;
const tapBank = tap => Array.isArray(tap?.peakDb) && tap.peakDb.length >= 1 && tap.peakDb.length <= TAP_MAX_CHANNELS
  ? tap.peakDb.map((peak, i) => ({peak, rms: tap.rmsDb?.[i] ?? null, clipped: tap.clipped?.[i] ?? 0}))
  : null;
// A Status row draws sixteen meters (From the network: see wideBank): a wider
// tap shows its first sixteen, a narrower one reads as no signal on the
// channels it lacks.
const statusBank = tap => {
  const bank = tapBank(tap);
  return bank && Array.from({length: 16}, (_, i) => bank[i] ?? {peak: null, rms: null, clipped: 0});
};

/**
 * The two sides a Control Room source can come from, each a bank as wide as
 * its tap or null: {usb, dante}. `usb` is what the computer sends, `dante`
 * what arrives from the network, both before any processing.
 */
export function sourceBanks(meters) {
  const taps = meters?.taps || {};
  return {usb: tapBank(taps['usb-capture']), dante: tapBank(taps['dante-capture'] ?? taps['ravenna-capture'])};
}

/** Per-source gain-reduction readings from /api/meters (`{ [sourceId]: {gateDb, compDb} }`). */
export function sourceGrMap(meters) {
  return (meters && typeof meters.gr === 'object' && meters.gr) ? meters.gr : {};
}

/** The Dante owner's monitor-in tap (after the DSP stage, before the
 *  monitor's level, dim, mute and solo) as a bank, or null: it is written
 *  only while a preset with a monitor section runs. Not a Status row. */
export const preFaderBank = meters => statusBank(meters?.taps?.['monitor-in']);

// The From the network row is as wide as the Dante receive side: sixteen
// meters for a 16-channel tap (or a narrower one), 32 for a 32-channel owner.
const wideBank = tap => {
  const bank = tapBank(tap);
  return bank && Array.from({length: bank.length > 16 ? TAP_MAX_CHANNELS : 16}, (_, i) => bank[i] ?? {peak: null, rms: null, clipped: 0});
};

/** Each row also says how many meters it draws (`channels`): 16, or 32 for a wide Dante receive side. */
export function meterRows(meters, usbWide = false) {
  const taps = meters?.taps || {};
  const row = (id, title, note, bank) => ({id, title, note, bank, channels: bank ? bank.length : 16});
  return [
    row('computer', 'From the computer', usbWide ? 'USB 1–16, before the processing (17–32 pass it direct)' : 'USB, before the processing', statusBank(taps['usb-capture'])),
    row('to-network', 'To the network', 'After the processing: what the outputs carry', wideBank(taps['dante-playback'] ?? taps['ravenna-playback'])),
    row('from-network', 'From the network', 'On its way to the computer, unchanged', wideBank(taps['dante-capture'] ?? taps['ravenna-capture'])),
  ];
}
