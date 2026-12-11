// The change bar: what is pending in the draft, and whether the device plays
// it already or needs a restart to take it. The split is not decided here: it
// is liveState's answer (backend.mjs), which compares the draft's compiled
// shape with the running preset's. This module counts and words it.
import { usbReturnOf, danteOutOf } from './sources.mjs';

const same = (a, b) => JSON.stringify(a) === JSON.stringify(b);

/**
 * How many things differ between two drafts, counted the way a person would:
 * one per output field, one per EQ band, one per send, one per speaker set or
 * headphones touched, one per source field, one per source added or removed.
 * Zero means the drafts are the same preset.
 */
export function countChanges(base, draft) {
  if (!base || !draft) return base === draft ? 0 : 1;
  let n = 0;
  for (const key of ['name', 'headroomDb', 'bassEnabled', 'eqBypass', 'mode', 'source', 'sampleRate']) {
    if (!same(base[key] ?? null, draft[key] ?? null)) n += 1;
  }
  const fields = (a, b) => {
    const keys = new Set([...Object.keys(a || {}), ...Object.keys(b || {})]);
    for (const key of keys) if (key !== 'bands' && !same(a?.[key], b?.[key])) n += 1;
  };
  fields(base.lfe, draft.lfe);
  const rows = (a = [], b = [], each) => { for (let i = 0; i < Math.max(a.length, b.length); i += 1) each(a[i], b[i]); };
  rows(base.inputs, draft.inputs, fields);
  rows(base.outputs, draft.outputs, (a, b) => {
    fields(a, b);
    rows(a?.bands, b?.bands, (x, y) => { if (!same(x, y)) n += 1; });
  });
  rows(base.sends, draft.sends, (a, b) => rows(a, b, (x, y) => { if (!same(x ?? null, y ?? null)) n += 1; }));
  const ids = new Set([...(base.buses || []), ...(draft.buses || [])].map(bus => bus.id));
  for (const id of ids) {
    if (!same((base.buses || []).find(bus => bus.id === id), (draft.buses || []).find(bus => bus.id === id))) n += 1;
  }
  // The io widths, one per field; the USB return and Dante outputs maps are counted by their own entries below.
  const widths = io => { if (!io || typeof io !== 'object') return io; const {usbReturn, danteOut, ...rest} = io; void usbReturn; void danteOut; return rest; };
  fields(widths(base.io), widths(draft.io));
  const sources = sourceChanges(base, draft);
  return n + sources.live + sources.restart + usbReturnChanges(base, draft).live + danteTxChanges(base, draft).live;
}

/**
 * What differs between two drafts' USB return maps (io.usbReturn, the 16
 * channels the computer records): {live, restart, channels}. Every edit is
 * live: the owner follows root's usb-return file while it plays and the
 * compiled artifact never carries the map, so a USB return edit never needs
 * a restart. `channels` lists the USB channels (0-based) that changed. A
 * missing map is the identity (Dante 1–16).
 */
export function usbReturnChanges(base, draft) {
  const a = usbReturnOf(base?.io), b = usbReturnOf(draft?.io);
  const channels = [];
  for (let i = 0; i < Math.max(a.length, b.length); i += 1) if ((a[i] ?? null) !== (b[i] ?? null)) channels.push(i);
  return {live: channels.length, restart: 0, channels};
}

/**
 * What differs between two drafts' Dante outputs maps (io.danteOut, which
 * Dante transmit channel carries each of the 16 outputs): {live, restart: 0, channels}.
 */
export function danteTxChanges(base, draft) {
  const a = danteOutOf(base?.io), b = danteOutOf(draft?.io);
  const channels = [];
  for (let i = 0; i < Math.max(a.length, b.length); i += 1) if ((a[i] ?? null) !== (b[i] ?? null)) channels.push(i);
  return {live: channels.length, restart: 0, channels};
}

// A source's fields that are numbers or words in the compiled artifact, not
// its shape: the engine takes them while it plays.
const SOURCE_LIVE_FIELDS = ['levelDb', 'label'];

/**
 * What differs between two drafts' sources, split by what it costs:
 * {live, restart, kinds}. `live` counts level and name edits, which the
 * engine takes while it plays; `restart` counts everything else: a source
 * added or removed (one each), and a change of where it comes from, its
 * channels, width, layout, map, who it is offered to, or its input strip
 * (one per field). `kinds` lists what was found, for words: 'added',
 * 'removed', or a field name. The order of the sources is their identity's:
 * the same sources in another order is one restart change.
 *
 * `engine` false (a device whose engine takes no sources) makes every change
 * a restart one. This is the split of the sources' own fields only: whether
 * the draft as a whole can go live is still liveState's answer (the compiled
 * shape against the running preset's), which also says no when the running
 * preset was installed before sources existed.
 */
export function sourceChanges(base, draft, {engine = true, stripsEngine = true} = {}) {
  const a = Array.isArray(base?.sources) ? base.sources : [], b = Array.isArray(draft?.sources) ? draft.sources : [];
  const out = {live: 0, restart: 0, kinds: []};
  const note = (kind, live) => { out[live && engine ? 'live' : 'restart'] += 1; if (!out.kinds.includes(kind)) out.kinds.push(kind); };
  const before = new Map(a.map(source => [source.id, source]));
  for (const source of b) {
    const old = before.get(source.id);
    if (!old) { note('added', false); continue; }
    const keys = new Set([...Object.keys(old), ...Object.keys(source)]);
    for (const key of keys) {
      if (key === 'id') continue;
      if (key === 'strip') {
        const sA = old.strip ?? null, sB = source.strip ?? null;
        if (same(sA, sB)) continue;
        // Adding/removing a strip or changing its tap changes artifact shape
        // (restart). Toggling bypass or adjusting gate/EQ/comp params is live!
        if (!sA || !sB) { note('strip', false); continue; }
        if (sA.tap !== sB.tap) { note('strip.tap', false); continue; }
        note('strip.params', Boolean(stripsEngine));
        continue;
      }
      if (!same(old[key] ?? null, source[key] ?? null)) note(key, SOURCE_LIVE_FIELDS.includes(key));
    }
  }
  for (const source of a) if (!b.some(s => s.id === source.id)) note('removed', false);
  const kept = list => list.filter(source => before.has(source.id) && b.some(s => s.id === source.id)).map(source => source.id);
  if (!same(kept(a), kept(b))) note('order', false);
  return out;
}

/** Whether the sources differ in a way the engine cannot take while it plays. */
export const sourcesNeedRestart = (base, draft, options) => sourceChanges(base, draft, options).restart > 0;

const plural = n => `${n} change${n === 1 ? '' : 's'}`;

/**
 * What the bar says and offers.
 *   connected  a device answers
 *   applyAvailable  the device can install and run a preset
 *   live       liveState(health, draftShapeKey), or null when not connected
 *   changes    countChanges(baseline, draft)
 *   fresh      a new preset that was never saved or applied
 *   outage     the stack's words for what a restart costs
 *   running    what the device runs, for the "not running" line
 * Returns {kind, text, detail, buttons}; kind 'none' means nothing to show.
 * Buttons are ids the page maps to actions: discard, keep, save-as, apply, save.
 */
export function changeBar({connected, applyAvailable = true, live, changes, fresh = false, outage = 'audio stops for a few seconds', running = null}) {
  const none = {kind: 'none', text: '', detail: '', buttons: []};
  if (!connected) {
    if (changes) return {kind: 'offline', text: plural(changes), detail: 'in this page only: not connected to a device', buttons: ['discard', 'save']};
    return fresh ? {kind: 'offline', text: 'New preset', detail: 'not saved yet: not connected to a device', buttons: ['save']} : none;
  }
  if (live?.state === 'live') {
    if (changes) return {kind: 'live', text: plural(changes), detail: 'playing now, not saved yet', buttons: ['discard', 'keep', 'save-as']};
    // Nothing differs from what this page last loaded, yet the device plays
    // numbers that are not its saved preset: another page's edits, or this
    // page reloaded mid-edit.
    if (live.previewing) return {kind: 'live', text: 'Unsaved changes', detail: 'are playing on the device, not saved yet', buttons: ['discard', 'keep']};
    return none;
  }
  if (live?.state === 'needs-apply') {
    return changes
      ? {kind: 'restart', text: plural(changes), detail: `not applied: needs a restart, ${outage}`, buttons: ['discard', 'apply', 'save-as']}
      : {kind: 'not-running', text: 'This preset is not running.', detail: `The device runs ${running || 'another one'}. Applying restarts audio: ${outage}`, buttons: ['apply']};
  }
  // Connected, but the device takes no live edits now: it runs without a
  // preset of yours, or cannot apply at all. liveState's reason says which.
  const canApply = Boolean(applyAvailable);
  if (changes) {
    return {kind: 'restart', text: plural(changes), detail: canApply ? `not applied: needs a restart, ${outage}` : `not applied. ${live?.reason || ''}`.trim(),
      buttons: canApply ? ['discard', 'apply', 'save-as'] : ['discard', 'save']};
  }
  if (canApply) return {kind: 'not-running', text: 'This preset is not running.', detail: `The device runs ${running || 'without one'}. Applying restarts audio: ${outage}`, buttons: ['apply']};
  return fresh ? {kind: 'offline', text: 'New preset', detail: `not saved yet. ${live?.reason || ''}`.trim(), buttons: ['save']} : none;
}
