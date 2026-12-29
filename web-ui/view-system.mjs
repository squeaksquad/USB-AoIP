// System: what the device is and how it is doing, the display setting, the
// actions (restarts, support bundle, password, reboot, shut down), the presets
// on the device, the last change made to it, and its logs.
import { esc, pressed, disabledAttr, options } from './ui.mjs';
import { actionCards } from './actions.mjs';
import { START_RULES, dbWords } from './monitor.mjs';

/** The live facts. Rebuilt on each health poll; holds no input. */
export function devicePanel(S) {
  return `<section class="panel" id="device-panel" aria-label="Device"><div class="row-head"><strong class="title">Device</strong><span class="muted">${S.connected ? `Read from the device at ${esc(S.generated || 'an unknown time')}` : 'Not connected'}</span></div>
    <dl class="facts">${S.facts.map(row => `<div><dt>${esc(row.label)}</dt><dd class="fact-${row.state || 'plain'}"${row.title ? ` title="${esc(row.title)}"` : ''}>${esc(row.value)}</dd></div>`).join('')}</dl></section>`;
}

export function presetsPanel(S) {
  const {fixed, presets, installedCount = 0, cap = null} = S.presetRows, busy = S.busy;
  const run = (kind, name, can) => can ? `<button type="button" data-act="preset-run" data-v="${kind};${esc(name)}" ${disabledAttr(busy)}>Run it</button>` : '';
  const statusTag = p => p.running ? '<span class="tag on">Running</span>'
    : p.status === 'installed' ? '<span class="tag">Installed</span>'
    : p.status === 'installed-only' ? '<span class="tag">Installed only</span>'
    : '<span class="tag">Saved</span>';
  const fixedRows = fixed.map(p => `<div class="preset-row ${p.running ? 'is-running' : ''}"><span><strong>${esc(p.title)}</strong> ${p.running ? '<span class="tag on">Running</span>' : ''} <span class="muted">${esc(p.note)}</span></span>
    <div class="toolbar">${run('profile', p.name, p.canRun)}</div></div>`).join('');
  const rows = presets.map(p => `<div class="preset-row ${p.running ? 'is-running' : ''}"><span><strong>${esc(p.name)}</strong> ${statusTag(p)} ${p.name === S.editing ? '<span class="tag">Open in Processor</span>' : ''} <span class="muted">${esc(p.running ? '' : p.note)}</span></span>
    <div class="toolbar">${run('preset', p.name, p.canRun)}
      ${p.canEdit ? `<button type="button" data-act="preset-open" data-v="${esc(p.name)}" aria-label="Open ${esc(p.name)} in the Processor">Open</button>` : ''}
      ${p.canEdit || p.canRemove || p.canUninstall ? `<details class="menu" data-menu="${esc(p.name)}"><summary aria-label="More for ${esc(p.name)}">More</summary><div class="menu-items">
        ${p.canRename ? `<button type="button" data-act="preset-rename" data-v="${esc(p.name)}" ${disabledAttr(busy)}>Rename</button>` : ''}
        ${p.canEdit ? `<button type="button" data-act="preset-duplicate" data-v="${esc(p.name)}">Duplicate</button>
        <button type="button" data-act="preset-export" data-v="${esc(p.name)}">Export</button>` : ''}
        ${p.canUninstall ? `<button type="button" data-act="preset-uninstall" data-v="${esc(p.name)}" ${disabledAttr(busy)}>Uninstall from device</button>` : ''}
        ${p.canRemove ? `<button type="button" data-act="preset-remove" data-v="${esc(p.name)}" ${disabledAttr(busy)}>Delete</button>` : ''}</div></details>` : ''}</div></div>`).join('');
  const slotBadge = S.connected && Number.isInteger(cap) ? `<span class="tag">${installedCount} of ${cap} installed</span> ` : '';
  return `<section class="panel" id="presets-panel" aria-label="Presets on the device">
    <div class="row-head"><div><strong class="title">${S.connected ? 'Presets on the device' : 'Presets in this browser'}</strong> ${slotBadge}<span class="muted">${S.connected ? `Running a preset restarts audio: ${esc(S.outage)}.` : 'Not connected: these are kept in this browser and cannot run.'}</span></div>
      <label class="file-pick">Import a preset file…<input type="file" id="preset-import" accept=".json,application/json"></label></div>
    ${S.applyReason ? `<p class="banner note">${esc(S.applyReason)}</p>` : ''}
    ${fixedRows}${rows || '<p class="muted">No presets yet. Make one in the Processor and apply or save it.</p>'}</section>`;
}

/** The last thing the device was asked to do, from the applier's own receipt. */
export function lastChangePanel(S) {
  const steps = S.applySteps || [];
  return `<section class="panel" id="change-panel" aria-label="Last change"><div class="row-head"><strong class="title">Last change to the device</strong></div>
    <p role="status">${esc(S.applyLine)}</p>
    ${steps.length ? `<ol class="steps">${steps.map(step => `<li class="${step.ok ? '' : 'warn-text'}"><strong>${esc(step.label)}</strong>${step.detail ? ` <span class="muted">${esc(step.detail)}</span>` : ''}</li>`).join('')}</ol>` : ''}</section>`;
}

/**
 * Restart audio or the clock, the support bundle, the page password, reboot,
 * shut down: the ones the device lists (S.actions), in that order. Not
 * connected, or nothing listed: no panel.
 */
export function actionsPanel(S) {
  const cards = S.connected ? actionCards(S.actions, {outage: S.outage}) : [];
  if (!cards.length) return '';
  const note = S.actionNote;
  const off = S.busy || S.shutdownRequested || S.rebootRequested;
  const label = card => card.kind === 'shutdown' && S.shutdownRequested ? 'Shutting down…' : card.kind === 'reboot' && S.rebootRequested ? 'Rebooting…' : card.label;
  return `<section class="panel" id="actions-panel" aria-label="Actions"><div class="row-head"><strong class="title">Actions</strong><span role="status" class="action-note${note ? ` tone-${esc(note.tone)}` : ''}">${esc(note?.text || '')}</span></div>
    <div class="action-cards">${cards.map(card => `<div class="action-card"><span class="muted">${esc(card.text)}</span>
      <button type="button" class="${card.tone === 'danger' ? 'danger' : card.tone === 'caution' ? 'caution' : ''}" data-act="sys-action" data-v="${esc(card.kind)}" ${disabledAttr(off)}>${esc(label(card))}</button></div>`).join('')}</div></section>`;
}

/**
 * Level safety (phase 3): the knobs' maximum, the level after power-up and
 * the reference lock, root's and asked of the applier. Drawn only when the
 * device takes the monitor-limits kind (S.safety set) and its limits are
 * known. S.safety = {limits, notes, note, busy}.
 */
export function safetyPanel(S) {
  const sf = S.safety;
  if (!S.connected || !sf?.limits) return '';
  const l = sf.limits, off = sf.busy;
  return `<section class="panel" id="safety-panel" aria-label="Level safety">
    <div class="row-head"><div><strong class="title">Level safety</strong> <span class="muted">Limits on the Control Room knobs. They are kept on the device and are not part of a preset.</span></div>
      <span role="status" class="action-note${sf.note ? ` tone-${esc(sf.note.tone)}` : ''}">${esc(sf.note?.text || '')}</span></div>
    <div class="safety-grid">
      <label class="stack">Loudest the knobs can go
        <input type="text" inputmode="text" class="safety-num" data-m="sf-max" value="${esc(dbWords(l.maxDb))}" aria-label="Loudest the knobs can go, in dB, from −30 to 0" ${disabledAttr(off)}>
        <span class="muted">${esc(sf.notes.maxNote)}</span></label>
      ${sf.sources ? `<label class="stack">Loudest a source trim or cue can go
        <input type="text" inputmode="text" class="safety-num" data-m="sf-src-max" value="${esc(dbWords(l.srcMaxDb))}" aria-label="Loudest a source trim or a headphone cue can go, in dB, from 0 to +12" ${disabledAttr(off)}>
        <span class="muted">${esc(sf.notes.srcMaxNote)}</span></label>` : ''}
      <div class="stack" role="group" aria-label="Level after power-up">Level when the device powers up
        <div class="toolbar">${START_RULES.map(([v, label]) => `<button type="button" data-act="sf-start" data-v="${v}" ${pressed(l.start === v)} ${disabledAttr(off)}>${esc(label)}</button>`).join('')}
          ${l.start === 'fixed' ? `<input type="text" inputmode="text" class="safety-num" data-m="sf-start-db" value="${esc(dbWords(l.startDb))}" aria-label="Fixed level after power-up, in dB" ${disabledAttr(off)}>` : ''}</div>
        <span class="muted">${esc(sf.notes.startNote)}</span></div>
      <div class="stack">Reference level
        <button type="button" class="toggle safety-lock" data-act="sf-lock" ${pressed(l.lock)} ${disabledAttr(off)}>${l.lock ? 'Locked' : 'Not locked'}</button>
        <span class="muted">${esc(sf.notes.lockNote)}</span></div>
    </div></section>`;
}

const PTP_MODES = [
  ['software', 'Software'],
  ['auto', 'Auto'],
  ['hardware', 'Hardware'],
];

/**
 * PTP packet timestamping mode (software | auto | hardware): drawn only on a
 * Dante unit whose service reports clock.timestamps.changeable. Disables
 * Hardware when the audio interface has no PTP hardware clock.
 */
export function clockTimestampsPanel(S) {
  const ts = S.ptpTimestamps;
  if (!S.connected || !ts?.changeable) return '';
  const off = Boolean(ts.busy);
  const iface = ts.interface || 'eth0';
  const hwNote = ts.hardwareAvailable
    ? `${iface} has a hardware PTP clock. Hardware timestamps reduce clock jitter; changing the mode restarts the clock and audio (${S.outage}).`
    : `${iface} has no hardware PTP clock on this board, so Hardware mode is unavailable. Auto falls back to software timestamps.`;
  return `<section class="panel" id="clock-timestamps-panel" aria-label="Clock timestamps">
    <div class="row-head split"><div><strong class="title">Clock timestamps</strong> <span class="muted">${esc(hwNote)}</span></div>
      <span role="status" class="action-note${ts.note ? ` tone-${esc(ts.note.tone)}` : ''}">${esc(ts.note?.text || '')}</span></div>
    <div class="toolbar" role="group" aria-label="PTP timestamp mode">${PTP_MODES.map(([v, label]) =>
      `<button type="button" data-act="ptp-ts" data-v="${v}" ${pressed(ts.mode === v)} ${disabledAttr(off || (v === 'hardware' && !ts.hardwareAvailable))}>${esc(label)}</button>`
    ).join('')}</div></section>`;
}

/**
 * The operator's sample-rate switcher: drawn on a Dante unit whose service
 * offers more than one rate and can apply (S.sampleRate set by app.mjs). The
 * running rate is pressed; every button is off while a change is under way.
 * S.sampleRate = {rates, rate, busy, note, follow}; follow is health's danteFollow
 * ({available, on, reason}), null from a service older than 1.24.0.
 */
export function sampleRatePanel(S) {
  const sr = S.sampleRate;
  if (!S.connected || !sr || !Array.isArray(sr.rates) || sr.rates.length < 2) return '';
  const label = rate => `${Number((rate / 1000).toFixed(1))} kHz`;
  const f = sr.follow;
  const follow = !f ? '' : `<div class="row-head split"><div><strong class="title">Dante devices follow</strong> <span class="muted">${f.available
    ? 'When on, the Pi sets the managed Dante devices after a rate change from the Mac’s USB-AoIP or this page. Turn it off while Dante Switcher runs on the Mac: only one may control the rate.'
    : esc(f.reason || 'Rate control is not set up on this device.')}</span></div>
      <button type="button" class="toggle" data-act="dante-follow" ${pressed(f.on)} ${disabledAttr(!f.available || Boolean(sr.busy))}>${f.on ? 'Follow: on' : 'Follow: off'}</button></div>`;
  return `<section class="panel" id="sample-rate-panel" aria-label="Sample rate">
    <div class="row-head split"><div><strong class="title">Sample rate</strong> <span class="muted">Switching restarts audio (${esc(S.outage)}) and asks the Mac’s USB-AoIP to follow, and the Dante devices too when Follow is on.</span></div>
      <span role="status" class="action-note${sr.note ? ` tone-${esc(sr.note.tone)}` : ''}">${esc(sr.note?.text || '')}</span></div>
    <div class="toolbar" role="group" aria-label="Sample rate">${sr.rates.map(rate =>
      `<button type="button" data-act="sample-rate" data-v="${rate}" ${pressed(sr.rate === rate)} ${disabledAttr(Boolean(sr.busy))}>${esc(label(rate))}</button>`
    ).join('')}</div>${follow}</section>`;
}

export function systemView(S) {
  return `${devicePanel(S)}
    ${sampleRatePanel(S)}
    ${S.connected && S.dante ? '<section class="panel" id="discovery-panel" aria-label="Dante network"><div class="row-head"><strong class="title">Dante network</strong><button type="button">Scan network</button></div><div role="status" class="muted">Check device sample rates and the PTP leader’s word clock. A scan takes four seconds and leaves audio settings unchanged.</div><div class="rate-control"></div></section>' : ''}
    <section class="panel" aria-label="Display"><div class="row-head split"><div><strong class="title">Display</strong> <span class="muted">Larger controls suit a tablet or touch screen; the page gets taller. This is remembered in this browser only.</span></div>
      <button type="button" class="toggle" data-act="big-toggle" ${pressed(S.big)}>${S.big ? 'Larger controls: on' : 'Larger controls: off'}</button></div></section>
    ${S.connected ? '<section class="panel" id="grid-panel" aria-label="Grid VSN1R"><div class="row-head split"><div><strong class="title">Grid VSN1R</strong> <span class="muted">USB MIDI monitor controller (MIO profile).</span></div><span class="muted">Loading settings…</span></div></section>' : ''}
    ${safetyPanel(S)}
    ${clockTimestampsPanel(S)}
    ${actionsPanel(S)}
    ${presetsPanel(S)}
    ${S.connected ? lastChangePanel(S) : ''}
    <section class="panel" aria-label="Logs"><div class="row-head"><strong class="title">Service logs</strong>
      <div class="toolbar"><label class="inline">Service <select id="log-service">${options(S.logServices, S.logService)}</select></label>
        <label class="inline">Find <input type="search" id="log-filter" data-k="log-filter" value="${esc(S.logQuery)}" placeholder="Text to find"></label>
        <button type="button" data-act="log-refresh" ${disabledAttr(!S.connected || S.logBusy)}>${S.logBusy ? 'Reading…' : 'Read the last 200 lines'}</button>
        <button type="button" data-act="log-copy" ${disabledAttr(!S.logText)}>Copy</button></div></div>
      <div class="log-view" tabindex="0" role="region" aria-label="Service log"><pre id="log-output">${esc(S.logShown)}</pre></div>
      <p class="muted" id="log-count" role="status">${esc(S.logCount)}</p></section>`;
}

function gridResolveSlots(saved, rows, count) {
  return Array.from({length: count}, (_, i) => (saved?.length ? saved[i] : rows[i]?.id) || null);
}

function gridDuplicates(values) {
  const seen = new Set(), dup = new Set();
  for (const id of values) {
    if (!id) continue;
    if (seen.has(id)) dup.add(id);
    seen.add(id);
  }
  return dup;
}

/** Pure: the Grid VSN1R hardware layout (2x4 key deck + rotary knob) and controls. */
export function gridPanelBody(settings, monitor, ui = {}) {
  const sources = monitor?.topology?.sources || [];
  const outputs = (monitor?.topology?.sets || []).filter(row => row.kind === 'speakers');
  const savedSources = Array.isArray(settings?.sources) ? settings.sources : [];
  const savedOutputs = Array.isArray(settings?.outputs) ? settings.outputs : [];
  const enabled = Boolean(settings?.enabled);
  const busy = Boolean(ui.busy);
  const draftSources = ui.sources ?? gridResolveSlots(savedSources, sources, 4);
  const draftOutputs = ui.outputs ?? gridResolveSlots(savedOutputs, outputs, 3);
  const srcDup = gridDuplicates(draftSources);
  const outDup = gridDuplicates(draftOutputs);
  const hasDup = srcDup.size > 0 || outDup.size > 0;
  const isCustom = savedSources.length > 0 || savedOutputs.length > 0;
  const dirty = Boolean(ui.dirty);

  const renderKey = (group, rows, values, dupSet, i, keyNum, roleLabel) => {
    const selected = values[i] || '';
    const liveIds = new Set(rows.map(row => row.id));
    const choices = new Map(rows.map(row => [row.id, row.label || row.id]));
    for (const id of [...(group === 'sources' ? savedSources : savedOutputs), ...values]) {
      if (id && !choices.has(id)) choices.set(id, `${id} (unavailable)`);
    }
    const isDup = Boolean(selected && dupSet.has(selected));
    const isMissing = Boolean(selected && !liveIds.has(selected));
    const cls = ['grid-key', !selected ? 'is-unused' : '', isDup ? 'is-dup' : '', isMissing ? 'is-missing' : ''].filter(Boolean).join(' ');
    const badge = isDup ? '<span class="tag grid-tag-bad">Duplicate</span>'
      : isMissing ? '<span class="tag grid-tag-warn">Unavailable</span>' : '';
    return `<label class="${cls}"><span class="grid-key-head"><span class="grid-key-num">${keyNum}</span><span class="grid-key-role">${esc(roleLabel)} ${i + 1}</span>${badge}</span>
      <select name="${group}" data-slot="${i}" aria-label="Key ${keyNum}: ${esc(roleLabel)} ${i + 1}" ${disabledAttr(busy)}><option value="">Unused</option>
        ${[...choices].map(([id, label]) => `<option value="${esc(id)}" ${selected === id ? 'selected' : ''}>${esc(label)}</option>`).join('')}</select></label>`;
  };

  const note = ui.note
    || (hasDup ? {text: 'Assign each item to only one button.', tone: 'bad'}
      : dirty ? {text: 'Unsaved key assignments', tone: 'warn'}
      : isCustom ? {text: 'Custom assignments', tone: 'muted'}
      : {text: 'Using preset order', tone: 'muted'});

  return `<div class="row-head split">
      <div><strong class="title">Grid VSN1R</strong> <span class="muted">USB MIDI monitor controller (MIO profile). Changes apply immediately without restarting audio.</span></div>
      <button type="button" class="toggle" data-grid="enabled" ${pressed(enabled)} ${disabledAttr(busy)}>${enabled ? 'USB MIDI: on' : 'USB MIDI: off'}</button>
    </div>
    <div class="grid-surface${enabled ? '' : ' is-off'}">
      <div class="grid-deck">
        <div class="grid-group">
          <span class="overline">Top row · Sources</span>
          <div class="grid-row">${Array.from({length: 4}, (_, i) => renderKey('sources', sources, draftSources, srcDup, i, i + 1, 'Source')).join('')}</div>
        </div>
        <div class="grid-group">
          <span class="overline">Bottom row · Speakers &amp; Dim</span>
          <div class="grid-row">
            ${Array.from({length: 3}, (_, i) => renderKey('outputs', outputs, draftOutputs, outDup, i, i + 5, 'Output')).join('')}
            <div class="grid-key is-fixed">
              <span class="grid-key-head"><span class="grid-key-num">8</span><span class="grid-key-role">Dim</span><span class="tag">Fixed</span></span>
              <div class="grid-fixed-val">Toggle dim</div>
            </div>
          </div>
        </div>
      </div>
      <div class="grid-knob-card">
        <span class="overline">Rotary knob</span>
        <div class="grid-dial" aria-hidden="true"><span class="grid-dial-ptr"></span></div>
        <dl class="grid-knob-map">
          <div><dt>Turn</dt><dd>Level (−96 to 0 dB)</dd></div>
          <div><dt>Press</dt><dd>Toggle mute</dd></div>
        </dl>
        <span class="muted grid-knob-note">Controls active speakers. Headphones stay independent.</span>
      </div>
    </div>
    <div class="grid-foot">
      <div class="toolbar">
        <button type="button" class="${dirty && !hasDup ? 'primary' : ''}" data-grid="save" ${disabledAttr(busy || hasDup)}>Save assignments</button>
        <button type="button" data-grid="auto" ${disabledAttr(busy || (!isCustom && !dirty))}>Use preset order</button>
      </div>
      <span role="status" class="action-note${note.tone ? ` tone-${esc(note.tone)}` : ''}">${esc(note.text)}</span>
    </div>`;
}

export async function loadGrid(panel) {
  if (!panel) return;
  try {
    const [settings, monitor] = await Promise.all(['/api/grid', '/api/monitor'].map(async path => {
      const response = await fetch(path, {cache: 'no-store'});
      if (!response.ok) throw new Error('Grid settings unavailable');
      return response.json();
    }));
    const sources = monitor.topology?.sources || [];
    const outputs = (monitor.topology?.sets || []).filter(row => row.kind === 'speakers');
    let saved = {enabled: Boolean(settings.enabled), sources: [...(settings.sources || [])], outputs: [...(settings.outputs || [])]};
    let draft = {sources: gridResolveSlots(saved.sources, sources, 4), outputs: gridResolveSlots(saved.outputs, outputs, 3)};
    let busy = false, note = null;

    const same = (a, b) => a.length === b.length && a.every((v, i) => v === b[i]);
    const isDirty = () => !same(draft.sources, gridResolveSlots(saved.sources, sources, 4))
      || !same(draft.outputs, gridResolveSlots(saved.outputs, outputs, 3));

    const draw = () => {
      const active = document.activeElement;
      const focusSel = panel.contains(active)
        ? (active.matches('select[name][data-slot]') ? `select[name="${active.name}"][data-slot="${active.dataset.slot}"]`
          : active.matches('button[data-grid]') ? `button[data-grid="${active.dataset.grid}"]` : null)
        : null;
      panel.innerHTML = gridPanelBody(saved, monitor, {sources: draft.sources, outputs: draft.outputs, dirty: isDirty(), busy, note});
      if (focusSel) panel.querySelector(focusSel)?.focus();
    };

    const postGrid = async (body, onSuccess) => {
      busy = true;
      note = {text: 'Saving…', tone: 'busy'};
      draw();
      try {
        const response = await fetch('/api/grid', {method: 'POST', headers: {'Content-Type': 'application/json', 'X-USB-AoIP': '1'}, body: JSON.stringify(body)});
        if (!response.ok) {
          const data = await response.json().catch(() => ({}));
          throw new Error(data.error || 'Could not save Grid settings');
        }
        onSuccess();
      } catch (err) {
        note = {text: err.message, tone: 'bad'};
      } finally {
        busy = false;
        draw();
      }
    };

    panel.onchange = event => {
      const select = event.target;
      if (!select.matches('select[name][data-slot]')) return;
      const slot = Number(select.dataset.slot);
      if (select.name === 'sources' || select.name === 'outputs') {
        draft[select.name][slot] = select.value || null;
        note = null;
        draw();
      }
    };

    panel.onclick = async event => {
      const button = event.target.closest('button[data-grid]');
      if (!button || busy) return;
      const action = button.dataset.grid;
      if (action === 'enabled') {
        const nextEnabled = !saved.enabled;
        await postGrid({enabled: nextEnabled, sources: saved.sources, outputs: saved.outputs}, () => {
          saved = {...saved, enabled: nextEnabled};
          note = {text: nextEnabled ? 'USB MIDI control enabled' : 'USB MIDI control disabled', tone: ''};
        });
      } else if (action === 'save') {
        if (gridDuplicates(draft.sources).size || gridDuplicates(draft.outputs).size) return;
        const nextSources = [...draft.sources], nextOutputs = [...draft.outputs];
        await postGrid({enabled: saved.enabled, sources: nextSources, outputs: nextOutputs}, () => {
          saved = {...saved, sources: nextSources, outputs: nextOutputs};
          note = {text: 'Assignments saved', tone: ''};
        });
      } else if (action === 'auto') {
        await postGrid({enabled: saved.enabled, sources: [], outputs: []}, () => {
          saved = {...saved, sources: [], outputs: []};
          draft = {sources: gridResolveSlots([], sources, 4), outputs: gridResolveSlots([], outputs, 3)};
          note = {text: 'Using preset order', tone: ''};
        });
      }
    };

    draw();
  } catch (err) {
    panel.innerHTML = `<div class="row-head split"><div><strong class="title">Grid VSN1R</strong> <span class="muted">USB MIDI monitor controller (MIO profile).</span></div><span class="tag">Unavailable</span></div>
      <p class="muted">${esc(err.message || 'Grid settings unavailable')}</p>`;
  }
}

// Operator-triggered snapshot. Health refreshes must never initiate scans.
export function discoveryResults(scan) {
  const when = new Date(scan.scannedAt).toLocaleTimeString();
  const count = scan.devices.length;
  if (!count) return `<p class="muted">No Dante heartbeats detected at ${esc(when)}. Check the audio network connection and scan again.</p>`;
  const summary = {agree: 'Sample rates match', mixed: 'Sample rates differ', unknown: 'Rate comparison unavailable'}[scan.rateAgreement];
  // Dante-clock mode (rate control enabled): the leader runs from PTP and
  // external word clock is not used, so its lock state is not a fault.
  const danteClock = !!scan.rateControl?.enabled;
  const rows = scan.devices.map(device => {
    const leader = scan.leader === device.id;
    const rate = device.rate ? esc(device.rate / 1000) + ' kHz' : 'Rate unknown';
    const lock = danteClock ? undefined : device.clock?.locked;
    const clock = danteClock ? (leader ? 'Dante clock (word clock not used)' : '') :
      lock === true ? 'Word clock locked' : lock === false ? 'Word clock unlocked' :
      leader ? ({failed: 'Clock request failed', 'no-match': 'Clock request skipped'}[scan.clockQuery] || 'Word clock unknown') : '';
    return `<div><dt><strong>${esc(device.name || device.id)}</strong>
      ${device.local ? '<span class="tag">This Pi</span>' : ''}${leader ? '<span class="tag on">PTP leader</span>' : ''}
      <br>${esc(device.ip)}</dt><dd><strong>${rate}</strong>
      ${clock ? `<br><span class="${lock === false ? 'warn-text' : 'muted'}">${clock}</span>` : ''}</dd></div>`;
  }).join('');
  const missing = !scan.leader || !scan.devices.some(d => d.id === scan.leader);
  return `<p class="${scan.rateAgreement === 'mixed' ? 'warn-text' : 'muted'}">${count} device${count === 1 ? '' : 's'} · ${summary} · Scanned at ${esc(when)}</p>
    <dl class="facts">${rows}</dl>${missing ? '<p class="muted">No PTP leader matched this scan.</p>' : ''}`;
}

export const PREVIEW_RATES = [44100, 48000, 88200, 96000];
const syncSuccess = result => ['verified', 'unchanged'].includes(result.status);
const khz = rate => rate ? `${rate / 1000} kHz` : 'Rate unknown';

/** Pure: what a rate sync would do. The Pi's own rate (the Mac's, over USB)
 *  is the real target; `preview` is a hypothetical rate that is never sent. */
export function ratePlan(scan, preview = null) {
  const rc = scan.rateControl || {enabled: false, follow: false, managed: [], reason: ''};
  const managedIds = new Set(rc.managed || []);
  const previewAll = !rc.enabled && !managedIds.size;
  const local = scan.devices.find(d => d.local);
  const actual = local?.rate || null;
  const target = preview || actual;
  const rows = [...scan.devices]
    .sort((a, b) => (b.id === scan.leader) - (a.id === scan.leader))
    .map(device => {
      const managed = !device.local && managedIds.has(device.id);
      const matches = !!target && device.rate === target;
      const action = device.local ? 'source' : !managed && !previewAll ? 'excluded' : matches ? 'matches' : 'change';
      return {device, leader: device.id === scan.leader, managed, action};
    });
  const devices = (rc.managed || []).filter(id => id !== local?.id);
  return {rc, actual, target, preview: !!preview, rows, devices,
    changes: rows.filter(r => r.action === 'change').length,
    canSync: !!rc.enabled && PREVIEW_RATES.includes(actual) && !!scan.leader &&
      devices[0] === scan.leader && devices.length === managedIds.size &&
      scan.devices.filter(d => d.local).length === 1 &&
      devices.every(id => scan.devices.filter(d => d.id === id && PREVIEW_RATES.includes(d.rate)).length === 1)};
}

export function rateControlPanel(scan, ui = {}) {
  const plan = ratePlan(scan, ui.preview);
  const {rc} = plan;
  const label = {source: 'Rate source', matches: 'Already matching', change: `Changes to ${khz(plan.target)}`, excluded: 'Excluded, not managed'};
  const result = id => ui.results?.find(r => r.id === id);
  const rows = plan.rows.map(({device, leader, managed, action}) => {
    const res = result(device.id);
    return `<div><dt><strong>${esc(device.name || device.id)}</strong>
      ${leader ? '<span class="tag on">Leader</span>' : '<span class="tag">Follower</span>'}${device.local ? '<span class="tag">This Pi</span>' : managed ? '<span class="tag">Managed</span>' : ''}</dt>
      <dd>${khz(device.rate)} · <span class="${action === 'change' ? '' : 'muted'}">${label[action]}</span>
      ${res ? `<br><span class="${syncSuccess(res) ? 'muted' : 'warn-text'}">Sync: ${esc(res.status)}${res.rate ? ', ' + esc(khz(res.rate)) : ''}</span>` : ''}</dd></div>`;
  }).join('');
  const choices = `<option value="">Pi’s rate${plan.actual ? ' (' + khz(plan.actual) + ')' : ''}</option>` +
    PREVIEW_RATES.map(r => `<option value="${r}" ${ui.preview === r ? 'selected' : ''}>${khz(r)}</option>`).join('');
  const state = rc.enabled
    ? `<p class="muted">The Pi follows the Mac over USB. Follow: ${rc.follow ? 'on' : 'off'} when scanned (change it under Sample rate).</p>`
    : `<p class="warn-text">Rate control is off${rc.reason ? '. ' + esc(rc.reason) : ''}${!rc.managed?.length ? ' The preview includes all remote devices.' : ''}</p>`;
  let action = '';
  if (plan.preview) action = '<p class="muted">Preview only. A hypothetical rate is never sent.</p>';
  else if (rc.enabled && !plan.canSync) action = `<p class="muted">${plan.actual ? 'Check the configured leader and managed devices, then scan again.' : 'Scan again to check the Pi’s rate.'}</p>`;
  else if (rc.enabled && ui.confirming) action = `<div class="inline-panel"><span>Set ${plan.devices.length} managed device${plan.devices.length === 1 ? '' : 's'} to ${khz(plan.actual)}? Audio may stop. Switching rate bands can change channel counts and routing.</span>
      <div class="toolbar"><button type="button" data-rate="confirm" ${ui.busy ? 'disabled' : ''}>Sync to ${khz(plan.actual)}</button><button type="button" data-rate="cancel" ${ui.busy ? 'disabled' : ''}>Cancel</button></div></div>`;
  else if (rc.enabled) action = `<div class="toolbar"><button type="button" data-rate="sync">Sync now…</button><span class="muted">${plan.changes ? plan.changes + ' to change' : 'All managed devices match'}</span></div>`;
  const message = ui.message ? `<p class="${ui.error ? 'warn-text' : 'muted'}" role="status">${esc(ui.message)}</p>` : '';
  return `<div class="row-head"><strong class="title">Rate control</strong><label class="inline">Preview <select data-rate="preview" ${ui.busy ? 'disabled' : ''}>${choices}</select></label></div>
    ${state}<dl class="facts">${rows}</dl>${action}${message}`;
}

export function bindDiscovery(panel) {
  if (!panel) return;
  const button = panel.querySelector('.row-head button');
  const output = panel.querySelector('[role=status]');
  const rateBox = panel.querySelector('.rate-control');
  let scan = null, ui = {};
  const draw = () => { rateBox.innerHTML = scan ? rateControlPanel(scan, ui) : ''; };
  rateBox.onchange = event => {
    if (event.target.dataset.rate !== 'preview') return;
    ui = {preview: Number(event.target.value) || null};
    draw();
  };
  rateBox.onclick = async event => {
    const act = event.target.dataset?.rate;
    if (act === 'sync') { ui = {...ui, confirming: true, message: '', results: null}; draw(); }
    else if (act === 'cancel') { ui = {...ui, confirming: false}; draw(); }
    else if (act === 'confirm') {
      const plan = ratePlan(scan);  // never the preview: only the Pi's actual rate is sent
      if (!plan.canSync || ui.preview || !ui.confirming || ui.busy) return;
      button.disabled = true;
      ui = {...ui, busy: true, message: `Setting managed devices to ${khz(plan.actual)}…`, error: false};
      draw();
      try {
        const response = await fetch('/api/dante/sync', {method: 'POST', headers: {'Content-Type': 'application/json', 'X-USB-AoIP': '1'},
          body: JSON.stringify({rate: plan.actual, leader: scan.leader, devices: plan.devices})});
        const data = await response.json().catch(() => ({}));
        const results = Array.isArray(data.results) ? data.results : null;
        const failed = (results || []).filter(r => !syncSuccess(r)).length;
        const ok = response.ok && data.ok;
        ui = {results, error: !ok || failed > 0, message: ok && !failed ? 'Rates verified. Scan again to refresh the snapshot.'
          : (data.error || (failed ? `${failed} device${failed === 1 ? '' : 's'} did not change.` : 'Sync failed')) + (results?.length ? ' Results are shown per device.' : '')};
      } catch (error) {
        ui = {error: true, message: error.message};
      }
      button.disabled = false;
      draw();
    }
  };
  button.onclick = async () => {
    button.disabled = true;
    scan = null; ui = {}; draw();
    output.textContent = 'Listening for Dante devices and checking the leader’s clock…';
    try {
      const response = await fetch('/api/dante/discover', {method: 'POST', headers: {'Content-Type': 'application/json', 'X-USB-AoIP': '1'}, body: '{}'});
      const data = await response.json();
      if (!response.ok || !data.ok) throw new Error(data.error || 'Network scan failed');
      output.innerHTML = discoveryResults(data);
      if (data.devices.length) { scan = data; draw(); }
    } catch (error) {
      output.textContent = error.message;
    } finally {
      button.disabled = false;
    }
  };
}
