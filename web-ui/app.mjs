// The page: Status, Control Room, Processor, System (docs/web/REDESIGN-2026-11.md,
// phases 1 to 3). For a browser the device let in without a login (its
// --open-monitor; role.mjs), the Control Room alone.
// This file owns the state, the events and everything that talks to the
// device. The tabs are drawn by the view-*.mjs modules, which are pure
// (state in, HTML out); the testable logic is in the modules beside them.
import { CHANNELS, createConfig, validateConfig, readPreset, setOutputRole, eqTrigTable, bandCurve } from './model.mjs';
import { LAYOUTS, applyLayout, swapOutputs, applyCrossover, dragEqBand, EQ_RANGE_DB, blankConfig } from './workflows.mjs';
import { resetBand } from './reset-band.mjs';
import { getBus, applyBusLayout, setHeadphoneMode, setHeadphonePair, setHeadphoneMatrix, createHeadphoneBus, removeBus, setBusEqLink, setBusOutputs, speakerGroupSourceIds, addSpeakerSet, speakerSetSize, subShareChoices } from './buses.mjs';
import { resetEq, setEqBypass, mirrorLinkedEq, exportEq, importEq } from './eq-tools.mjs';
import { polarityNote } from './crossover-notes.mjs';
import { readHealth, onAccessProblem, pageNotices, pillState, meterAbsence, deviceModeLabel, formatRate, deviceName, fetchLogs, systemFacts, browserStore, piStore, POLL_MS, requestProfile, fetchApplyStatus, applyFinished, applyLine, applyStepLabel, profileChoices, APPLY_POLL_MS, compileDraft, compileOtherRates, runningRate, monitorEngine, presetSummary, requestPreset, removePreset, userPresets, userPresetCap, fetchMeters, METER_POLL_MS, liveState, requestLive, requestCommit, awaitReceipt, requestShutdown, requestReboot, requestRestartAudio, requestRestartClock, requestPtpTimestamps, requestRate, requestDanteFollow, offeredRates, requestBundle, requestPassword, fetchSupportBundle, stackTerms, statusCards, meterRows, TAP_MAX_CHANNELS, preFaderBank, fetchMonitor, MonitorStream, postMonitor, requestMonitorLimits, requestMonitorReference, sourcesEngine, sourcesProblem, stripsEngine, stripsProblem, sourceBanks, sourceGrMap, usbReturnEngine, deviceIo, deviceUsbReturn, requestUsbReturn, danteRxProblem, danteTxEngine, deviceDanteTx, requestDanteTx, danteTxProblem } from './backend.mjs';
import { confirmDialog, passwordProblem, actionNote, bundlePath, BUNDLE_FILE } from './actions.mjs';
import { reduceMonitor, Overlay, patchKeys, monitorValues, MonitorSender, setPatch, patchKey, soloPress, mutePress, setLabels, controlRoom, safetyNotes, clampLevel, clampTrim, clampMax,
  monitorOffered, monitorKind, readGroups, saveGroups, addGroup, removeGroup, peakText, dbWords, ledRing, knobAngle, stateLine,
  LEVEL_MIN, MONITOR_POLL_MS, DRAG_DB_PER_PX, KEY_STEP_DB, BUTTON_STEP_DB, TRIM_STEP_DB,
  selectionKeys, sourcePress, setSumPatch, setFollowPatch, selectSourcePatch, toggleSourcePatch, setCueDbPatch, setSourceTrimPatch, clampSrcMax, clampTalkDb, setTalkDbPatch } from './monitor.mjs';
import { controlRoomView, controlUnavailableView } from './view-control.mjs';
import { pageRole, operatorRole, tabsShown, settleTab } from './role.mjs';
import { LiveQueue, LIVE_DEBOUNCE_MS } from './live.mjs';
import { History } from './history.mjs';
import { delaysFromDistances, parseDistance } from './align.mjs';
import { MeterHold, levelPercent, FLOOR_DB } from './meter-hold.mjs';
import { countChanges, changeBar, sourceChanges } from './changes.mjs';
import { addSource, removeSource, setSourceLayout, setSourceFrom, setSourceOffered, sourcePeakDb, sourceReadout, SOURCE_LIMITS, setUsbReturn, resetUsbReturn, setDanteRx, usbReturnOf, setDanteOut, resetDanteOut, setDanteTx, danteOutOf, identityDanteOut, outputMeters } from './sources.mjs';
import { defaultStrip, addStripToSource, removeStripFromSource, setStripTap, grFraction, STRIP_LIMITS } from './strip.mjs';
import { knobSpec, toFrac, fromFrac, knobText, knobDefault, knobGeometry, stripField, grHeight, grReadout, xferGeometry, eqGraphGeometry, eqFromGraph, bandPillText, isPassBand } from './strip-ui.mjs';
import { sourcesView } from './view-sources.mjs';
import { readPrefs, savePrefs } from './prefs.mjs';
import { presetSlug, storeName, nameProblem, presetCapacityProblem, evictablePresets, presetRows } from './presets.mjs';
import { esc, parseNumber, parseSend, msText, dbText } from './ui.mjs';
import { statusView } from './view-status.mjs';
import { outputsView, eqView, BAND_COLORS } from './view-outputs.mjs';
import { routingView, crosspoint } from './view-routing.mjs';
import { deviceReturnHigh, deviceTxDirect, composeReturn, composeTx, setReturnHigh, setTxDirect } from './usb-wide.mjs';
import { setsView } from './view-sets.mjs';
import { bassView } from './view-bass.mjs';
import { chooserView } from './view-chooser.mjs';
import { bindDiscovery, loadGrid, systemView, devicePanel, actionsPanel, presetsPanel, lastChangePanel, safetyPanel, clockTimestampsPanel, sampleRatePanel } from './view-system.mjs';

// ------------------------------------------------------------------ state

/** Phase 1 runs on today's engine: the processing is on what the computer
 *  sends, and a preset is always a processing preset. Older presets may say
 *  otherwise; the page has no control for either field any more. */
const normalise = doc => {
  doc.mode = 'dsp'; doc.source = 'usb';
  // One spelling of a preset's name everywhere: the one the preset store keeps.
  doc.name = storeName(doc.name) || 'Preset';
  return doc;
};

let config = normalise(createConfig());
// What the draft is compared with: the preset as last loaded, saved, applied or kept.
let baseline = structuredClone(config);
// A new preset that was never saved or applied.
let fresh = false;
// The saved preset the draft was opened from or last saved as; null for the built-in example and a new one.
let draftStoreName = null;
const history = new History();
let tab = 'status', ptab = 'outputs';
let eqOpen = null, band = 0, eqDrag = null, eqObserver = null, eqClipboard = null, eqImport = null, nudgeKey = null;
let eqGeom = null, eqGridKey = '', eqNodesCache = null, eqRaf = 0, eqReturnFocus = null;
let align = {open: false, unit: 'm', text: [], preview: null, error: '', note: ''};
let confirmResetAll = false, setDetail = null, chooser = null, exportState = null;
// Processor > Speakers & headphones: the Add speaker set form while open.
let addSet = null;
let openStrip = null;
// The picked EQ band of each input strip (source id -> 0..3), and a knob or EQ
// handle being dragged or scrolled (one at a time; committed as one undo step).
let stripBand = {}, stripDrag = null, stripWheel = null;
let route = {row: null, col: null};
let prefs = readPrefs();
let logService = 'all', logQuery = '', logBusy = false;
const logLive = {all: '', stack: '', usb: ''};
// Live state from the device's control service; null whenever none answers.
let health = null;
// A sign-in problem (401, 403, 429) seen on the last health read or request; null otherwise.
let access = null;
// 'operator', or 'monitor' for a browser the device let in without a login
// (role.mjs): then the page shows the Control Room alone and asks the device
// for nothing but health, meters and the monitor, since any other route
// would answer 401 and make the browser ask for a password.
let role = 'operator';
// The engine's meter taps: the last window, when it was read, and a hold per row.
let meterBody = null, meterAt = 0, meterBusy = false, meterShown = null;
const holds = {computer: new MeterHold(), 'to-network': new MeterHold(TAP_MAX_CHANNELS), 'from-network': new MeterHold(TAP_MAX_CHANNELS)};
// The owner's monitor-in tap (before the level knob), for the Control Room's
// overview only: not a Status row, so not in `holds`.
const preHold = new MeterHold();
let preShown = null;
// The two sides a source can come from (the computer, Dante), as wide as
// their taps: the Sources tab's and the Control Room's per-source meters.
const srcHolds = {usb: new MeterHold(32), dante: new MeterHold(32)};
let srcShown = null;
let srcGr = {};
// A change to the device in progress: the last status seen and the poll that follows it.
let applyStatus = null, applyBusy = false, applyPoll = null, shutdownRequested = false;
// A reboot asked for from here: the page says so until the device answers again.
let rebootRequested = false;
// What the Actions panel says when the page knows more than the receipt (the
// bundle downloaded, the password taken); null to read the receipt.
let actionLocal = null;
// Callers waiting for the receipt the apply polling is following.
let applyWaiters = [];
// Live edits: the draft's shape key from its last compile, what the engine
// last took from this page, and the debounced one-in-flight queue.
let draftShapeKey = null, draftPlainShapeKey = null, liveLastSent = null, liveLine = '';
// Foreign numbers the page has already answered once: another author (a
// second tab) may keep the engine on something else, and the page re-sends
// its draft once per such state, never in a loop.
let liveAnsweredForeign = null;
// The self-heal must not act on one stale health poll: a disagreement has to
// be seen on two polls running with the same hash, and never within a few
// seconds of the page's own last receipt (health lags the engine by a poll).
let liveForeignSeen = {sha: null, polls: 0}, liveLastReceiptAt = 0, liveRetryTimer = null;
// Whether the user has touched the draft since the page loaded: an untouched
// draft follows the running preset's saved settings.
let editedSinceLoad = false;

// The Control Room (phase 3): the device's monitor as last read, the page's
// own values ahead of the owner's, the sender for knob moves, and what is
// open on the tab. None of it is part of the draft, a preset or undo.
let monitor = null, monitorReading = false, crModel = null, lastMonitorFp = '';
const overlay = new Overlay();
let crKeys = false, crSourceTrimsOpen = false, crRefOpen = {}, crGroups = readGroups(), crGroupEdit = null, knobDrag = null, stepHold = null, suppressStepClick = false;
let meterCache = null;
// What the Level safety and Clock timestamps panels say after their last request; null for nothing.
let safetyNote = null, ptpTsNote = null, rateNote = null;
const sender = new MonitorSender({
  post: postMonitor,
  onSent: (body, result) => overlay.sent(body, result.seq, Date.now()),
  onError: (body, error) => { overlay.failed(body); toast(`The change did not reach the device: ${error.message}`); renderControl(); },
});

/** A stored or imported preset read into the current model (v1 and v2 are
 *  migrated; the stored copy is rewritten only when the user saves). What the
 *  migration could not carry over exactly is said once. */
function parsePreset(text) {
  const {config: document, notes} = readPreset(text);
  if (notes.length) setTimeout(() => toast(notes.join(' ')), 0);
  return document;
}

const storageKey = 'usb16x16-design-presets-v1';
let presetStore = browserStore(storageKey);
const $ = selector => document.querySelector(selector);
const terms = () => stackTerms(health);
const clone = value => structuredClone(value);
const changes = () => countChanges(baseline, config);
/** Where presets are kept right now, in words. */
const where = () => presetStore.kind === 'pi' ? 'on the device' : 'in this browser';

let toastTimer;
function toast(message) { const node = $('#toast'); node.textContent = message; node.classList.add('show'); clearTimeout(toastTimer); toastTimer = setTimeout(() => node.classList.remove('show'), 5000); }

const liveQueue = new LiveQueue({
  delayMs: 0,
  send: async ({artifact, sha256, expectedProfile, expectedLiveSha256}) => {
    const result = await requestLive(artifact, expectedProfile, expectedLiveSha256);
    liveLastSent = sha256;
    // The applier is one process per request and the service refuses a new
    // one while the previous is pending: wait for this receipt first.
    await awaitReceipt(result.id, undefined, {timeoutMs: 15000});
    liveLastReceiptAt = Date.now();
    return result;
  },
  onSettled: outcome => {
    liveLine = outcome.ok ? '' : `The last change did not reach the device: ${outcome.error.message}`;
    if (!outcome.ok) {
      toast(liveLine);
      // A stale expectation (the engine moved under us): forget what we last
      // sent so the next edit, or the self-heal, carries the engine's hash.
      if (/expected live coefficients/.test(outcome.error.message)) {
        liveLastSent = null;
        clearTimeout(liveRetryTimer);
        liveRetryTimer = setTimeout(() => { liveRetryTimer = null; if (!liveQueue.busy) scheduleLive(); }, 1300);
      }
    }
    renderBar();
    if (outcome.ok) startApplyPolling();
  },
});

// ------------------------------------------------------- draft and device

/** liveState's answer, narrowed: live edits go only to the running preset
 *  that this draft is. A draft under another name is a different preset,
 *  and editing it must not change what the device plays. */
function gate(state) {
  if (!state || !['live', 'needs-apply'].includes(state.state) || !state.profile) return state;
  if (presetSlug(config.name) === state.profile.replace(/^(user|dante)-/, '')) return state;
  return {...state, state: 'not-previewable', previewing: false, reason: `The device runs ${state.profile}; this preset is ${config.name}.`};
}
const effectiveLive = () => health ? gate(liveState(health, draftShapeKey, draftPlainShapeKey)) : null;
// The monitor section goes only to an engine that knows it; the same flag for
// Apply, a live edit and Keep, read from the last health.
const monitorFlag = () => monitorEngine(health);
// Version 2 of that section (the Control Room's sources) goes only to an
// engine that takes it. A preset with sources of its own is refused in words
// (sourcesProblem) before it reaches an engine that would refuse the file.
const sourcesFlag = () => sourcesEngine(health);
const stripsFlag = () => stripsEngine(health);

let liveCompileTimer = null, liveCompileSeq = 0;

function cancelLiveCompile() {
  if (liveCompileTimer !== null) { clearTimeout(liveCompileTimer); liveCompileTimer = null; }
  liveCompileSeq += 1;
}

/** Every edit: debounce before compiling in the fixed shape and, when the
 *  running preset has the same shape, hand the numbers to the engine through the queue. */
function scheduleLive() {
  cancelLiveCompile();
  if (!health || !operatorRole(role)) return;
  if (gate(liveState(health, null)).state !== 'live') { liveQueue.cancel(); return; }
  const seq = liveCompileSeq;
  liveCompileTimer = setTimeout(async () => {
    liveCompileTimer = null;
    if (!health || !operatorRole(role) || seq !== liveCompileSeq) return;
    if (gate(liveState(health, null)).state !== 'live') { liveQueue.cancel(); return; }
    let compiled;
    const problem = sourcesProblem(config, health) || stripsProblem(config, health) || danteRxProblem(config, health) || danteTxProblem(config, health);
    if (problem) { liveQueue.cancel(); liveLine = `Not sent to the device: ${problem}`; renderBar(); return; }
    // At the rate the engine runs: an artifact for another rate is refused by it.
    // A preset installed before sources keeps its shape, so its edits stay live (preferShape).
    try { validateConfig(config); compiled = await compileDraft(config, undefined, {rate: runningRate(health), monitor: monitorFlag(), sources: sourcesFlag(), preferShape: gate(liveState(health, null)).liveShape || null}); }
    catch (e) { if (seq === liveCompileSeq) { liveLine = `Not sent to the device: ${e.message}`; renderBar(); } return; }
    if (seq !== liveCompileSeq) return;
    draftShapeKey = compiled.shapeKey; draftPlainShapeKey = compiled.plainShapeKey;
    const state = effectiveLive();
    renderBar();
    if (state.state !== 'live') { liveQueue.cancel(); return; }
    const sha256 = compiled.sha256;
    if (sha256 === (liveLastSent || state.liveSha256)) return;
    liveQueue.submit({artifact: compiled.artifact, sha256, expectedProfile: state.profile, expectedLiveSha256: liveLastSent || state.liveSha256});
  }, LIVE_DEBOUNCE_MS);
}

function markDraft() { editedSinceLoad = true; liveAnsweredForeign = null; scheduleLive(); scheduleUsbReturn(); scheduleDanteTx(); }

// The USB return (Milestone D2) is not in the artifact: the map goes to the
// device by its own request, no restart, while the editor holds the preset the
// device runs (the same gate as a live edit). Track the last map sent so a
// quick edit-and-revert before /api/health catches up is never dropped.
let usbReturnTimer = null;
let lastUsbReturnSent = null;
// USB 32 x 32 (usb-wide.mjs): USB 17-32 are the device's, not the preset's. An
// edit to them is held here until health shows it; null on a 16-channel device.
let returnHighEdit = null;
let txDirectEdit = null;
const returnHighNow = () => (deviceReturnHigh(health) ? returnHighEdit ?? deviceReturnHigh(health) : null);
const txDirectNow = () => (deviceTxDirect(health) ? txDirectEdit ?? deviceTxDirect(health) : null);
function settleWideEdits() {
  if (returnHighEdit && JSON.stringify(returnHighEdit) === JSON.stringify(deviceReturnHigh(health))) returnHighEdit = null;
  if (txDirectEdit && JSON.stringify(txDirectEdit) === JSON.stringify(deviceTxDirect(health))) txDirectEdit = null;
}
function scheduleUsbReturn() {
  if (usbReturnTimer !== null) { clearTimeout(usbReturnTimer); usbReturnTimer = null; }
  if (!health || !operatorRole(role) || !usbReturnEngine(health)) return;
  usbReturnTimer = setTimeout(async () => {
    usbReturnTimer = null;
    if (!health || !operatorRole(role) || !usbReturnEngine(health)) return;
    const high = returnHighNow();
    const live = gate(liveState(health, null)).state === 'live' && !danteRxProblem(config, health);
    // USB 17-32 go to the device whatever the editor holds: with the map it runs.
    if (!live && !(high && returnHighEdit)) return;
    // Entries beyond what the device receives are silent there; send them as off.
    const rx = deviceIo(health)?.danteRx ?? 16;
    const map = composeReturn(live ? usbReturnOf(config.io) : deviceUsbReturn(health) || usbReturnOf(null), high, rx);
    const key = JSON.stringify(map);
    const deviceMap = deviceUsbReturn(health), deviceHigh = deviceReturnHigh(health);
    const baselineKey = lastUsbReturnSent ?? JSON.stringify(deviceMap && deviceHigh ? [...deviceMap, ...deviceHigh] : deviceMap);
    if (key === baselineKey) return;
    lastUsbReturnSent = key;
    try { await requestUsbReturn(map); }
    catch (e) { lastUsbReturnSent = null; returnHighEdit = null; toast(`The USB return was not changed: ${e.message}`); render(); }
  }, LIVE_DEBOUNCE_MS);
}

let danteTxTimer = null;
let lastDanteTxSent = null;
function scheduleDanteTx() {
  if (danteTxTimer !== null) { clearTimeout(danteTxTimer); danteTxTimer = null; }
  if (!health || !operatorRole(role) || !danteTxEngine(health)) return;
  danteTxTimer = setTimeout(async () => {
    danteTxTimer = null;
    if (!health || !operatorRole(role) || !danteTxEngine(health)) return;
    const direct = txDirectNow();
    const live = gate(liveState(health, null)).state === 'live' && !danteTxProblem(config, health);
    if (!live && !(direct && txDirectEdit)) return;
    const tx = deviceIo(health)?.danteTx ?? 16;
    const map = composeTx(live ? danteOutOf(config.io) : deviceDanteTx(health) || identityDanteOut(), direct, tx);
    const key = JSON.stringify(map);
    const deviceMap = deviceDanteTx(health), deviceDirect = deviceTxDirect(health);
    const baselineKey = lastDanteTxSent ?? JSON.stringify(deviceMap && deviceDirect ? [...deviceMap, ...deviceDirect] : deviceMap);
    if (key === baselineKey) return;
    lastDanteTxSent = key;
    try { await requestDanteTx(map); }
    catch (e) { lastDanteTxSent = null; txDirectEdit = null; toast(`The Dante outputs map was not changed: ${e.message}`); render(); }
  }, LIVE_DEBOUNCE_MS);
}

// A preset's maps as it is applied: on a 32-channel device with USB 17-32 as
// they are, so the switch does not silence them; the preset's 16 otherwise.
const presetReturnMap = io => (returnHighNow() ? composeReturn(usbReturnOf(io), returnHighNow()) : usbReturnOf(io));
const presetTxMap = io => (txDirectNow() ? composeTx(danteOutOf(io), txDirectNow()) : danteOutOf(io));

function liveDanteTxMap() {
  if (gate(liveState(health, null))?.state === 'live' && !danteTxProblem(config, health)) return danteOutOf(config.io);
  return deviceDanteTx(health) || identityDanteOut();
}

/**
 * One change to the draft. `change` edits the draft in place or returns a new
 * one. A draft the model refuses is put back and the reason shown; a change
 * that changed nothing is not a step. Returns whether the draft changed.
 */
function edit(change) {
  const before = clone(config);
  try { const next = change(config); if (next) config = next; normalise(config); validateConfig(config); }
  catch (e) { config = before; toast(e.message); requestRender(); return false; }
  if (JSON.stringify(before) === JSON.stringify(config)) { requestRender(); return false; }
  history.record(before); nudgeKey = null;
  markDraft(); requestRender();
  return true;
}

/** Put a whole preset in the editor: loaded, new, or discarded back to. */
function adopt(document, {asBaseline = true, isFresh = false, from = null} = {}) {
  config = normalise(document);
  draftStoreName = from;
  if (asBaseline) baseline = clone(config);
  fresh = isFresh; history.clear(); draftShapeKey = null; draftPlainShapeKey = null; cancelLiveCompile(); liveQueue.cancel();
  eqOpen = null; band = 0; eqImport = null; chooser = null; setDetail = null; addSet = null; route = {row: null, col: null};
  align = {...align, open: false, text: [], preview: null, error: '', note: ''};
}

function jump(state) {
  if (!state) return;
  config = state;
  if (eqOpen !== null && config.outputs[eqOpen].busId === null) eqOpen = null;
  if (setDetail && !config.buses.some(bus => bus.id === setDetail)) setDetail = null;
  if (addSet) addSet = freshAddSet(addSet);
  nudgeKey = null; markDraft(); render();
}
const undo = () => jump(history.undo(clone(config)));
const redo = () => jump(history.redo(clone(config)));

/** The saved settings that belong to the running preset, if the store has them. */
function presetForLiveProfile(next) {
  const live = profileChoices(next).live;
  if (!live?.user) return null;
  const slug = live.name.replace(/^(user|dante)-/, '');
  const entry = Object.entries(presetStore.cache || {}).find(([name]) => presetSlug(name) === slug);
  return entry ? {name: entry[0], document: entry[1]} : null;
}

/** On connecting, an untouched draft becomes the running preset's saved
 *  settings, so the page shows what the device runs. */
function followLivePreset(next) {
  if (editedSinceLoad) return;
  const found = presetForLiveProfile(next);
  if (!found) return;
  try { adopt(validateConfig(parsePreset(JSON.stringify(found.document))), {from: found.name}); render(); }
  catch (e) { toast(`The saved settings of ${found.name} could not be opened: ${e.message}`); }
}

/** Keep the settings in the store in step with what was applied or kept,
 *  under the draft's name, so a reload finds them. */
async function saveDraft() {
  const name = storeName(config.name) || 'preset';
  try { validateConfig(config); await presetStore.save(name, clone(config)); baseline = clone(config); fresh = false; draftStoreName = name; return true; }
  catch (e) { toast(`Could not save the preset's settings: ${e.message}`); return false; }
}

// ------------------------------------------------------------- questions

/** One dialog for every question the page asks. Resolves to the typed text
 *  (or true) on yes, null on no. */
function ask({title, text = '', input = null, ok = 'OK', danger = false, validate = null}) {
  return new Promise(resolve => {
    const dialog = $('#ask');
    dialog.innerHTML = `<form method="dialog" class="ask"><strong class="title">${esc(title)}</strong><p class="ask-text">${esc(text)}</p>
      ${input === null ? '' : `<input type="text" id="ask-input" value="${esc(input)}" maxlength="64" aria-label="${esc(title)}">`}
      <span class="warn-text" role="alert" id="ask-error"></span>
      <div class="toolbar"><button type="submit" value="ok" class="${danger ? 'danger' : 'primary'}">${esc(ok)}</button><button type="submit" value="cancel" formnovalidate>Cancel</button></div></form>`;
    const field = dialog.querySelector('#ask-input'), error = dialog.querySelector('#ask-error');
    // Answered in the submit itself, not on the dialog's close event: a
    // browser delivers that with the next frame, and a page that is not being
    // drawn (a background tab) would wait for it forever.
    let answered = false;
    const answer = value => { if (answered) return; answered = true; if (dialog.open) dialog.close(); resolve(value); };
    dialog.querySelector('form').addEventListener('submit', event => {
      event.preventDefault();
      if (event.submitter?.value !== 'ok') { answer(null); return; }
      const problem = validate ? validate(field ? field.value : '') : '';
      if (problem) { error.textContent = problem; field?.focus(); return; }
      answer(field ? field.value.trim() : true);
    });
    dialog.addEventListener('cancel', () => answer(null), {once: true});
    dialog.showModal();
    if (field) { field.focus(); field.select(); }
    else if (danger) dialog.querySelector('button[value="cancel"]')?.focus();
  });
}

/** The new page password, typed twice. Resolves to it, or null on cancel.
 *  The fields are emptied whatever the answer, and the dialog with them. */
function askPassword({title, text, ok}) {
  return new Promise(resolve => {
    const dialog = $('#ask');
    dialog.innerHTML = `<form method="dialog" class="ask"><strong class="title">${esc(title)}</strong><p class="ask-text">${esc(text)}</p>
      <div class="pw-fields"><label class="stack">New password, at least 8 characters<input type="password" id="pw-1" autocomplete="new-password" maxlength="256"></label>
      <label class="stack">New password again<input type="password" id="pw-2" autocomplete="new-password" maxlength="256"></label></div>
      <span class="warn-text" role="alert" id="ask-error"></span>
      <div class="toolbar"><button type="submit" value="ok" class="primary">${esc(ok)}</button><button type="submit" value="cancel" formnovalidate>Cancel</button></div></form>`;
    const first = dialog.querySelector('#pw-1'), second = dialog.querySelector('#pw-2'), error = dialog.querySelector('#ask-error');
    // Answered in the submit itself, never on the dialog's close event (see ask).
    let answered = false;
    const answer = value => {
      if (answered) return; answered = true;
      first.value = ''; second.value = '';
      if (dialog.open) dialog.close();
      dialog.innerHTML = '';
      resolve(value);
    };
    dialog.querySelector('form').addEventListener('submit', event => {
      event.preventDefault();
      if (event.submitter?.value !== 'ok') { answer(null); return; }
      const problem = passwordProblem(first.value, second.value);
      if (problem) { error.textContent = problem; (problem.includes('match') ? second : first).focus(); return; }
      answer(first.value);
    });
    dialog.addEventListener('cancel', () => answer(null), {once: true});
    dialog.showModal();
    first.focus();
  });
}

/** Hand the browser a file to save: an object URL on a temporary link, revoked after. */
function saveBlob(name, blob) {
  const url = URL.createObjectURL(blob);
  const a = document.createElement('a'); a.href = url; a.download = name; a.hidden = true;
  document.body.append(a); a.click(); a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}
const download = (name, text, type = 'application/json') => saveBlob(name, new Blob([text], {type}));

// ------------------------------------------------------- changes to the device

const liveProfile = () => profileChoices(health).live?.name || null;
const outageWords = () => { const text = terms().outage; return text.charAt(0).toUpperCase() + text.slice(1); };
function began() { applyStatus = {current: null, pending: true, inFlight: false}; startApplyPolling(); }

/** Inline "Make room" modal when all installed preset slots are in use.
 *  Returns {action: 'evict', slug, name} | {action: 'save-only'} | null. */
function askMakeRoom({name, cap, eligible, protectedRows, canSaveOnly = true}) {
  return new Promise(resolve => {
    const dialog = $('#ask');
    const protectedNote = protectedRows.length
      ? `<p class="muted">Protected: ${protectedRows.map(r => `${esc(r.name)} (${esc(r.reason)})`).join(', ')}.</p>` : '';
    const picker = eligible.length
      ? `<label class="stack">Preset to uninstall after ${esc(name)} starts cleanly
          <select id="ask-evict">${eligible.map(e => `<option value="${esc(e.slug)}">${esc(e.name)}</option>`).join('')}</select></label>
         <p class="muted">The uninstalled preset's saved settings stay in your preset list and can be run again anytime.</p>`
      : `<p class="warn-text">No installed presets can be safely uninstalled automatically because none of the non-running ones have a saved copy. Delete one in System → Presets first${canSaveOnly ? ', or save this draft without installing' : ''}.</p>`;
    dialog.innerHTML = `<form method="dialog" class="ask"><strong class="title">All ${cap} device preset slots are in use</strong>
      <p class="ask-text">Installing ${esc(name)} needs one free slot on the device.</p>${picker}${protectedNote}
      <div class="toolbar">
        ${eligible.length ? '<button type="submit" value="evict" class="primary">Replace slot and continue</button>' : ''}
        ${canSaveOnly ? '<button type="submit" value="save-only">Save without installing</button>' : ''}
        <button type="submit" value="cancel" formnovalidate>Cancel</button></div></form>`;
    let answered = false;
    const answer = value => { if (answered) return; answered = true; if (dialog.open) dialog.close(); resolve(value); };
    dialog.querySelector('form').addEventListener('submit', event => {
      event.preventDefault();
      const val = event.submitter?.value;
      if (val === 'evict') {
        const sel = dialog.querySelector('#ask-evict');
        const picked = eligible.find(e => e.slug === sel?.value) || eligible[0];
        answer(picked ? {action: 'evict', slug: picked.slug, name: picked.name} : null);
      } else if (val === 'save-only') answer({action: 'save-only'});
      else answer(null);
    });
    dialog.addEventListener('cancel', () => answer(null), {once: true});
    dialog.showModal();
  });
}

/** Install the draft on the device under a name and restart audio on it. */
async function applyDraft({saveAs = false} = {}) {
  const problem = sourcesProblem(config, health) || stripsProblem(config, health) || danteRxProblem(config, health) || danteTxProblem(config, health);
  if (problem) { toast(problem); return; }
  const installed = userPresets(health);
  const cap = userPresetCap(health);
  const taken = [...Object.keys(presetStore.cache || {}), ...installed.map(p => p.slug)];
  const own = !saveAs && !fresh ? storeName(config.name) : null;
  const updating = !saveAs && !fresh && Boolean(draftStoreName) && storeName(config.name) === draftStoreName && !nameProblem(draftStoreName, taken, draftStoreName);
  let name = updating ? draftStoreName : null;
  if (!name) {
    name = await ask({title: saveAs ? 'Save as a new preset' : 'Apply and restart audio',
      text: `The preset is installed on the device under this name and audio restarts on it: ${terms().outage}. Stop playback first.`,
      input: saveAs ? `${storeName(config.name)} copy`.slice(0, 64) : storeName(config.name), ok: 'Continue',
      validate: value => nameProblem(value, taken, own)});
    if (name === null) return;
  }
  let evict = null;
  if (presetCapacityProblem(name, installed, cap)) {
    const {eligible, protectedRows} = evictablePresets({stored: presetStore.cache || {}, installed});
    const choice = await askMakeRoom({name, cap, eligible, protectedRows, canSaveOnly: true});
    if (!choice) return;
    if (choice.action === 'save-only') {
      const prevName = config.name;
      config.name = name;
      if (await saveDraft()) toast(`${name} saved (not installed on the device).`);
      else config.name = prevName;
      render();
      return;
    }
    evict = choice;
  }
  const replacing = installed.some(p => p.slug === presetSlug(name));
  const previous = config.name;
  config.name = name;
  let compiled;
  try { validateConfig(config); compiled = await compileDraft(config, undefined, {monitor: monitorFlag(), sources: sourcesFlag()}); }
  catch (e) { config.name = previous; toast(`This preset cannot be built: ${e.message}`); return; }
  const confirmTitle = updating ? (replacing ? `Update ${name}?` : `Install ${name}?`) : 'Ready to apply';
  const confirmOk = updating ? (replacing ? `Update ${name} and restart audio` : `Install ${name} and restart audio`) : 'Apply and restart audio';
  const evictNote = evict ? `\n\nAfter ${name} starts cleanly, ${evict.name} will be uninstalled from the device to free its slot (its saved settings stay in your list).` : '';
  if (!await ask({title: confirmTitle, text: `${presetSummary(compiled, name, health)}${evictNote}`, ok: confirmOk})) { config.name = previous; render(); return; }
  applyBusy = true; renderLive();
  try {
    // The Dante engine keeps one file per sample rate; the AES67 bridge runs 48 kHz only.
    const others = health?.stack === 'dante' ? await compileOtherRates(config, undefined, {monitor: monitorFlag(), sources: compiled.sourcesSection}) : null;
    const result = await requestPreset(config.name, compiled.artifact, liveProfile(), undefined, others, usbReturnEngine(health) ? presetReturnMap(config.io) : null, danteTxEngine(health) ? presetTxMap(config.io) : null, evict?.slug || null);
    toast(`${result.replacing ? 'Replacing' : 'Installing'} ${name}. ${result.note || ''}`);
    began();
    // Save the editable document only after the engine confirms startup, so a
    // rollback never leaves saved JSON and the installed artifact divergent.
    await awaitReceipt(result.id);
    await saveDraft();
    toast(`${result.replacing ? 'Updated' : 'Installed'} ${name}.${evict ? ` ${evict.name} was uninstalled from the device (saved settings kept).` : ''}`);
    pollHealth();
  } catch (e) { config.name = previous; toast(`The device refused the preset: ${e.message}`); }
  applyBusy = false;
  render();
}

/** Keep changes: what the engine is playing becomes the saved preset. No restart. */
async function keepLive() {
  const state = effectiveLive();
  if (!state?.previewing) {
    // Nothing is playing that is not saved (the edits cancelled out, or never
    // left the page): the draft is the preset again.
    await saveDraft(); render(); return;
  }
  // On Dante the other rates' files are rewritten from this draft, so the
  // draft must be what the engine applied.
  let others = null;
  if (health?.stack === 'dante') {
    try {
      validateConfig(config);
      const rate = runningRate(health);
      // The same version of the monitor section the engine is playing (preferShape), at every rate.
      const playing = await compileDraft(config, undefined, {rate, monitor: monitorFlag(), sources: sourcesFlag(), preferShape: state.liveShape || null});
      if (playing.sha256 !== state.liveSha256) { toast('The last change is still on its way to the device. Try again in a moment.'); return; }
      others = await compileOtherRates(config, undefined, {except: rate, monitor: monitorFlag(), sources: playing.sourcesSection});
    } catch (e) { toast(`This preset cannot be built at the other sample rates: ${e.message}`); return; }
  }
  applyBusy = true; renderLive();
  try {
    const result = await requestCommit(state.profile, state.liveSha256, undefined, others);
    applyStatus = {current: null, pending: true, inFlight: false};
    await awaitReceipt(result.id);
    await saveDraft();
    toast('Changes kept: they are now part of the preset.');
    pollHealth();
  } catch (e) { toast(`The changes could not be kept: ${e.message}`); }
  applyBusy = false;
  render();
}

/** Discard: the draft goes back to the preset, and so does the engine. */
async function discardChanges() {
  const state = effectiveLive();
  const before = clone(config);
  config = clone(baseline);
  if (JSON.stringify(before) !== JSON.stringify(config)) history.record(before);
  draftShapeKey = null; draftPlainShapeKey = null; cancelLiveCompile(); liveQueue.cancel();
  scheduleUsbReturn();
  scheduleDanteTx();
  if (state?.previewing) {
    applyBusy = true; render();
    try { await requestLive(null, state.profile, state.liveSha256); liveLastSent = state.installedSha256; began(); }
    catch (e) { toast(`The device did not go back to the saved preset: ${e.message}`); }
    applyBusy = false;
  }
  render();
}

async function saveOnly() {
  const taken = Object.keys(presetStore.cache || {});
  if (nameProblem(storeName(config.name), taken, fresh ? null : storeName(config.name))) {
    const name = await ask({title: 'Save preset', text: `Saved ${where()}.`, input: storeName(config.name), ok: 'Save', validate: value => nameProblem(value, taken)});
    if (name === null) return;
    config.name = name;
  }
  if (await saveDraft()) toast(`Saved ${where()}.`);
  render();
}

async function runPreset(kind, name) {
  const prefix = terms().presetPrefix;
  const row = kind === 'preset' ? rowsNow().presets.find(p => p.name === name) : null;
  const target = kind === 'profile' ? name : `${prefix}${row?.slug}`;
  if (kind === 'preset' && !row) return;
  const title = kind === 'profile' && name === 'direct' ? 'Run without processing?' : `Run ${name}`;
  let compiled = null, document = null, evict = null;
  if (row && !row.installed) {
    const installed = userPresets(health), cap = userPresetCap(health);
    if (presetCapacityProblem(name, installed, cap)) {
      const {eligible, protectedRows} = evictablePresets({stored: presetStore.cache || {}, installed});
      const choice = await askMakeRoom({name, cap, eligible, protectedRows, canSaveOnly: false});
      if (!choice || choice.action !== 'evict') return;
      evict = choice;
    }
    try { document = normalise(parsePreset(JSON.stringify(presetStore.cache[name]))); compiled = await compileDraft(document, undefined, {monitor: monitorFlag(), sources: sourcesFlag()}); }
    catch (e) { toast(`${name} cannot be built: ${e.message}`); return; }
    const problem = sourcesProblem(document, health) || stripsProblem(document, health) || danteRxProblem(document, health) || danteTxProblem(document, health);
    if (problem) { toast(problem); return; }
  }
  const evictNote = evict ? `\n\nAfter ${name} starts cleanly, ${evict.name} will be uninstalled from the device to free its slot (its saved settings stay in your list).` : '';
  const text = compiled ? `${presetSummary(compiled, name, health)}${evictNote}`
    : `${outageWords()}. If the device does not come up clean it goes back to ${liveProfile() || 'what it ran before'} by itself. Stop playback first.`;
  if (!await ask({title, text, ok: 'Run it and restart audio'})) return;
  applyBusy = true; renderLive();
  try {
    if (compiled) {
      const others = health?.stack === 'dante' ? await compileOtherRates(document, undefined, {monitor: monitorFlag(), sources: compiled.sourcesSection}) : null;
      await requestPreset(name, compiled.artifact, liveProfile(), undefined, others, usbReturnEngine(health) ? presetReturnMap(document.io) : null, danteTxEngine(health) ? presetTxMap(document.io) : null, evict?.slug || null);
    } else await requestProfile(target, liveProfile());
    // With nothing unsaved in the editor, show what is about to run.
    if (row?.stored && !changes() && !fresh) { try { adopt(validateConfig(parsePreset(JSON.stringify(presetStore.cache[name]))), {from: name}); } catch { /* the list still runs it */ } }
    began();
  } catch (e) { toast(`The device refused: ${e.message}`); }
  applyBusy = false;
  render();
}

async function openPreset(name) {
  if ((changes() || fresh) && !await ask({title: `Open ${name}?`, text: 'The preset you are editing has unsaved changes. Opening another leaves them behind.', ok: 'Open'})) return;
  try { adopt(validateConfig(parsePreset(JSON.stringify(presetStore.cache[name]))), {from: name}); editedSinceLoad = true; tab = 'processor'; ptab = 'outputs'; render(); }
  catch (e) { toast(`${name} could not be opened: ${e.message}`); }
}

/** Wait for the applier to finish one request, so the next is not refused as busy. */
async function removeInstalled(slug) {
  const result = await removePreset(slug);
  if (result?.id) await awaitReceipt(result.id, undefined, {timeoutMs: 15000}).catch(() => {});
}

async function renamePreset(name) {
  const taken = [...Object.keys(presetStore.cache || {}), ...userPresets(health).map(p => p.slug)];
  const next = await ask({title: `Rename ${name}`, text: 'On the device the preset is installed again under the new name the next time it is run.', input: name, ok: 'Rename', validate: value => value.trim() === name ? '' : nameProblem(value, taken, name)});
  if (next === null || next === name) return;
  const row = rowsNow().presets.find(p => p.name === name);
  applyBusy = true; renderLive();
  try {
    const document = clone(presetStore.cache[name]); document.name = next;
    await presetStore.save(next, document);
    await presetStore.remove(name);
    if (row?.installed && presetSlug(next) !== row.slug) await removeInstalled(row.slug);
    if (draftStoreName === name) { config.name = next; baseline.name = next; draftStoreName = next; }
    toast(`Renamed to ${next}.`);
  } catch (e) { toast(`Could not rename: ${e.message}`); }
  applyBusy = false;
  pollHealth(); render();
}

async function duplicatePreset(name) {
  const taken = [...Object.keys(presetStore.cache || {}), ...userPresets(health).map(p => p.slug)];
  const next = await ask({title: `Duplicate ${name}`, text: 'The copy is saved; it is installed on the device when it is first run.', input: `${name} copy`.slice(0, 64), ok: 'Duplicate', validate: value => nameProblem(value, taken)});
  if (next === null) return;
  try { const document = clone(presetStore.cache[name]); document.name = next; await presetStore.save(next, document); toast(`${next} saved.`); }
  catch (e) { toast(`Could not duplicate: ${e.message}`); }
  render();
}

async function uninstallListed(name) {
  const row = rowsNow().presets.find(p => p.name === name);
  if (!row || !row.canUninstall) return;
  if (!await ask({title: `Uninstall ${name} from the device?`, text: 'This frees an installed preset slot on the device. Its saved settings stay in the preset list and can be run again anytime.', ok: 'Uninstall'})) return;
  applyBusy = true; renderLive();
  try {
    await removeInstalled(row.slug);
    toast(`${name} uninstalled from the device. Its saved settings were kept.`);
  } catch (e) { toast(`Could not uninstall: ${e.message}`); }
  applyBusy = false;
  pollHealth(); render();
}

async function removeListed(name) {
  const row = rowsNow().presets.find(p => p.name === name);
  if (!row || !await ask({title: `Remove ${name}?`, text: `It is removed from ${presetStore.kind === 'pi' ? 'the device' : 'this browser'}${row.installed ? ' and can no longer be run' : ''}. This cannot be undone; export it first to keep a copy.`, ok: 'Remove', danger: true})) return;
  applyBusy = true; renderLive();
  try {
    if (row.stored) { await presetStore.remove(name); if (draftStoreName === name) draftStoreName = null; }
    if (row.installed) await removeInstalled(row.slug);
    toast(`${name} removed.`);
  } catch (e) { toast(`Could not remove: ${e.message}`); }
  applyBusy = false;
  pollHealth(); render();
}

async function importPresetFile(file) {
  try {
    if (file.size > 200000) throw new Error('the file is too large to be a preset');
    const document = normalise(parsePreset(await file.text()));
    const taken = Object.keys(presetStore.cache || {});
    let name = storeName(document.name);
    if (nameProblem(name, taken)) {
      name = await ask({title: 'Name the imported preset', text: nameProblem(name, taken), input: name, ok: 'Import', validate: value => nameProblem(value, taken)});
      if (name === null) return;
    }
    document.name = name;
    await presetStore.save(name, document);
    toast(`${name} imported. Open it to edit it, or run it.`);
  } catch (e) { toast(`This file was not imported: ${e.message}`); }
  render();
}

// ---------------------------------------------------------------- actions

/** The question for an action, in the words actions.mjs gives it. */
function askAction(kind) {
  const d = confirmDialog(kind, {outage: terms().outage, unkept: Boolean(effectiveLive()?.previewing)});
  return ask({title: d.title, text: d.text, ok: d.ok, danger: d.tone === 'danger'});
}

async function shutdown() {
  if (!await askAction('shutdown')) return;
  applyBusy = true; actionLocal = null; renderLive();
  try { const result = await requestShutdown(liveProfile()); shutdownRequested = true; toast(result.note || 'Shutting down.'); began(); }
  catch (e) { toast(`The device refused to shut down: ${e.message}`); }
  applyBusy = false;
  renderLive();
}

async function reboot() {
  if (!await askAction('reboot')) return;
  applyBusy = true; actionLocal = null; renderLive();
  try { const result = await requestReboot(); rebootRequested = true; toast(result.note || 'Rebooting.'); began(); }
  catch (e) { toast(`The device refused to reboot: ${e.message}`); }
  applyBusy = false;
  renderLive();
}

/** Restart audio, or the clock service (the endpoint restarts with it). */
async function restart(kind) {
  if (!await askAction(kind)) return;
  applyBusy = true; actionLocal = null; renderLive();
  try { const result = await (kind === 'restart-clock' ? requestRestartClock() : requestRestartAudio()); if (result.note) toast(result.note); began(); }
  catch (e) { toast(`The device refused: ${e.message}`); }
  applyBusy = false;
  renderLive();
}

/** Follow one request with the apply polling; resolves with its receipt, throws on a bad one. */
function followApply(id) {
  return new Promise((resolve, reject) => {
    applyWaiters.push(({current, error}) => {
      if (error) reject(error);
      else if (current?.id !== id) reject(new Error('another change to the device finished first'));
      else if (current.state !== 'done') reject(new Error(current.error || current.state));
      else resolve(current);
    });
    began();
  });
}

/** The support bundle: made on the device, then saved by the browser. */
async function supportBundle() {
  applyBusy = true; actionLocal = {text: 'Making the support bundle…', tone: 'busy'}; renderLive();
  try {
    const result = await requestBundle();
    const current = await followApply(result.id);
    const path = bundlePath(current);
    if (!path) throw new Error('the device did not say where the bundle is');
    saveBlob(BUNDLE_FILE, await fetchSupportBundle(path));
    actionLocal = {text: `Support bundle downloaded as ${BUNDLE_FILE}.`, tone: 'ok'};
  } catch (e) { actionLocal = {text: `The support bundle was not downloaded: ${e.message}`, tone: 'bad'}; }
  applyBusy = false;
  render();
}

async function changePassword() {
  const d = confirmDialog('password');
  const password = await askPassword({title: d.title, text: d.text, ok: d.ok});
  if (password === null) return;
  applyBusy = true; actionLocal = {text: 'Changing the page password…', tone: 'busy'}; renderLive();
  try {
    const result = await requestPassword(password);
    try {
      await followApply(result.id);
      actionLocal = {text: 'Page password changed. The browser asks for the new one on its next request.', tone: 'ok'};
    } catch (e) {
      // The service stops taking the old password once the file changes, so
      // following the receipt with it can meet a sign-in refusal: the change
      // was made.
      if (!/401|authenticat|sign.?in/i.test(e.message)) throw e;
      actionLocal = {text: 'Page password changed: the device no longer takes the old one. Sign in with the new password when the browser asks.', tone: 'ok'};
    }
    toast(actionLocal.text);
  } catch (e) { actionLocal = {text: `The password was not changed: ${e.message}`, tone: 'bad'}; toast(actionLocal.text); }
  applyBusy = false;
  render();
}

function runAction(kind) {
  if (kind === 'shutdown') shutdown();
  else if (kind === 'reboot') reboot();
  else if (kind === 'restart-audio' || kind === 'restart-clock') restart(kind);
  else if (kind === 'bundle') supportBundle();
  else if (kind === 'password') changePassword();
}

function startApplyPolling() {
  if (applyPoll || !operatorRole(role)) return;
  const tick = async () => {
    try { applyStatus = await fetchApplyStatus(); }
    catch (e) {
      stopApplyPolling();
      if (settleWaiters({error: e})) return;
      toast(shutdownRequested ? 'The device is powering off; this page has lost its connection.' : rebootRequested ? 'The Pi is rebooting; this page reconnects by itself when it is back.' : `Lost track of the change in progress: ${e.message}`);
      return;
    }
    renderLive();
    if (applyFinished(applyStatus)) {
      stopApplyPolling();
      const current = applyStatus.current;
      if (current?.kind === 'reboot' && current.state !== 'done') rebootRequested = false;
      if (current?.kind === 'shutdown' && current.state !== 'done') shutdownRequested = false;
      if (!settleWaiters({current}) && current?.kind !== 'live') toast(applyLine(applyStatus));
      pollHealth();
    }
  };
  applyPoll = setInterval(tick, APPLY_POLL_MS);
  tick();
}
function stopApplyPolling() { clearInterval(applyPoll); applyPoll = null; }
/** Hand the outcome to whoever waits on it; whether anyone did. */
function settleWaiters(outcome) { const waiting = applyWaiters; applyWaiters = []; waiting.forEach(done => done(outcome)); return waiting.length > 0; }

async function loadLogs() {
  if (!health || logBusy || !operatorRole(role)) return;
  logBusy = true; render();
  const service = logService;
  try { logLive[service] = await fetchLogs(service, 200); }
  catch (e) { toast(`Could not read the logs: ${e.message}`); }
  finally { logBusy = false; render(); }
}

// -------------------------------------------------------------- rendering

const busyNow = () => { const status = applyStatus || health?.apply || null; return applyBusy || Boolean(status && (status.inFlight || status.pending)); };
const headphoneIds = () => config.buses.filter(bus => bus.kind === 'headphones').flatMap(bus => bus.outputIds);
/** The spare outputs, in order. */
const spareIds = () => config.outputs.map((o, n) => o.busId === null ? n : null).filter(n => n !== null);

/** The layouts a new speaker set can take, with what each needs and allows. */
function addSetLayouts() {
  const free = spareIds().length;
  return LAYOUTS.map(l => {
    const choices = subShareChoices(config, l.id);
    const size = Math.min(...choices.map(share => speakerSetSize(l.id, share)));
    return {id: l.id, label: l.label, subs: l.subs, choices, size: addSet?.layoutId === l.id && addSet.subShare ? speakerSetSize(l.id, addSet.subShare) : size, fits: size <= free};
  });
}

/** The Add speaker set form made consistent: a subwoofer choice the layout
 *  allows (shares the main sub when it can), and the first spare outputs
 *  when none are chosen yet, at most as many as the set takes. */
function freshAddSet(next) {
  const choices = subShareChoices(config, next.layoutId);
  const subShare = choices.includes(next.subShare) ? next.subShare : choices[0];
  const size = speakerSetSize(next.layoutId, subShare), spare = spareIds();
  const kept = next.outputIds.filter(i => spare.includes(i)).slice(0, size);
  const filled = [...kept, ...spare.filter(i => !kept.includes(i))].slice(0, size).sort((a, b) => a - b);
  return {...next, subShare, outputIds: filled};
}

/** What changing the main speakers' layout does to the added speaker sets, in words. */
function chooserNotes(layoutId) {
  const layout = LAYOUTS.find(l => l.id === layoutId);
  if (!layout || layout.subs) return [];
  return config.buses.filter(bus => bus.kind === 'speakers' && bus.subShare === 'main')
    .map(bus => `${bus.label} shares the main subwoofer; with no subwoofer in ${layout.label} it plays full range.`);
}

function rowsNow() {
  const choices = profileChoices(health);
  const profiles = (health?.profile?.profiles || []).filter(row => !row.user && (row.accepted || row.name === health.profile.selected))
    .map(row => ({name: row.name, description: row.description, live: row.name === health.profile.selected}));
  return presetRows({stored: presetStore.cache || {}, installed: userPresets(health), profiles, canApply: Boolean(health) && choices.available, cap: health ? userPresetCap(health) : null});
}

function meterNote() { return health ? (meterAbsence(health) || 'No level data.') : 'Not connected: no levels to show.'; }

function filterLogState() {
  const lines = (logLive[logService] || '').split(/\r?\n/).filter(Boolean);
  const q = logQuery.toLowerCase();
  const shown = q ? lines.filter(line => line.toLowerCase().includes(q)) : lines;
  return {
    logShown: !health ? 'Not connected: the logs are read from the device.' : !lines.length ? 'Nothing read yet.' : shown.length ? shown.join('\n') : 'No line contains that text.',
    logCount: lines.length ? `${shown.length} of ${lines.length} lines` : '',
  };
}

function viewState() {
  const choices = profileChoices(health), status = applyStatus || health?.apply || null, current = status?.current;
  const {logShown, logCount} = filterLogState();
  const main = config.buses.find(bus => bus.kind === 'speakers'), free = config.outputs.filter(o => o.busId === null).length;
  const mainSubs = main ? main.outputIds.filter(i => config.outputs[i].role === 'sub').length : 0;
  return {
    addSet, addSetLayouts: addSet ? addSetLayouts() : [], mainSubs, setsSwitchable: !health || monitorFlag(),
    sourcesEngine: health ? sourcesFlag() : null,
    stripsEngine: health ? stripsFlag() : null,
    usbReturnEngine: health ? usbReturnEngine(health) : null, danteTxEngine: health ? danteTxEngine(health) : null, deviceIo: deviceIo(health),
    returnHigh: returnHighNow(), txDirect: txDirectNow(), danteRxProblem: danteRxProblem(config, health), danteTxProblem: danteTxProblem(config, health),
    openStrip, stripBand,
    sourceChanges: sourceChanges(baseline, config, {engine: (!health || sourcesFlag()) && effectiveLive()?.state !== 'needs-apply', stripsEngine: !health || stripsFlag()}),
    chooserNotes: chooser?.mode === 'layout' ? chooserNotes(chooser.layoutId) : [],
    config, health, connected: Boolean(health), dante: health?.stack === 'dante', changes: changes(), rate: runningRate(health),
    cards: statusCards(health), rows: meterRows(meterBody, health?.audio?.inputs === 32), meterNote: meterNote(),
    meterCaption: 'Peak level over the last 50 ms, with a peak hold. A clip light stays on until it is cleared.',
    eqOpen, band, eqClipboard, eqImport, align, confirmResetAll, headphoneIds: headphoneIds(),
    route, setDetail, polarity: polarityNote(config),
    chooser, layouts: LAYOUTS.map(l => ({id: l.id, label: l.label, outputs: l.routing.length, fits: chooser?.mode === 'new' || l.routing.length <= (main?.outputIds.length || 0) + free})),
    facts: systemFacts(health), generated: health?.generated, big: prefs.big, busy: busyNow(), shutdownRequested, rebootRequested,
    actions: Array.isArray(health?.control?.apply?.actions) ? health.control.apply.actions : [], actionNote: actionLocal || actionNote(current),
    safety: monitorKind(health, 'monitor-limits') && monitor ? {limits: monitor.limits, notes: safetyNotes(monitor.limits), note: safetyNote, busy: busyNow(), sources: monitor.version >= 2} : null,
    sampleRate: operatorRole(role) && health?.stack === 'dante' && choices.available && offeredRates(health).length > 1
      ? {rates: offeredRates(health), rate: health?.audio?.sampleRate, note: rateNote, busy: busyNow(), follow: health?.danteFollow || null} : null,
    ptpTimestamps: operatorRole(role) && health?.clock?.timestamps?.changeable ? {...health.clock.timestamps, note: ptpTsNote, busy: busyNow()} : null,
    canApply: Boolean(health) && choices.available, applyReason: health && !choices.available ? (choices.reason || 'This device cannot switch presets.') : '',
    outage: terms().outage, presetRows: rowsNow(), editing: draftStoreName,
    applyLine: applyLine(status), applySteps: (current?.steps || []).map(step => ({ok: step.ok, detail: step.detail, label: applyStepLabel(step.name, current.stack || terms().stack)})),
    logServices: terms().logs, logService, logQuery, logBusy, logText: logLive[logService],
    logShown,
    logCount,
  };
}

function processorView(S) {
  const n = S.changes;
  const head = `<section class="panel draft-head"><div><span class="overline">Running on the device</span><strong id="running-name">${esc(health ? deviceModeLabel(health) : 'Not connected')}</strong></div>
    <div><span class="overline">Editing</span><strong>${esc(config.name)}</strong><span class="muted">${fresh ? 'New, not saved yet' : n ? `${n} unsaved change${n === 1 ? '' : 's'}` : 'No unsaved changes'}</span></div>
    <div class="toolbar"><button type="button" data-act="undo" ${history.canUndo ? '' : 'disabled'} title="Undo (Cmd or Ctrl + Z)" aria-label="Undo the last preset change">Undo</button>
      <button type="button" data-act="redo" ${history.canRedo ? '' : 'disabled'} title="Redo (Shift + Cmd or Ctrl + Z)" aria-label="Redo the change you undid">Redo</button>
      <button type="button" data-act="layout-open">Change speaker layout</button><button type="button" data-act="new-open">New preset</button></div></section>`;
  if (chooser) return head + chooserView(S);
  const tabs = [['outputs', 'Outputs'], ['routing', 'Routing'], ['sets', 'Speakers & headphones'], ['sources', 'Sources'], ['bass', 'Bass management']];
  const nav = `<nav class="subtabs" aria-label="Processor sections">${tabs.map(([id, label]) => `<button type="button" data-ptab="${id}" ${id === ptab ? 'aria-current="page"' : ''}>${label}</button>`).join('')}</nav>`;
  const view = ptab === 'routing' ? routingView(S) : ptab === 'sets' ? setsView(S) : ptab === 'sources' ? sourcesView(S) : ptab === 'bass' ? bassView(S) : outputsView(S);
  return head + nav + view;
}

/** Which control has the keyboard, so a redraw can hand it back. */
function focusKey(el) {
  if (!el || el === document.body) return null;
  const d = el.dataset || {};
  if (d.k) return {k: d.k, start: el.selectionStart ?? null, end: el.selectionEnd ?? null};
  if (d.f) return {f: d.f, i: d.i ?? ''};
  if (d.m) return {m: d.m, v: d.v ?? '', start: el.selectionStart ?? null, end: el.selectionEnd ?? null};
  if (d.ptab) return {ptab: d.ptab};
  if (d.act) return {act: d.act, v: d.v ?? '', i: d.i ?? ''};
  if (d.eqNode !== undefined) return {node: d.eqNode};
  if (d.sk) return {sk: d.sk, si: d.si ?? ''};
  if (d.seqH !== undefined) return {seq: d.seq, seqH: d.seqH};
  return el.id ? {id: el.id} : null;
}
function refocus(key) {
  if (!key) return;
  // The EQ editor is a pop-up outside the view; a control in either can hold the keyboard.
  const view = $('#eq-dialog').open ? $('#eq-dialog') : $('#view');
  const el = key.k ? [...view.querySelectorAll('[data-k]')].find(node => node.dataset.k === key.k)
    : key.f ? [...view.querySelectorAll('[data-f]')].find(node => node.dataset.f === key.f && (node.dataset.i ?? '') === key.i)
    : key.m ? [...view.querySelectorAll('[data-m]')].find(node => node.dataset.m === key.m && (node.dataset.v ?? '') === key.v)
    : key.ptab ? [...view.querySelectorAll('[data-ptab]')].find(node => node.dataset.ptab === key.ptab)
    : key.act ? [...view.querySelectorAll('[data-act]')].find(node => node.dataset.act === key.act && (node.dataset.v ?? '') === key.v && (node.dataset.i ?? '') === key.i)
    : key.node !== undefined ? view.querySelector(`[data-eq-node="${key.node}"]`)
    : key.sk ? [...view.querySelectorAll('[data-sk]')].find(node => node.dataset.sk === key.sk && node.dataset.si === key.si)
    : key.seqH !== undefined ? [...view.querySelectorAll('[data-seq-h]')].find(node => node.dataset.seq === key.seq && node.dataset.seqH === key.seqH)
    : document.getElementById(key.id);
  if (!el || el.disabled) return;
  el.focus({preventScroll: true});
  if (key.start !== null && key.start !== undefined && el.setSelectionRange) { try { el.setSelectionRange(key.start, key.end); } catch { /* not a text field */ } }
}

function render() {
  renderQueued = false;
  tab = settleTab(role, tab);
  endEqDrag(true);
  eqObserver?.disconnect();
  if (eqRaf) { cancelAnimationFrame(eqRaf); eqRaf = 0; }
  eqGeom = null; eqGridKey = ''; eqNodesCache = null;
  meterCache = null;
  const key = $('#view').contains(document.activeElement) || $('#eq-dialog').contains(document.activeElement) ? focusKey(document.activeElement) : null;
  const S = viewState();
  document.body.classList.toggle('big', prefs.big);
  for (const button of document.querySelectorAll('[data-tab]')) { if (button.dataset.tab === tab) button.setAttribute('aria-current', 'page'); else button.removeAttribute('aria-current'); }
  const view = $('#view');
  const sx = window.scrollX, sy = window.scrollY;
  const sameTab = view.dataset.tab === tab;
  const anchorEl = sameTab ? view.querySelector('[data-strip-editor]') : null;
  const anchorTop = anchorEl ? anchorEl.getBoundingClientRect().top : null;
  // Wide matrices scroll sideways on a phone: keep each one where it was.
  const sideways = sameTab ? [...view.querySelectorAll('.table-scroll')].map(el => el.scrollLeft) : [];
  syncMonitorStream();
  if (tab === 'control') renderControl();
  else { view.dataset.tab = tab; view.innerHTML = tab === 'status' ? statusView(S) : tab === 'system' ? systemView(S) : processorView(S); }
  if (tab === 'system') {
    bindDiscovery(view.querySelector('#discovery-panel'));
    loadGrid(view.querySelector('#grid-panel'));
  }
  if (sideways.some(x => x > 0)) view.querySelectorAll('.table-scroll').forEach((el, n) => { if (sideways[n]) el.scrollLeft = sideways[n]; });
  // The EQ editor opens over the page, large, as a pop-up.
  const eqDialog = $('#eq-dialog');
  const wasEqOpen = eqDialog.open;
  if (tab === 'processor' && !chooser && ptab === 'outputs' && eqOpen !== null) {
    eqDialog.innerHTML = eqView(S);
    if (!eqDialog.open) eqDialog.showModal();
    eqNodesCache = [...eqDialog.querySelectorAll('[data-eq-node]')];
    drawEq();
    eqObserver = new ResizeObserver(entries => { readEqGeometry(entries[0]?.contentRect); drawEq(); });
    eqObserver.observe($('#eq-display'));
  } else {
    eqOpen = null;
    if (eqDialog.open) eqDialog.close();
    eqDialog.innerHTML = '';
  }
  const nextKey = wasEqOpen && eqOpen === null && eqReturnFocus ? eqReturnFocus : key;
  if (eqOpen === null) eqReturnFocus = null;
  refocus(nextKey);
  renderChrome();
  if (sameTab) {
    const nextAnchor = anchorTop !== null ? view.querySelector('[data-strip-editor]') : null;
    const dy = nextAnchor ? (nextAnchor.getBoundingClientRect().top + window.scrollY) - (anchorTop + sy) : 0;
    const targetY = Math.max(0, sy + dy);
    if (window.scrollX !== sx || Math.abs(window.scrollY - targetY) >= 1) window.scrollTo(sx, targetY);
  }
  drawMeters(true);
}

// A redraw replaces the controls. Done in the middle of a click it would
// swallow the click (the button under the pointer is gone before it is
// released), and done before the keyboard focus has moved it would lose the
// Tab. So a redraw asked for by an edit waits: for the pointer to be let go,
// and for the event that asked for it to finish.
let renderQueued = false, pointerDown = false, afterPointer = false;
function requestRender() {
  if (renderQueued) return;
  renderQueued = true;
  if (pointerDown) afterPointer = true; else setTimeout(render, 0);
}
document.addEventListener('pointerdown', () => { pointerDown = true; }, true);
for (const type of ['pointerup', 'pointercancel']) document.addEventListener(type, () => { pointerDown = false; if (afterPointer) { afterPointer = false; setTimeout(render, 0); } }, true);

/** Everything outside the tab's own view: header, notices, the change bar. */
let lastNoticesHtml = null;
function renderChrome() {
  const shown = tabsShown(role, monitorOffered(health));
  for (const button of document.querySelectorAll('[data-tab]')) button.hidden = !shown.includes(button.dataset.tab);
  $('#signin').hidden = operatorRole(role);
  const pill = $('#pill'), state = pillState(health, access);
  $('#pill-text').textContent = state.text;
  pill.dataset.state = state.state; pill.title = state.title;
  const rate = health ? formatRate(health.audio?.sampleRate) : null;
  const rateBox = $('#format-rate');
  if (rateBox) {
    rateBox.textContent = rate || '—';
    rateBox.dataset.empty = rate ? 'false' : 'true';
    rateBox.title = rate ? `Sample rate: ${rate}` : 'Sample rate unknown';
  }
  const channels = $('#format-channels');
  if (channels) channels.textContent = `${health?.audio?.inputs ?? 16} in, ${health?.audio?.outputs ?? 16} out`;
  const name = deviceName(health);
  document.title = name || 'USB-AoIP';
  const brand = $('#brand-device');
  brand.textContent = name && name !== 'USB-AoIP' ? name : ''; brand.hidden = !brand.textContent;
  // A reboot asked for from here is said until the device answers again.
  const notices = [...pageNotices(health, access), ...(rebootRequested && !health ? [{id: 'reboot', severity: 'info', text: 'The Pi is rebooting. This page reconnects by itself when it answers again.'}] : [])];
  const html = notices.map(n => n.severity === 'info' ? `<p class="banner note" data-notice="${esc(n.id)}">${esc(n.text)}</p>`
    : `<p class="banner ${n.severity === 'bad' ? 'bad' : 'warn'}" data-notice="${esc(n.id)}"><strong>${n.severity === 'bad' ? 'Problem' : 'Warning'}:</strong> ${esc(n.text.replace('System & presets', 'System'))}</p>`).join('');
  if (html !== lastNoticesHtml) { lastNoticesHtml = html; const box = $('#page-notices'); box.innerHTML = html; box.hidden = !html; }
  renderBar();
}

const BAR_BUTTONS = {discard: ['Discard', ''], keep: ['Keep changes', 'primary'], 'save-as': ['Save as…', ''], apply: ['Apply and restart audio', 'primary'], save: ['Save', 'primary']};
let lastBarHtml = null;
function renderBar() {
  const bar = $('#change-bar');
  const state = changeBar({connected: Boolean(health), applyAvailable: profileChoices(health).available, live: effectiveLive(), changes: changes(), fresh,
    outage: terms().outage, running: health ? deviceModeLabel(health) : null});
  // A preset that is simply not the running one is said where presets are edited, not on every tab.
  const open = operatorRole(role) && state.kind !== 'none' && !(state.kind === 'not-running' && tab !== 'processor');
  const status = applyStatus || health?.apply || null, working = busyNow();
  const html = !open ? '' : `<div class="bar-inner kind-${state.kind}"><div role="status"><span><strong>${esc(state.text)}</strong> ${esc(state.detail)}</span>
      ${working ? `<span class="muted">${esc(applyLine(status))}</span>` : liveLine ? `<span class="warn-text">${esc(liveLine)}</span>` : ''}</div>
    <div class="toolbar">${state.buttons.map(id => `<button type="button" class="${BAR_BUTTONS[id][1]}" data-bar="${id}" ${working ? 'disabled' : ''}>${BAR_BUTTONS[id][0]}</button>`).join('')}</div></div>`;
  if (html === lastBarHtml) return;
  lastBarHtml = html;
  bar.innerHTML = html; bar.hidden = !open;
  document.body.classList.toggle('has-bar', open);
}

/** After a health poll: redraw what the device's state shows, and nothing a person may be typing in. */
function renderLive() {
  renderChrome();
  if (tab === 'status') {
    const S = viewState();
    S.cards.forEach(card => {
      const node = document.querySelector(`[data-card="${card.id}"]`);
      if (!node) return;
      const [, value, detail] = node.children;
      if (value.textContent !== card.value) value.textContent = card.value;
      if (detail.textContent !== card.detail) detail.textContent = card.detail;
      node.className = `card state-${card.state || 'plain'}`;
      const stateNode = node.querySelector('.card-state');
      if (Boolean(stateNode) !== Boolean(card.stateText)) render(); else if (stateNode && stateNode.textContent !== card.stateText) stateNode.textContent = card.stateText;
    });
    drawMeters(true);
  } else if (tab === 'processor') {
    const node = $('#running-name');
    if (node) node.textContent = health ? deviceModeLabel(health) : 'Not connected';
  } else if (tab === 'control') {
    // The Control Room follows its own poll (refreshMonitor); a receipt may change what Set can do.
    renderControl();
  } else {
    const S = viewState(), view = $('#view');
    const selection = document.getSelection();
    if (selection && !selection.isCollapsed && view.contains(selection.anchorNode)) return;
    const actions = actionsPanel(S), safety = safetyPanel(S), ptpTs = clockTimestampsPanel(S), rates = sampleRatePanel(S);
    // The Actions, Level safety, Clock timestamps and Sample rate panels come and go with the device's lists: a redraw puts them in or takes them out.
    if (Boolean(actions) !== Boolean(view.querySelector('#actions-panel')) || Boolean(safety) !== Boolean(view.querySelector('#safety-panel')) || Boolean(ptpTs) !== Boolean(view.querySelector('#clock-timestamps-panel')) || Boolean(rates) !== Boolean(view.querySelector('#sample-rate-panel'))) { if (!view.contains(document.activeElement)) render(); return; }
    const panels = [['#device-panel', devicePanel(S)], ...(rates ? [['#sample-rate-panel', rates]] : []), ...(safety ? [['#safety-panel', safety]] : []), ...(ptpTs ? [['#clock-timestamps-panel', ptpTs]] : []), ...(actions ? [['#actions-panel', actions]] : []), ['#presets-panel', presetsPanel(S)], ...(health ? [['#change-panel', lastChangePanel(S)]] : [])];
    for (const [id, html] of panels) {
      const node = view.querySelector(id);
      if (!node) { if (!view.contains(document.activeElement)) render(); return; }
      // Compared as the browser writes it back, so an unchanged panel is not replaced on every poll.
      if (node.outerHTML === serialised(html)) continue;
      if (!node.contains(document.activeElement)) { node.outerHTML = html; continue; }
      // The button just pressed keeps the keyboard; its note and its buttons' states still follow the device.
      if (id === '#actions-panel') patchActions(node, html);
    }
  }
}

function serialised(html) { const t = document.createElement('template'); t.innerHTML = html; return t.innerHTML; }

/** The Actions panel brought up to date without replacing its controls. */
function patchActions(node, html) {
  const fresh = document.createElement('template'); fresh.innerHTML = html;
  const next = fresh.content.firstElementChild, note = node.querySelector('.action-note'), nextNote = next.querySelector('.action-note');
  note.className = nextNote.className; if (note.textContent !== nextNote.textContent) note.textContent = nextNote.textContent;
  const buttons = [...node.querySelectorAll('button[data-v]')], nextButtons = [...next.querySelectorAll('button[data-v]')];
  if (buttons.map(b => b.dataset.v).join() !== nextButtons.map(b => b.dataset.v).join()) return;
  buttons.forEach((button, i) => { button.disabled = nextButtons[i].disabled; if (button.textContent !== nextButtons[i].textContent) button.textContent = nextButtons[i].textContent; });
}

// ----------------------------------------------------------- Control Room
//
// A knob move is POST /api/monitor through the sender (one in flight, at most
// every 30 ms while dragging, the final value on release). The page shows its
// own value at once (overlay) and the owner's once the owner reports the seq
// it was written under. The tab is redrawn in place (morph), so a knob being
// dragged or a field being typed in keeps its element and its focus.

function monitorFingerprint() {
  if (!monitor) return 'none';
  if (!monitor.available) return `off:${monitor.reason}:${JSON.stringify(monitor.limits)}`;
  return JSON.stringify([monitor.limits, monitor.version, monitor.sources, monitor.sets, monitor.effective, health?.device?.danteRx ?? 16, [...overlay.entries.entries()].map(([k, e]) => [k, e.value])]);
}

async function refreshMonitor() {
  if (!health || monitorReading) return;
  monitorReading = true;
  let body = null;
  try { body = await fetchMonitor(); } finally { monitorReading = false; }
  applyMonitor(body);
}

/** One GET /api/monitor answer, polled or pushed (monitorStream): the same path either way. */
function applyMonitor(body) {
  if (!health) return;
  const next = reduceMonitor(body);
  if (next) {
    monitor = next;
    if (next.available) overlay.settle(next.effective.seq, Date.now());
  }
  if (tab === 'control') {
    // Keep the operator on Control Room across brief restarts (e.g. rate switch or
    // preset apply) whenever the device's engine supports the monitor; SSE restores it.
    if (monitor && !monitor.available && operatorRole(role) && !monitorEngine(health)) { toast(`The Control Room is not available: ${monitor.reason || 'the device did not say why'}`); tab = 'status'; render(); }
    else if (knobDrag?.moved) return;
    else if (monitorFingerprint() !== lastMonitorFp || $('#view').dataset.tab !== 'control') renderControl();
  } else if (tab === 'system') renderLive();
}
// The Control Room's event stream: open while the tab is on screen and the
// device offers (or supports) the monitor; the poll below stands in while it is
// not healthy (no EventSource, refused, reconnecting).
// Made at the first sync (render may run before this line is reached).
let monitorStream = null;
function monitorStreamWanted() { return tab === 'control' && (monitorOffered(health) || monitorEngine(health)) && !document.hidden; }
function syncMonitorStream() {
  monitorStream ??= new MonitorStream({onMonitor: applyMonitor});
  monitorStream.want(monitorStreamWanted());
}
setInterval(() => {
  syncMonitorStream();
  if (monitorStreamWanted() && !monitorStream.healthy) refreshMonitor();
}, MONITOR_POLL_MS);

function controlHtml() {
  if (!operatorRole(role) && (!monitorOffered(health) || (monitor && !monitor.available))) {
    crModel = null;
    return controlUnavailableView(monitorOffered(health) ? monitor.reason : health?.control?.monitor?.reason || '');
  }
  if (!monitor?.available) {
    crModel = null;
    const reason = monitor && !monitor.available ? monitor.reason : '';
    return `<p class="muted">${reason ? `Control Room reconnecting (${esc(reason)})…` : 'Reading the Control Room from the device…'}</p>`;
  }
  // The monitor role reads no presets: the labels are the device's own.
  const operator = operatorRole(role);
  crModel = controlRoom({model: monitor, values: monitorValues(monitor, overlay), labels: setLabels(monitor.sets, operator ? presetForLiveProfile(health)?.document : null),
    meters: outputMeters(freshMeters()?.['to-network'] || null, liveDanteTxMap()), keysOpen: crKeys, refOpen: crRefOpen, groups: crGroups, groupEdit: crGroupEdit, busy: busyNow(),
    preMeters: Boolean(freshPre()), overview: prefs.overview, canStore: operator, danteRx: Math.max(1, Math.min(32, Number(health?.device?.danteRx) || 16))});
  return controlRoomView(crModel, {sourceTrimsOpen: crSourceTrimsOpen});
}

function renderControl() {
  if (tab !== 'control') return;
  meterCache = null;
  lastMonitorFp = monitorFingerprint();
  const view = $('#view'), html = controlHtml();
  if (view.dataset.tab !== 'control') { view.dataset.tab = 'control'; view.innerHTML = html; }
  else { const t = document.createElement('template'); t.innerHTML = html; morphChildren(view, t.content); }
  applyVars(view);
  drawMeters(true);
}

/** Bring `node` to `next` without replacing it: attributes, text, an unfocused field's value, then the children. */
function morph(node, next) {
  if (node.nodeType !== 1) { if (node.nodeValue !== next.nodeValue) node.nodeValue = next.nodeValue; return; }
  // The style attribute holds what script set (meter levels, angles, places): it is not the view's.
  for (const {name} of [...node.attributes]) if (name !== 'style' && !next.hasAttribute(name)) node.removeAttribute(name);
  for (const {name, value} of [...next.attributes]) if (node.getAttribute(name) !== value) node.setAttribute(name, value);
  if (node.tagName === 'INPUT' && node !== document.activeElement) { const value = next.getAttribute('value') ?? ''; if (node.value !== value) node.value = value; }
  morphChildren(node, next);
  if (node.tagName === 'SELECT' && node !== document.activeElement) {
    const sel = next.querySelector('option[selected]');
    const value = sel ? sel.getAttribute('value') ?? sel.textContent : '';
    if (value && node.value !== value) node.value = value;
  }
}
function morphChildren(parent, next) {
  const have = [...parent.childNodes], want = [...next.childNodes];
  want.forEach((w, i) => {
    const h = have[i];
    if (!h) parent.append(w.cloneNode(true));
    else if (h.nodeType !== w.nodeType || h.nodeName !== w.nodeName || (h.id || '') !== (w.id || '')) parent.replaceChild(w.cloneNode(true), h);
    else morph(h, w);
  });
  have.slice(want.length).forEach(h => h.remove());
}

/** The numbers the Control Room's view leaves to script: the knob's angle, a tile's place. */
function applyVars(root) {
  for (const el of root.querySelectorAll('[data-rot]')) el.style.setProperty('--rot', `${el.dataset.rot}deg`);
  for (const el of root.querySelectorAll('[data-x]')) { el.style.setProperty('--x', `${el.dataset.x}%`); el.style.setProperty('--y', `${el.dataset.y}%`); }
}

function buildControlMeterCache() {
  return {
    tab: 'control',
    cards: crModel.cards.map(c => ({
      key: c.key,
      peakEl: document.getElementById(`crp-${c.key}`),
      peakText: null,
      outputs: c.outputs.map(o => ({
        n: o.n,
        el: document.getElementById(`crm-${c.key}-${o.n}`),
        clipEl: document.getElementById(`cro-${c.key}-${o.n}`),
        level: null, hold: null, held: null, noData: null, clipped: null,
      })),
    })),
    rooms: crModel.rooms.flatMap(r => [...r.tiles, ...r.loose].map(t => ({
      n: t.n, el: document.getElementById(`crt-${r.id}-${t.n}`),
      level: null, hold: null, held: null, noData: null,
    }))),
    setSwitch: crModel.setSwitch.filter(s => s.meter).map(s => ({
      el: document.getElementById(`crs-${s.id}`),
      outs: monitor.sets.find(set => set.id === s.id)?.outputs || [],
      level: null, hold: null, held: null, noData: null,
    })),
    sources: (crModel.sources?.rows || []).filter(row => monitor.sources.some(s => s.id === row.id)).map(row => {
      const src = monitor.sources.find(s => s.id === row.id);
      return {id: row.id, from: src.from, first: src.first, width: src.width, el: document.getElementById(`crsm-${row.id}`),
        textEl: document.getElementById(`crsp-${row.id}`), text: null, over: null, level: null, hold: null, held: null, noData: null};
    }),
    clipsBtns: [...document.querySelectorAll('[data-clips]')],
    anyClip: null,
  };
}

/** One source's meter and its words: the loudest of its channels, with the gain it is given added to the words. */
function patchSourceMeter(entry, gainDb) {
  const bank = srcShown?.[entry.from] || null;
  const peak = sourcePeakDb(bank, entry.first, entry.width);
  const hold = bank && peak !== null ? Math.max(...bank.slice(entry.first, entry.first + entry.width).map(ch => ch.hold)) : null;
  patchMeter(entry, peak === null ? null : {peak, hold}, peak === null);
  if (!entry.textEl) return;
  const readout = sourceReadout(peak, gainDb, FLOOR_DB);
  if (entry.text !== readout.text) { entry.text = readout.text; entry.textEl.textContent = readout.text; }
  if (entry.over !== readout.over) { entry.over = readout.over; entry.textEl.classList.toggle('warn-text', readout.over); entry.textEl.classList.toggle('muted', !readout.over); }
}

function drawControlMeters(bank, pre = null) {
  if (meterCache?.tab !== 'control') meterCache = buildControlMeterCache();
  const cache = meterCache;
  for (const c of cache.cards) {
    let peak = -Infinity;
    for (const o of c.outputs) {
      const ch = bank?.[o.n];
      patchMeter(o, ch, !bank);
      if (ch) peak = Math.max(peak, ch.peak);
    }
    const text = peakText(bank ? peak : null);
    if (c.peakEl && c.peakText !== text) { c.peakText = text; c.peakEl.textContent = text; }
  }
  // The overview's tiles: the tap the Pre / Post switch picked (post without one).
  const tiles = crModel.overviewPre ? pre : bank;
  for (const t of cache.rooms) patchMeter(t, tiles?.[t.n], !tiles);
  for (const s of cache.setSwitch) {
    const loud = bank ? Math.max(FLOOR_DB, ...s.outs.map(o => bank[o.n]?.peak ?? FLOOR_DB)) : null;
    patchMeter(s, loud === null ? null : {peak: loud, hold: FLOOR_DB}, !bank);
  }
  if (cache.sources.length) {
    const trims = monitorValues(monitor, overlay).srcTrim || {};
    for (const entry of cache.sources) patchSourceMeter(entry, trims[entry.id] ?? 0);
  }
  const anyClip = holds['to-network'].anyClip;
  if (cache.anyClip !== anyClip) {
    cache.anyClip = anyClip;
    for (const button of cache.clipsBtns) button.hidden = !anyClip;
  }
}

const cardOf = key => crModel?.cards.find(c => c.key === key) || null;
const roomOf = id => crModel?.rooms.find(r => r.id === id) || null;

/** One change to the monitor: shown at once, sent by the sender. */
function change(body, {immediate = true} = {}) {
  if (!monitor?.available) return;
  // What the selection becomes is worked out from what is shown now, before the overlay moves.
  const selection = monitor.version >= 2 ? selectionKeys(body, monitorValues(monitor, overlay)) : {};
  if (sender.submit(patchKey(body), body, {immediate, repeat: sourcePress(body) || 'talk' in body})) {
    for (const [key, value] of Object.entries(patchKeys(body))) overlay.set(key, value);
    for (const [key, value] of Object.entries(selection)) overlay.setVia(key, value, body);
  }
  renderControl();
}
/** A source's trim or a headphone cue, typed or stepped. */
function setSourceTrim(id, value, options) {
  if ((monitor?.version ?? 1) < 2 || !monitor.sources.some(src => src.id === id)) return;
  change(setSourceTrimPatch(id, value, monitor.limits.srcMaxDb), options);
}
function setCue(set, id, value, options) {
  if ((monitor?.version ?? 1) < 2 || !(id in (monitorValues(monitor, overlay).sel[set] || {}))) return;
  change(setCueDbPatch(set, id, value, monitor.limits.srcMaxDb), options);
}
function setLevel(c, value, options) {
  if (!c) return;
  const level = clampLevel(value, c.maxDb);
  if (level === c.level && options?.immediate === false) return;
  change(setPatch(c.ids, {levelDb: level}), options);
}

/** A reference level and note, root's: a request to the applier, followed to its receipt. */
async function storeReference(c, levelDb, note) {
  if (!c || monitor?.limits.lock || !operatorRole(role)) return;
  if (/[^\x20-\x7E]|["\\]/.test(note) || note.length > 64) { toast('A note is at most 64 plain characters, without quotes or backslashes.'); renderControl(); return; }
  applyBusy = true; renderControl();
  try {
    const result = await requestMonitorReference(c.refSet, levelDb, note);
    await followApply(result.id);
    toast(`Reference for ${c.title} stored: ${dbWords(levelDb)}${note ? ` · ${note}` : ''}.`);
  } catch (e) { toast(`The reference was not stored: ${e.message}`); }
  applyBusy = false;
  await refreshMonitor();
}

/** PTP timestamping mode (software | auto | hardware): restarts the clock and audio. */
async function changePtpTimestamps(mode) {
  if (!operatorRole(role)) return;
  const ts = health?.clock?.timestamps;
  if (!ts?.changeable || ts.mode === mode) return;
  if (mode === 'hardware' && !ts.hardwareAvailable) return;
  const labels = {software: 'Software', auto: 'Auto', hardware: 'Hardware'};
  const drop = effectiveLive()?.previewing ? ' Changes you have not kept will be dropped.' : '';
  const ok = await ask({
    title: `Switch clock timestamps to ${labels[mode] || mode}?`,
    text: `The clock service and audio service restart on the same preset: ${terms().outage}.${drop}`,
    ok: `Use ${labels[mode] || mode}`,
  });
  if (!ok) return;
  applyBusy = true; ptpTsNote = {text: `Switching to ${labels[mode] || mode}…`, tone: 'busy'}; render();
  try {
    const result = await requestPtpTimestamps(mode);
    await followApply(result.id);
    ptpTsNote = {text: `Clock timestamps set to ${labels[mode] || mode}.`, tone: 'ok'};
    toast(ptpTsNote.text);
  } catch (e) { ptpTsNote = {text: `Not changed: ${e.message}`, tone: 'bad'}; toast(ptpTsNote.text); }
  applyBusy = false;
  await pollHealth();
  render();
}

/** The sample rate, from the page: confirmed, queued, followed to its receipt.
 *  The applier restarts the endpoint and asks the Mac to follow. */
async function changeRate(rate) {
  if (!operatorRole(role) || health?.stack !== 'dante') return;
  if (!offeredRates(health).includes(rate) || health?.audio?.sampleRate === rate || busyNow()) return;
  const to = formatRate(rate) || `${rate} Hz`, from = formatRate(health?.audio?.sampleRate) || 'the current rate';
  const drop = effectiveLive()?.previewing ? ' Changes you have not kept will be dropped.' : '';
  const ok = await ask({
    title: `Switch the sample rate to ${to}?`,
    text: `Audio restarts at ${to} instead of ${from}: ${terms().outage}. The Mac’s USB-AoIP is asked to follow, and the Dante devices too when Follow is on. Stop playback first.${drop}`,
    ok: `Switch to ${to}`,
  });
  if (!ok) return;
  applyBusy = true; rateNote = {text: `Switching to ${to}…`, tone: 'busy'}; render();
  try {
    const result = await requestRate(rate);
    await followApply(result.id);
    rateNote = {text: `Sample rate set to ${to}.`, tone: 'ok'};
    toast(rateNote.text);
  } catch (e) { rateNote = {text: `Not changed: ${e.message}`, tone: 'bad'}; toast(rateNote.text); }
  applyBusy = false;
  await pollHealth();
  render();
}

/** Whether the managed Dante devices follow the Pi's rate: takes effect at once,
 *  no restart. Turning it on asks first, as a second controller would fight it. */
async function changeFollow() {
  const follow = health?.danteFollow;
  if (!operatorRole(role) || !follow?.available || busyNow()) return;
  const on = !follow.on;
  if (on && !await ask({
    title: 'Let the Pi set the Dante devices’ rate?',
    text: 'After a rate change from the Mac’s USB-AoIP or this page, the Pi sets the managed Dante devices to match. Quit Dante Switcher on the Mac first: two rate controllers fight each other.',
    ok: 'Turn on',
  })) return;
  applyBusy = true; rateNote = {text: 'Saving…', tone: 'busy'}; render();
  try {
    await requestDanteFollow(on);
    rateNote = {text: `Dante devices follow: ${on ? 'on' : 'off'}.`, tone: 'ok'};
  } catch (e) { rateNote = {text: `Not changed: ${e.message}`, tone: 'bad'}; }
  toast(rateNote.text);
  applyBusy = false;
  await pollHealth();
  render();
}

/** Level safety, root's: a request to the applier, followed to its receipt. */
async function changeLimits(fields) {
  if (!operatorRole(role)) return;
  applyBusy = true; safetyNote = {text: 'Asking the device…', tone: 'busy'}; render();
  try {
    const result = await requestMonitorLimits(fields);
    await followApply(result.id);
    safetyNote = {text: 'Level safety changed on the device.', tone: 'ok'};
  } catch (e) { safetyNote = {text: `Not changed: ${e.message}`, tone: 'bad'}; }
  applyBusy = false;
  await refreshMonitor();
  render();
}

function controlClick(spec, event) {
  const [op, a, b] = spec.split(';');
  if (!monitor?.available || !crModel) return;
  const values = monitorValues(monitor, overlay), c = cardOf(a), additive = event.metaKey || event.ctrlKey;
  const outs = text => String(text).split(',').map(Number).filter(Number.isInteger);
  switch (op) {
    case 'source-trims': crSourceTrimsOpen = !crSourceTrimsOpen; break;
    case 'keys': crKeys = !crKeys; break;
    // The monitor role never draws the button; the check here keeps it so.
    case 'edit-sources': if (!operatorRole(role)) return; tab = 'processor'; ptab = 'sources'; render(); return;
    case 'ref-toggle': crRefOpen = {...crRefOpen, [a]: !crRefOpen[a]}; break;
    case 'step': setLevel(c, c.level + Number(b) * BUTTON_STEP_DB); return;
    case 'to-ref': setLevel(c, c.ref); return;
    case 'dim': change(setPatch(c.ids, {dim: !c.dim})); return;
    case 'mute': change(setPatch(c.ids, {mute: !c.mute})); return;
    case 'set-ref': storeReference(c, c.level, c.note); return;
    case 'fold': change({set: c.refSet, fold: b}); return;
    case 'subs': change({subs: !values.subs}); return;
    case 'trim-step': change({set: a, trimDb: clampTrim(values.sets[a].trimDb + Number(b) * TRIM_STEP_DB)}); return;
    case 'active': change({active: a}); return;
    // Sources (a version 2 monitor): one source per set unless its Sum is on.
    case 'src': {
      const col = crModel.sources?.columns.find(x => x.id === a), cell = crModel.sources?.rows.find(r => r.id === b)?.cells.find(x => x.set === a);
      if (!col || !cell || !cell.offered || cell.locked) return;
      change(col.sum ? toggleSourcePatch(a, b, !cell.on) : selectSourcePatch(a, b)); return;
    }
    case 'sum': { const col = crModel.sources?.columns.find(x => x.id === a); if (col && !col.following) change(setSumPatch(a, !col.sum)); return; }
    case 'follow': { const col = crModel.sources?.columns.find(x => x.id === a); if (col && col.follow !== null) change(setFollowPatch(a, !col.follow)); return; }
    case 'src-trim-step': if (values.srcTrim && a in values.srcTrim) setSourceTrim(a, values.srcTrim[a] + Number(b) * TRIM_STEP_DB); return;
    case 'cue-step': { const [src, dir] = String(b).split(','); const cue = values.sel?.[a]?.[src]; if (cue !== undefined) setCue(a, src, cue + Number(dir) * TRIM_STEP_DB); return; }
    case 'talk': if (crModel.talkback) change({talk: !crModel.talkback.on}); return;
    case 'talk-db-step': if (crModel.talkback) change(setTalkDbPatch(crModel.talkback.db + Number(a) * TRIM_STEP_DB)); return;
    case 'solo': case 'group-solo': { const r = roomOf(a); if (r) change({solo: soloPress(values.solo, r.setOuts, outs(b), additive)}); return; }
    case 'out-mute': case 'group-mute': change({outMute: mutePress(values.outMute, outs(b))}); return;
    case 'clear-solo': change({clearSolo: true}); return;
    case 'clear-clips': holds['to-network'].clearClips(); meterShown?.['to-network']?.forEach(channel => { channel.clip = false; }); break;
    case 'group-new': crGroupEdit = {set: a, name: '', outs: []}; break;
    case 'group-cancel': crGroupEdit = null; break;
    case 'pick': if (crGroupEdit) { const n = Number(b); crGroupEdit.outs = crGroupEdit.outs.includes(n) ? crGroupEdit.outs.filter(x => x !== n) : [...crGroupEdit.outs, n]; } break;
    case 'group-save':
      if (crGroupEdit?.outs.length) { crGroups = addGroup(crGroups, a, crGroupEdit.name, crGroupEdit.outs); if (!saveGroups(crGroups)) toast('This browser will not remember the group.'); crGroupEdit = null; }
      break;
    case 'group-remove': crGroups = removeGroup(crGroups, a, b); saveGroups(crGroups); break;
    case 'overview': prefs = {...prefs, overview: a === 'post' ? 'post' : 'pre'}; if (!savePrefs(prefs)) toast('This browser will not remember the setting.'); break;
    default: return;
  }
  renderControl();
}

/** A typed value in the Control Room or the Level safety panel. */
function controlField(m, v, text) {
  if (m === 'group-name') return;
  if (m === 'talk-in') { const n = Number(text); if (Number.isInteger(n) && n >= 0) change({talkIn: n}); return; }
  const value = m === 'note' ? null : parseNumber(text);
  if (value !== null && Number.isNaN(value)) { toast('Type a level in dB, like -18.5.'); if (tab === 'control') renderControl(); else render(); return; }
  const c = cardOf(v);
  switch (m) {
    case 'level': setLevel(c, value); return;
    case 'trim': change({set: v, trimDb: clampTrim(value)}); return;
    case 'ref': if (c) storeReference(c, clampLevel(value, c.maxDb), c.note); return;
    case 'note': if (c) storeReference(c, c.ref, text.trim()); return;
    case 'src-trim': setSourceTrim(v, value); return;
    case 'cue': { const [set, src] = v.split(','); setCue(set, src, value); return; }
    case 'talk-db': if (crModel?.talkback) change(setTalkDbPatch(value)); return;
    case 'sf-src-max': if (monitor) changeLimits({srcMaxDb: clampSrcMax(value)}); return;
    case 'sf-max': if (monitor) changeLimits({maxDb: clampMax(value)}); return;
    case 'sf-start-db': if (monitor) changeLimits({startDb: clampLevel(value, monitor.limits.maxDb)}); return;
    default:
  }
}

/** The Control Room's keys. True when the key was the Control Room's. */
function controlKey(event, typing) {
  if (!crModel || document.querySelector('dialog[open]')) return false;
  const arrow = {ArrowUp: 1, ArrowRight: 1, ArrowDown: -1, ArrowLeft: -1}[event.key];
  const knob = event.target.closest?.('[data-knob]');
  if (knob) {
    const c = cardOf(knob.dataset.knob);
    if (arrow) { event.preventDefault(); setLevel(c, c.level + arrow * KEY_STEP_DB); return true; }
    if (event.key === 'PageUp' || event.key === 'PageDown') { event.preventDefault(); setLevel(c, c.level + (event.key === 'PageUp' ? 3 : -3)); return true; }
    if (event.key === 'Home') { event.preventDefault(); setLevel(c, LEVEL_MIN); return true; }
  }
  const focus = document.activeElement;
  if (typing || event.metaKey || event.ctrlKey || event.altKey || !(focus === document.body || $('#view').contains(focus))) return false;
  const first = crModel.cards[0], k = event.key;
  let hit = true;
  if (k === '?') { crKeys = !crKeys; renderControl(); }
  else if (k === 'Escape') { if (crModel.anySolo) change({clearSolo: true}); else hit = false; }
  else if (!first) hit = false;
  else if (k === 'ArrowUp' || k === 'ArrowDown') setLevel(first, first.level + (k === 'ArrowUp' ? 1 : -1) * BUTTON_STEP_DB);
  else if (k === 'm' || k === 'M') change(setPatch(first.ids, {mute: !first.mute}));
  else if (k === 'd' || k === 'D') change(setPatch(first.ids, {dim: !first.dim}));
  else if (k === 'r' || k === 'R') setLevel(first, first.ref);
  else if ((k === 't' || k === 'T') && crModel.talkback) change({talk: !crModel.talkback.on});
  else if (/^[0-9]$/.test(k) && crModel.several) {
    const n = Number(k), sets = crModel.setSwitch;
    if (n === 0) change({active: 'all'}); else if (n < sets.length) change({active: sets[n - 1].id}); else hit = false;
  } else hit = false;
  if (hit) event.preventDefault();
  return hit;
}

function patchDraggedCard(drag) {
  drag.raf = 0;
  const c = cardOf(drag.key);
  if (!c) return;
  const level = drag.level, angle = knobAngle(level);
  drag.node.dataset.rot = String(angle);
  drag.node.style.setProperty('--rot', `${angle}deg`);
  drag.node.setAttribute('aria-valuenow', String(level));
  drag.node.setAttribute('aria-valuetext', dbWords(level));
  if (drag.levelEl && drag.levelEl !== document.activeElement) drag.levelEl.value = dbWords(level);
  if (drag.stateEl) {
    const st = stateLine({playing: c.playing, mute: c.mute, dim: c.dim, talkDim: c.talkDim, level, dimDb: c.dimDb, ref: c.ref, note: c.note});
    drag.stateEl.textContent = st.text;
    drag.stateEl.className = `cr-state${st.tone ? ` tone-${st.tone}` : ''}`;
  }
  if (drag.ledEls?.length) {
    const leds = ledRing(level, {maxDb: c.maxDb, ref: c.ref, dim: c.dim || c.talkDim, mute: c.mute});
    for (let k = 0; k < drag.ledEls.length; k += 1) drag.ledEls[k].className = `led${leds[k] ? ` ${leds[k]}` : ''}`;
  }
  if (c.trims && drag.trimEls?.length) {
    c.trims.forEach((s, idx) => {
      if (drag.trimEls[idx]) drag.trimEls[idx].textContent = `plays at ${dbWords(level + s.trim)}`;
    });
  }
}

// The knob: 0.25 dB a pixel while dragged (past a 5 px dead-zone), the last value sent on release.
document.addEventListener('pointerdown', event => {
  const node = event.target.closest?.('[data-knob]');
  if (!node || event.button !== 0 || tab !== 'control') return;
  const c = cardOf(node.dataset.knob);
  if (!c) return;
  event.preventDefault();
  if (event.pointerType === 'touch') {
    if (document.activeElement && document.activeElement !== document.body) document.activeElement.blur?.();
  } else {
    node.focus({preventScroll: true});
  }
  const cardEl = document.getElementById(`cr-card-${c.key}`);
  knobDrag = {
    key: c.key, x0: event.clientX, y0: event.clientY, v0: c.level, level: c.level, moved: false,
    pointerId: event.pointerId, node, raf: 0,
    levelEl: cardEl?.querySelector('.cr-level') || null,
    stateEl: cardEl?.querySelector('.cr-state') || null,
    ledEls: cardEl ? [...cardEl.querySelectorAll('.cr-ring .led')] : [],
    trimEls: cardEl ? [...cardEl.querySelectorAll('.cr-trim-name .muted')] : [],
  };
  node.setPointerCapture(event.pointerId);
});
document.addEventListener('pointermove', event => {
  if (!knobDrag || event.pointerId !== knobDrag.pointerId) return;
  if (!knobDrag.moved) {
    if (Math.hypot(event.clientX - knobDrag.x0, event.clientY - knobDrag.y0) < 5) return;
    knobDrag.moved = true;
    knobDrag.y0 = event.clientY;
  }
  const c = cardOf(knobDrag.key);
  if (!c) return;
  const level = clampLevel(knobDrag.v0 + (knobDrag.y0 - event.clientY) * DRAG_DB_PER_PX, c.maxDb);
  if (level === knobDrag.level) return;
  knobDrag.level = level;
  c.level = level;
  const body = setPatch(c.ids, {levelDb: level});
  if (sender.submit(patchKey(body), body, {immediate: false})) {
    for (const [key, value] of Object.entries(patchKeys(body))) overlay.set(key, value);
  }
  if (!knobDrag.raf) knobDrag.raf = requestAnimationFrame(() => { if (knobDrag) patchDraggedCard(knobDrag); });
});
function endKnob(event) {
  if (!knobDrag || (event && event.pointerId !== knobDrag.pointerId)) return;
  const drag = knobDrag; knobDrag = null;
  if (drag.raf) cancelAnimationFrame(drag.raf);
  if (drag.node.hasPointerCapture?.(drag.pointerId)) drag.node.releasePointerCapture(drag.pointerId);
  if (drag.moved) {
    const c = cardOf(drag.key);
    if (c) change(setPatch(c.ids, {levelDb: drag.level}), {immediate: true});
  }
}
document.addEventListener('pointerup', endKnob);
document.addEventListener('pointercancel', endKnob);
window.addEventListener('blur', () => endKnob());

// Press-and-hold auto-repeat on Control Room −/+ step buttons (350 ms delay, 80 ms repeat).
function clearStepHold() {
  if (!stepHold) return;
  clearTimeout(stepHold.delayTimer);
  clearInterval(stepHold.repeatTimer);
  const repeated = stepHold.repeated;
  stepHold = null;
  if (repeated) {
    suppressStepClick = true;
    setTimeout(() => { suppressStepClick = false; }, 250);
  }
}
function runStepHold(spec) {
  const [op, a, b] = spec.split(';');
  const dir = Number(b);
  if (!monitor?.available || !crModel) { clearStepHold(); return; }
  if (op === 'step') {
    const c = cardOf(a);
    if (!c) { clearStepHold(); return; }
    const next = clampLevel(c.level + dir * BUTTON_STEP_DB, c.maxDb);
    if (next !== c.level) setLevel(c, next, {immediate: false});
  } else if (op === 'trim-step') {
    const values = monitorValues(monitor, overlay);
    const cur = values.sets[a]?.trimDb;
    if (cur === undefined) { clearStepHold(); return; }
    const next = clampTrim(cur + dir * TRIM_STEP_DB);
    if (next !== cur) change({set: a, trimDb: next}, {immediate: false});
  } else if (op === 'src-trim-step' || op === 'cue-step') {
    const values = monitorValues(monitor, overlay);
    if (op === 'src-trim-step') { const cur = values.srcTrim?.[a]; if (cur === undefined) { clearStepHold(); return; } setSourceTrim(a, cur + dir * TRIM_STEP_DB, {immediate: false}); return; }
    const [src, way] = String(b).split(','), cur = values.sel?.[a]?.[src];
    if (cur === undefined) { clearStepHold(); return; }
    setCue(a, src, cur + Number(way) * TRIM_STEP_DB, {immediate: false});
  } else if (op === 'talk-db-step') {
    const cur = values.talk?.db;
    if (cur === undefined) { clearStepHold(); return; }
    const next = clampTalkDb(cur + Number(a) * TRIM_STEP_DB);
    if (next !== cur) change(setTalkDbPatch(next), {immediate: false});
  }
}
const STEP_OPS = ['step;', 'trim-step;', 'src-trim-step;', 'cue-step;', 'talk-db-step;'];
const isStepOp = spec => STEP_OPS.some(prefix => spec.startsWith(prefix));
document.addEventListener('pointerdown', event => {
  const btn = event.target.closest?.('[data-cr]');
  if (!btn || event.button !== 0 || tab !== 'control' || btn.disabled) return;
  const spec = btn.dataset.cr;
  if (!isStepOp(spec)) return;
  clearStepHold();
  const hold = {btn, spec, pointerId: event.pointerId, repeated: false, delayTimer: 0, repeatTimer: 0};
  stepHold = hold;
  hold.delayTimer = setTimeout(() => {
    if (stepHold !== hold) return;
    hold.repeated = true;
    runStepHold(spec);
    hold.repeatTimer = setInterval(() => {
      if (stepHold === hold) runStepHold(spec);
    }, 80);
  }, 350);
});
for (const type of ['pointerup', 'pointercancel']) {
  document.addEventListener(type, event => {
    if (stepHold && event.pointerId === stepHold.pointerId) clearStepHold();
  }, true);
}
document.addEventListener('pointerleave', event => {
  if (stepHold && event.target === stepHold.btn) clearStepHold();
}, true);
window.addEventListener('blur', clearStepHold);

// ----------------------------------------------------------------- meters

/** The last window if the taps answered within 1.5 s, else nothing. */
function freshMeters() { return meterShown && performance.now() - meterAt < 1500 ? meterShown : null; }
function freshPre() { return freshMeters() ? preShown : null; }
const meterFrac = db => Math.round(levelPercent(db) * 10) / 1000;

function patchMeter(entry, ch, noData, clipClass = 'on') {
  const el = entry.el;
  if (!el) return;
  const level = ch ? meterFrac(ch.peak) : 0;
  const hold = ch ? meterFrac(ch.hold) : 0;
  const held = Boolean(ch) && ch.hold > FLOOR_DB;
  if (entry.level !== level) { entry.level = level; el.style.setProperty('--level', level); }
  if (entry.hold !== hold) { entry.hold = hold; el.style.setProperty('--hold', hold); }
  if (entry.held !== held) { entry.held = held; el.classList.toggle('held', held); }
  if (noData !== null && entry.noData !== noData) { entry.noData = noData; el.classList.toggle('no-data', noData); }
  if (entry.clipEl) {
    const clipped = Boolean(ch?.clip);
    if (entry.clipped !== clipped) { entry.clipped = clipped; entry.clipEl.classList.toggle(clipClass, clipped); }
  }
}

function buildStatusMeterCache() {
  return {
    tab: 'status',
    rows: Object.keys(holds).map(id => ({
      id,
      bars: document.getElementById(`sm-${id}-bars`),
      none: document.getElementById(`sm-${id}-none`),
      hasBank: null,
      noneText: null,
      items: Array.from({length: TAP_MAX_CHANNELS}, (_, i) => ({
        el: document.getElementById(`sm-${id}-${i}`),
        clipEl: document.getElementById(`sm-${id}-c${i}`),
        level: null, hold: null, held: null, noData: null, clipped: null,
      })),
    })),
    clear: $('#clear-clips'),
    anyClip: null,
  };
}

function buildSourcesMeterCache() {
  return {
    tab: 'sources',
    items: config.sources.map(source => ({id: source.id, from: source.from, first: source.first, width: source.width, levelDb: source.levelDb,
      el: document.getElementById(`srcm-${source.id}`), textEl: document.getElementById(`srcp-${source.id}`),
      grGateEl: document.getElementById(`srcgrg-${source.id}`), grCompEl: document.getElementById(`srcgrc-${source.id}`),
      grTextEl: document.getElementById(`srcgrt-${source.id}`),
      grGateV: document.getElementById(`sgr-gate-${source.id}`), grCompV: document.getElementById(`sgr-comp-${source.id}`),
      grGateN: document.getElementById(`sgrn-gate-${source.id}`), grCompN: document.getElementById(`sgrn-comp-${source.id}`),
      grGate: null, grComp: null, grText: null, grGateH: null, grCompH: null, grGateT: null, grCompT: null,
      text: null, over: null, level: null, hold: null, held: null, noData: null})),
  };
}

function patchSourceGr(entry) {
  if (!entry.grGateEl && !entry.grCompEl) return;
  const reading = srcGr?.[entry.id];
  const gDb = reading ? reading.gateDb : 0;
  const cDb = reading ? reading.compDb : 0;
  // The open drawer's vertical meters: bar height (top down) and the number.
  for (const [kind, db, bar, num, hKey, tKey] of [['gate', gDb, entry.grGateV, entry.grGateN, 'grGateH', 'grGateT'], ['comp', cDb, entry.grCompV, entry.grCompN, 'grCompH', 'grCompT']]) {
    if (bar) { const h = grHeight(kind, db); if (entry[hKey] !== h) { entry[hKey] = h; bar.setAttribute('height', h); } }
    if (num) { const t = grReadout(db); if (entry[tKey] !== t) { entry[tKey] = t; num.textContent = t; } }
  }
  const gFrac = grFraction(gDb);
  const cFrac = grFraction(cDb);
  if (entry.grGateEl && entry.grGate !== gFrac) {
    entry.grGate = gFrac;
    entry.grGateEl.style.setProperty('--gr', gFrac.toFixed(3));
  }
  if (entry.grCompEl && entry.grComp !== cFrac) {
    entry.grComp = cFrac;
    entry.grCompEl.style.setProperty('--gr', cFrac.toFixed(3));
  }
  if (entry.grTextEl) {
    const worst = Math.min(gDb, cDb, 0);
    const label = worst < -0.05 ? `${worst.toFixed(1)} dB` : '0.0 dB';
    if (entry.grText !== label) { entry.grText = label; entry.grTextEl.textContent = label; }
  }
}

function buildOutputsMeterCache() {
  return {
    tab: 'outputs',
    items: Array.from({length: CHANNELS}, (_, i) => {
      const el = document.getElementById(`om-${i}`);
      return {el, clipEl: el, level: null, hold: null, held: null, noData: null, clipped: null};
    }),
  };
}

function drawMeters(force = false) {
  if (document.hidden) return;
  const live = freshMeters();
  if (tab === 'status') {
    if (meterCache?.tab !== 'status') meterCache = buildStatusMeterCache();
    const cache = meterCache;
    let anyClip = false;
    for (const row of cache.rows) {
      if (!row.bars) return;
      const bank = live?.[row.id];
      const hasBank = Boolean(bank);
      if (row.hasBank !== hasBank) { row.hasBank = hasBank; row.bars.hidden = !hasBank; row.none.hidden = hasBank; }
      if (!bank) {
        if (force) {
          const text = live ? 'No level data for this direction.' : meterNote();
          if (row.noneText !== text) { row.noneText = text; row.none.textContent = text; }
        }
        continue;
      }
      for (let i = 0; i < bank.length; i += 1) {
        const channel = bank[i];
        patchMeter(row.items[i], channel, null);
        anyClip ||= channel.clip;
      }
    }
    if (cache.clear && cache.anyClip !== anyClip) { cache.anyClip = anyClip; cache.clear.hidden = !anyClip; }
  } else if (tab === 'control' && crModel) {
    drawControlMeters(outputMeters(live?.['to-network'] || null, liveDanteTxMap()), freshPre());
  } else if (tab === 'processor' && ptab === 'outputs' && !chooser) {
    if (meterCache?.tab !== 'outputs') meterCache = buildOutputsMeterCache();
    const bank = outputMeters(live?.['to-network'] || null, liveDanteTxMap());
    for (let i = 0; i < CHANNELS; i += 1) patchMeter(meterCache.items[i], bank?.[i] || null, !bank, 'clip');
  } else if (tab === 'processor' && ptab === 'sources' && !chooser && health) {
    if (meterCache?.tab !== 'sources') meterCache = buildSourcesMeterCache();
    for (const entry of meterCache.items) {
      patchSourceMeter(entry, entry.levelDb);
      patchSourceGr(entry);
    }
  }
}

// Read the taps at up to 10 Hz, only while meters are on screen and the
// service says a tap exists; one request in flight at a time, so a slow
// answer thins the rate rather than queueing.
const metersOnScreen = () => tab === 'status' || tab === 'control' || (tab === 'processor' && (ptab === 'outputs' || ptab === 'sources') && !chooser);
async function pollMeters() {
  if (meterBusy || document.hidden || !metersOnScreen() || !health?.meters?.available) return;
  meterBusy = true;
  try {
    const body = await fetchMeters();
    if (body) {
      const now = performance.now();
      meterBody = body; meterAt = now;
      const rows = meterRows(body);
      meterShown = Object.fromEntries(rows.map(row => [row.id, row.bank ? holds[row.id].update(row.bank, now).slice(0, row.bank.length) : null]));
      // The Status row for the network side widens to 32 (or back to 16) with the tap: redraw it.
      if (tab === 'status') {
        for (const id of ['to-network', 'from-network']) {
          const drawn = document.getElementById(`sm-${id}-bars`)?.dataset.channels;
          const want = rows.find(row => row.id === id);
          if (drawn && want.bank && Number(drawn) !== want.channels) { render(); break; }
        }
      }
      const sides = sourceBanks(body);
      srcShown = {usb: sides.usb ? srcHolds.usb.update(sides.usb, now).slice(0, sides.usb.length) : null,
        dante: sides.dante ? srcHolds.dante.update(sides.dante, now).slice(0, sides.dante.length) : null};
      srcGr = sourceGrMap(body);
      const pre = preFaderBank(body);
      const hadPre = Boolean(preShown);
      preShown = pre ? preHold.update(pre, now) : null;
      // The switch is drawn only while the tap is there: redraw when it comes or goes.
      if (hadPre !== Boolean(preShown) && tab === 'control') renderControl();
      requestAnimationFrame(() => drawMeters());
    }
  } finally { meterBusy = false; }
}
setInterval(() => {
  pollMeters();
  const had = Boolean(meterShown);
  if (had && !freshMeters()) {
    meterShown = null; srcShown = null;
    requestAnimationFrame(() => drawMeters(true));
  }
}, METER_POLL_MS);

// --------------------------------------------------------------- EQ editor

function readEqGeometry(box) {
  const rect = box || $('#eq-display')?.getBoundingClientRect();
  const width = rect?.width || 600, height = rect?.height || 300;
  eqGeom = {width, height, left: 34, top: 14, plotWidth: width - 48, plotHeight: height - 40};
  return eqGeom;
}
const eqEditable = () => eqOpen !== null && !config.eqBypass && config.outputs[eqOpen].eqEnabled;

function scheduleDrawEq() {
  if (eqRaf) return;
  eqRaf = requestAnimationFrame(() => { eqRaf = 0; drawEq(); });
}

function drawEq() {
  const display = $('#eq-display');
  if (eqOpen === null || !display) return;
  const o = config.outputs[eqOpen], {width, height, left, top, plotWidth, plotHeight} = eqGeom || readEqGeometry();
  const x = f => left + Math.log10(f / 20) / 3 * plotWidth;
  const y = g => top + plotHeight / 2 - Math.max(-EQ_RANGE_DB, Math.min(EQ_RANGE_DB, g)) * plotHeight / (EQ_RANGE_DB * 2);
  const bypassAll = Boolean(config.eqBypass), editable = eqEditable(), rate = runningRate(health);
  const chart = $('#eq-chart');
  const gridKey = `${width}x${height}`;
  let gridGroup = chart.querySelector('.eq-grid'), curvesGroup = chart.querySelector('.eq-curves');
  if (!gridGroup || !curvesGroup) {
    chart.innerHTML = '<g class="eq-grid"></g><g class="eq-curves"></g>';
    gridGroup = chart.querySelector('.eq-grid'); curvesGroup = chart.querySelector('.eq-curves');
    eqGridKey = '';
  }
  if (gridKey !== eqGridKey) {
    eqGridKey = gridKey;
    chart.setAttribute('viewBox', `0 0 ${width} ${height}`);
    gridGroup.innerHTML = [-EQ_RANGE_DB, -EQ_RANGE_DB / 2, 0, EQ_RANGE_DB / 2, EQ_RANGE_DB].map(g => `<line x1="${left}" y1="${y(g)}" x2="${x(20000)}" y2="${y(g)}" class="${g === 0 ? 'eq-zero' : 'eq-grid'}"/><text x="4" y="${y(g) + 4}" class="eq-label">${g > 0 ? '+' : ''}${g}</text>`).join('')
      + [20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000].filter((f, i) => width > 520 || i % 3 === 0).map(f => `<line x1="${x(f)}" y1="${top}" x2="${x(f)}" y2="${y(-EQ_RANGE_DB)}" class="eq-grid"/><text x="${x(f)}" y="${height - 8}" text-anchor="middle" class="eq-label">${f >= 1000 ? `${f / 1000}k` : f}</text>`).join('');
  }
  const table = eqTrigTable(201, rate);
  const y0 = y(0).toFixed(1), xLeft = left.toFixed(1), xRight = (left + plotWidth).toFixed(1);
  const pathFrom = arr => {
    if (!arr) return `M${xLeft},${y0} L${xRight},${y0}`;
    let out = `M${xLeft},${y(arr[0]).toFixed(1)}`;
    for (let k = 1; k < arr.length; k += 1) out += ` L${(left + k / 200 * plotWidth).toFixed(1)},${y(arr[k]).toFixed(1)}`;
    return out;
  };
  let bandPaths = '';
  let total = null;
  if (o.eqEnabled && !bypassAll) {
    total = new Float64Array(table.length);
    for (let i = 0; i < o.bands.length; i += 1) {
      const b = o.bands[i];
      if (!b.enabled) continue;
      const curve = bandCurve(b, table, rate);
      if (curve) for (let k = 0; k < table.length; k += 1) total[k] += curve[k];
      const d = pathFrom(curve);
      const fill = curve ? `<path d="${d} L${xRight},${y0} L${xLeft},${y0} Z" fill="${BAND_COLORS[i]}" fill-opacity="${i === band ? '.2' : '.03'}"/>` : '';
      bandPaths += `${fill}<path d="${d}" fill="none" stroke="${BAND_COLORS[i]}" stroke-width="${i === band ? 2 : 1}" opacity="${i === band ? '.95' : '.4'}"/>`;
    }
  }
  curvesGroup.innerHTML = `${bandPaths}<path d="${pathFrom(total)}" class="eq-curve"/>`;
  display.classList.toggle('eq-off', !editable);
  const nodes = eqNodesCache || document.querySelectorAll('[data-eq-node]');
  nodes.forEach(node => {
    const i = Number(node.dataset.eqNode), b = o.bands[i];
    node.style.left = `${x(b.frequency) / width * 100}%`; node.style.top = `${y(b.gainDb) / height * 100}%`;
    node.classList.toggle('selected', i === band); node.classList.toggle('band-off', !b.enabled);
    node.disabled = !editable; node.setAttribute('aria-pressed', i === band);
    node.setAttribute('aria-label', `Band ${i + 1}: ${b.frequency.toFixed(1)} Hz, ${b.gainDb.toFixed(1)} dB, Q ${b.q.toFixed(2)}${b.enabled ? '' : ', off'}`);
  });
}

/** One band changed on the open output; a headphone ear set to follow the other follows. */
const linkEq = () => { config = mirrorLinkedEq(config, eqOpen); };

function endEqDrag(cancel = false) {
  if (!eqDrag) return;
  const drag = eqDrag; eqDrag = null;
  if (eqRaf) { cancelAnimationFrame(eqRaf); eqRaf = 0; }
  drag.node.classList.remove('dragging');
  if (drag.node.hasPointerCapture?.(drag.pointerId)) drag.node.releasePointerCapture(drag.pointerId);
  if (cancel) { config = drag.before; markDraft(); return; }
  linkEq();
  if (JSON.stringify(drag.before) !== JSON.stringify(config)) { history.record(drag.before); markDraft(); }
  requestRender();
}

document.addEventListener('pointerdown', event => {
  const node = event.target.closest?.('[data-eq-node]');
  if (!node || event.button !== 0 || eqDrag || !eqEditable()) return;
  event.preventDefault();
  readEqGeometry();
  const picked = Number(node.dataset.eqNode);
  // Nothing is redrawn while the drag runs: the handle being held must stay.
  // The band's own controls catch up when the pointer is let go.
  if (picked !== band) { band = picked; drawEq(); }
  if (event.pointerType === 'touch') {
    if (document.activeElement && document.activeElement !== document.body) document.activeElement.blur?.();
  } else {
    node.focus({preventScroll: true});
  }
  if (!config.outputs[eqOpen].bands[band].enabled) { requestRender(); return; }
  eqDrag = {node, pointerId: event.pointerId, before: clone(config), x: event.clientX, y: event.clientY};
  node.setPointerCapture(event.pointerId); node.classList.add('dragging');
});
document.addEventListener('pointermove', event => {
  if (!eqDrag || event.pointerId !== eqDrag.pointerId) return;
  const {plotWidth, plotHeight} = eqGeom || readEqGeometry(), dx = (event.clientX - eqDrag.x) / plotWidth, dy = (event.clientY - eqDrag.y) / plotHeight;
  eqDrag.x = event.clientX; eqDrag.y = event.clientY;
  if (!dx && !dy) return;
  const o = config.outputs[eqOpen];
  o.bands[band] = dragEqBand(o.bands[band], dx, dy, event.metaKey || event.ctrlKey);
  markDraft(); scheduleDrawEq();
});
document.addEventListener('pointerup', event => { if (eqDrag?.pointerId === event.pointerId) endEqDrag(); });
document.addEventListener('pointercancel', event => { if (eqDrag?.pointerId === event.pointerId) endEqDrag(true); });
window.addEventListener('blur', () => endEqDrag(true));
document.addEventListener('dblclick', event => {
  const node = event.target.closest?.('[data-eq-node]');
  if (!node || node.disabled) return;
  event.preventDefault(); endEqDrag(true);
  const index = Number(node.dataset.eqNode); band = index;
  edit(c => { c.outputs[eqOpen].bands[index] = resetBand(c.outputs[eqOpen].bands[index], index); return mirrorLinkedEq(c, eqOpen); });
});

// ---------------------------------------------------- input strip editor
//
// Knobs (data-sk / data-si) and EQ handles (data-seq / data-seq-h) in the
// Sources tab's strip drawer. A drag or a run of wheel ticks writes the draft
// directly (every value is clamped to the model's limits by strip-ui.mjs),
// patches the drawer's SVG attributes in place, and goes live through
// markDraft's debounced sender; letting go records one undo step and redraws.

const stripRate = () => runningRate(health) || config.sampleRate || 48000;
const stripSource = sid => config.sources.find(s => s.id === sid);
const stripBandOf = sid => { const n = Number(stripBand[sid] ?? 0); return Number.isInteger(n) && n >= 0 && n < 4 ? n : 0; };

/** Bring an open drawer's knobs, transfer curves and EQ graph up to the draft, without a redraw. */
function patchStrip(sid) {
  const source = stripSource(sid);
  const drawer = [...document.querySelectorAll('[data-strip-editor]')].find(node => node.dataset.stripEditor === sid);
  if (!drawer || !source?.strip) return;
  for (const dial of drawer.querySelectorAll('[data-sk]')) {
    const loc = stripField(config, dial.dataset.sk, dial.dataset.si), s = knobSpec(dial.dataset.sk);
    if (!loc || !s) continue;
    const v = loc.obj[loc.key], g = knobGeometry(s, v);
    dial.querySelector('.sk-arc')?.setAttribute('d', g.arc);
    const ptr = dial.querySelector('.sk-ptr'); ptr?.setAttribute('x2', g.x2); ptr?.setAttribute('y2', g.y2);
    const dot = dial.querySelector('.sk-dot'); dot?.setAttribute('cx', g.dotX); dot?.setAttribute('cy', g.dotY);
    dial.setAttribute('aria-valuenow', v); dial.setAttribute('aria-valuetext', `${knobText(s, v)} ${s.unit}`.trim());
    const input = dial.closest('.sk')?.querySelector('input[data-f]');
    if (input && document.activeElement !== input) input.value = knobText(s, v);
  }
  for (const kind of ['gate', 'comp']) {
    const svg = document.getElementById(`sxf-${kind}-${sid}`);
    if (!svg) continue;
    const g = xferGeometry(kind, source.strip[kind]);
    svg.querySelector('[data-xf="curve"]')?.setAttribute('d', g.curve);
    const thr = svg.querySelector('[data-xf="thr"]'); thr?.setAttribute('x1', g.tx); thr?.setAttribute('x2', g.tx);
  }
  const seq = document.getElementById(`seq-${sid}`);
  if (seq) {
    const sel = stripBandOf(sid), eq = source.strip.eq, g = eqGraphGeometry(eq, sel, stripRate());
    for (const part of ['fill', 'band', 'curve']) seq.querySelector(`[data-seq-part="${part}"]`)?.setAttribute('d', g[part]);
    for (const h of seq.querySelectorAll('[data-seq-h]')) {
      const bi = Number(h.dataset.seqH), b = eq.bands[bi];
      h.setAttribute('transform', `translate(${g.handles[bi].x},${g.handles[bi].y})`);
      h.classList.toggle('is-off', !b.enabled);
      h.setAttribute('aria-label', `EQ band ${bi + 1}: ${bandPillText(b, bi)}${isPassBand(b) ? '' : `, ${b.gainDb.toFixed(1)} dB`}, Q ${b.q.toFixed(2)}${b.enabled ? '' : ', off'}`);
    }
    for (const pill of drawer.querySelectorAll('[data-seq-pill]')) { const bi = Number(pill.dataset.seqPill); pill.textContent = bandPillText(eq.bands[bi], bi); }
  }
}

/** One knob's value into the draft (clamped, on the knob's step). Returns whether it moved. */
function setStripKnob(f, i, value) {
  const loc = stripField(config, f, i), s = knobSpec(f);
  if (!loc || !s) return false;
  const v = Math.min(s.max, Math.max(s.min, Number(value.toFixed(s.dp))));
  if (loc.obj[loc.key] === v) return false;
  loc.obj[loc.key] = v;
  return true;
}

/** End a drag or wheel run: one undo step if anything moved, then a redraw. */
function commitStrip(session, cancel = false) {
  if (!session) return;
  if (cancel) { config = session.before; markDraft(); requestRender(); return; }
  // Nothing moved (a click): no redraw, so a double-click still lands on the same control.
  if (JSON.stringify(session.before) === JSON.stringify(config)) return;
  history.record(session.before); nudgeKey = null; markDraft();
  requestRender();
}
function endStripDrag(cancel = false) {
  if (!stripDrag) return;
  const drag = stripDrag; stripDrag = null;
  drag.el.classList.remove('dragging');
  if (drag.el.isConnected && drag.el.hasPointerCapture?.(drag.pointerId)) drag.el.releasePointerCapture(drag.pointerId);
  commitStrip(drag, cancel);
}
function endStripWheel() {
  if (!stripWheel) return;
  clearTimeout(stripWheel.timer);
  const run = stripWheel; stripWheel = null;
  commitStrip(run);
}

/** A point of the pointer in the EQ graph's own coordinates. */
function seqPoint(svg, event) {
  const m = svg.getScreenCTM?.();
  if (!m) return null;
  const p = new DOMPoint(event.clientX, event.clientY).matrixTransform(m.inverse());
  return {x: p.x, y: p.y};
}

/** Move one EQ band to a place on the graph: frequency always, gain for a bell or shelf. */
function moveStripBand(sid, bi, x, y) {
  const band = stripSource(sid)?.strip?.eq.bands[bi];
  if (!band) return false;
  const {frequency, gainDb} = eqFromGraph(x, y);
  const before = `${band.frequency}|${band.gainDb}|${band.enabled}`;
  band.frequency = frequency;
  if (!isPassBand(band)) band.gainDb = gainDb;
  band.enabled = true;
  return before !== `${band.frequency}|${band.gainDb}|${band.enabled}`;
}

/** Scale one band's Q by a wheel or key step. */
function nudgeStripQ(sid, bi, factor) {
  const band = stripSource(sid)?.strip?.eq.bands[bi];
  if (!band) return false;
  const [lo, hi] = STRIP_LIMITS.eq.q;
  const q = Math.min(hi, Math.max(lo, Math.round(band.q * factor * 100) / 100));
  if (q === band.q) return false;
  band.q = q;
  return true;
}

document.addEventListener('pointerdown', event => {
  if (event.button !== 0 || stripDrag) return;
  const dial = event.target.closest?.('[data-sk]');
  const handle = dial ? null : event.target.closest?.('[data-seq-h]');
  if (!dial && !handle) return;
  event.preventDefault();
  endStripWheel();
  if (dial) {
    const loc = stripField(config, dial.dataset.sk, dial.dataset.si), s = knobSpec(dial.dataset.sk);
    if (!loc || !s) return;
    if (event.pointerType === 'touch') {
      if (document.activeElement && document.activeElement !== document.body) document.activeElement.blur?.();
    } else {
      dial.focus({preventScroll: true});
    }
    stripDrag = {kind: 'knob', el: dial, f: dial.dataset.sk, i: dial.dataset.si, sid: dial.dataset.si.split(',')[0], pointerId: event.pointerId,
      before: clone(config), y: event.clientY, frac: toFrac(s, loc.obj[loc.key])};
  } else {
    const sid = handle.dataset.seq, bi = Number(handle.dataset.seqH);
    if (event.pointerType === 'touch') {
      if (document.activeElement && document.activeElement !== document.body) document.activeElement.blur?.();
    } else {
      handle.focus({preventScroll: true});
    }
    if (stripBandOf(sid) !== bi) { stripBand = {...stripBand, [sid]: bi}; patchStrip(sid); requestRender(); }
    stripDrag = {kind: 'band', el: handle, sid, bi, svg: handle.ownerSVGElement, pointerId: event.pointerId, before: clone(config)};
  }
  stripDrag.el.setPointerCapture?.(event.pointerId); stripDrag.el.classList.add('dragging');
});
document.addEventListener('pointermove', event => {
  const drag = stripDrag;
  if (!drag || event.pointerId !== drag.pointerId) return;
  let moved = false;
  if (drag.kind === 'knob') {
    // 200 px is the knob's whole travel; Shift: 1000 px, for fine moves.
    drag.frac = Math.min(1, Math.max(0, drag.frac + (drag.y - event.clientY) / (event.shiftKey ? 1000 : 200)));
    drag.y = event.clientY;
    moved = setStripKnob(drag.f, drag.i, fromFrac(knobSpec(drag.f), drag.frac));
  } else {
    // A redraw while dragging (a health poll) replaces the graph: follow the new one.
    if (!drag.svg?.isConnected) drag.svg = document.getElementById(`seq-${drag.sid}`)?.querySelector('.seq-svg') || drag.svg;
    const p = seqPoint(drag.svg, event);
    moved = p ? moveStripBand(drag.sid, drag.bi, p.x, p.y) : false;
  }
  if (!moved) return;
  markDraft();
  if (!drag.raf) drag.raf = requestAnimationFrame(() => { drag.raf = 0; patchStrip(drag.sid); });
});
document.addEventListener('pointerup', event => { if (stripDrag?.pointerId === event.pointerId) endStripDrag(); });
document.addEventListener('pointercancel', event => { if (stripDrag?.pointerId === event.pointerId) endStripDrag(true); });
window.addEventListener('blur', () => { endStripDrag(); endStripWheel(); });

// The wheel: a knob steps 1/100 of its travel a notch (Shift: 1/500); over the
// EQ graph it sets the Q of the band under it, or of the picked band.
document.addEventListener('wheel', event => {
  const dial = event.target.closest?.('[data-sk]');
  const seq = dial ? null : event.target.closest?.('.seq-svg');
  if ((!dial && !seq) || stripDrag) return;
  event.preventDefault();
  const sid = dial ? dial.dataset.si.split(',')[0] : seq.closest('.seq').id.slice(4);
  if (!stripWheel || stripWheel.sid !== sid) { endStripWheel(); stripWheel = {sid, before: clone(config), timer: 0}; }
  clearTimeout(stripWheel.timer);
  stripWheel.timer = setTimeout(endStripWheel, 450);
  const up = event.deltaY < 0 || (event.deltaY === 0 && event.deltaX < 0);
  let moved;
  if (dial) {
    const loc = stripField(config, dial.dataset.sk, dial.dataset.si), s = knobSpec(dial.dataset.sk);
    if (!loc || !s) return;
    moved = setStripKnob(dial.dataset.sk, dial.dataset.si, fromFrac(s, toFrac(s, loc.obj[loc.key]) + (up ? 1 : -1) / (event.shiftKey ? 500 : 100)));
  } else {
    const handle = event.target.closest?.('[data-seq-h]');
    moved = nudgeStripQ(sid, handle ? Number(handle.dataset.seqH) : stripBandOf(sid), up ? 1.06 : 1 / 1.06);
  }
  if (moved) { markDraft(); patchStrip(sid); }
}, {passive: false});

// Double-click: a knob goes back to its default; an EQ handle switches its band on or off.
document.addEventListener('dblclick', event => {
  const dial = event.target.closest?.('[data-sk]');
  if (dial) {
    event.preventDefault(); endStripDrag(true);
    const {sk: f, si: i} = dial.dataset, def = knobDefault(f, i);
    edit(c => { const loc = stripField(c, f, i); if (loc) loc.obj[loc.key] = def; });
    return;
  }
  const handle = event.target.closest?.('[data-seq-h]');
  if (!handle) return;
  event.preventDefault(); endStripDrag(true);
  const sid = handle.dataset.seq, bi = Number(handle.dataset.seqH);
  stripBand = {...stripBand, [sid]: bi};
  edit(c => { const b = c.sources.find(s => s.id === sid)?.strip?.eq.bands[bi]; if (b) b.enabled = !b.enabled; });
});

// The keyboard: a knob takes the arrows (1/100 of its travel; Page keys 1/10;
// Home and End its ends); an EQ handle takes Left and Right for frequency, Up
// and Down for gain, with Cmd or Ctrl for Q. A run of keys on one control is
// one undo step.
document.addEventListener('keydown', event => {
  if (event.key === 'Escape' && stripDrag) { event.preventDefault(); endStripDrag(true); return; }
  const dial = event.target.closest?.('[data-sk]');
  const handle = dial ? null : event.target.closest?.('[data-seq-h]');
  if (!dial && !handle) return;
  if (handle && (event.key === 'Enter' || event.key === ' ')) {
    event.preventDefault(); stripBand = {...stripBand, [handle.dataset.seq]: Number(handle.dataset.seqH)}; render(); return;
  }
  const steps = {ArrowUp: 1, ArrowRight: 1, ArrowDown: -1, ArrowLeft: -1, PageUp: 10, PageDown: -10};
  if (!(event.key in steps) && !(dial && (event.key === 'Home' || event.key === 'End'))) return;
  event.preventDefault();
  const before = clone(config);
  let moved = false, sid, key;
  if (dial) {
    const {sk: f, si: i} = dial.dataset, loc = stripField(config, f, i), s = knobSpec(f);
    if (!loc || !s) return;
    sid = i.split(',')[0]; key = `sk:${f}:${i}`;
    const frac = event.key === 'Home' ? 0 : event.key === 'End' ? 1 : toFrac(s, loc.obj[loc.key]) + steps[event.key] / (event.shiftKey ? 500 : 100);
    let next = fromFrac(s, frac);
    // A step too small to move the rounded value still moves it by one step.
    if (next === loc.obj[loc.key] && event.key !== 'Home' && event.key !== 'End') next = loc.obj[loc.key] + Math.sign(steps[event.key]) * 10 ** -s.dp;
    moved = setStripKnob(f, i, next);
  } else {
    sid = handle.dataset.seq; const bi = Number(handle.dataset.seqH); key = `seq:${sid}:${bi}`;
    const band = stripSource(sid)?.strip?.eq.bands[bi];
    if (!band) return;
    const n = steps[event.key];
    if (event.metaKey || event.ctrlKey) moved = nudgeStripQ(sid, bi, n > 0 ? 1.06 : 1 / 1.06);
    else if (event.key === 'ArrowLeft' || event.key === 'ArrowRight') moved = setStripKnob('strip.eq.frequency', `${sid},${bi}`, Math.round(band.frequency * 2 ** (n / 24)));
    else if (!isPassBand(band)) moved = setStripKnob('strip.eq.gainDb', `${sid},${bi}`, band.gainDb + n * 0.5);
  }
  if (!moved) return;
  if (nudgeKey !== key) { history.record(before); nudgeKey = key; }
  markDraft(); patchStrip(sid); renderBar();
});

$('#eq-dialog').addEventListener('cancel', event => { event.preventDefault(); if (eqDrag) return; eqOpen = null; eqImport = null; render(); });
$('#eq-dialog').addEventListener('pointerdown', event => { if (event.target === event.currentTarget) { eqOpen = null; eqImport = null; requestRender(); } });

/** The EQ of the next output in use, in either direction. */
function gotoEq(direction) {
  for (let n = 1; n <= CHANNELS; n += 1) {
    const candidate = (eqOpen + direction * n + CHANNELS * n) % CHANNELS;
    if (config.outputs[candidate].busId !== null) { eqOpen = candidate; break; }
  }
  band = 0; eqImport = null; render();
}

// ------------------------------------------------------------------ fields

const number = (text, what) => { const value = parseNumber(text); if (Number.isNaN(value)) throw new Error(`${what}: type a number`); return value; };
const level = (text, what) => { const value = parseSend(text); if (Number.isNaN(value)) throw new Error(`${what}: type a level in dB, or off`); return value; };
const mains = c => speakerGroupSourceIds(c).filter(i => i !== c.lfe.input);

/** A typed or chosen value going into the draft. `f` names the field, `i` its index or id. */
function setField(f, i, text) {
  edit(c => {
    switch (f) {
      case 'out.label': c.outputs[Number(i)].label = text.trim(); return null;
      case 'out.gainDb': c.outputs[Number(i)].gainDb = number(text, 'Level'); return null;
      case 'out.delayMs': c.outputs[Number(i)].delayMs = number(text, 'Delay'); return null;
      case 'in.label': c.inputs[Number(i)].label = text.trim(); return null;
      case 'in.highpassHz': c.inputs[Number(i)].highpassHz = number(text, 'High-pass'); return null;
      case 'in.lowpassHz': c.inputs[Number(i)].lowpassHz = number(text, 'Bass low-pass'); return null;
      case 'send': { const [from, to] = i.split(',').map(Number); c.sends[from][to] = level(text, 'Send'); return null; }
      case 'mix': { const [id, input, ear] = i.split(','); const matrix = clone(getBus(c, id).downmixMatrix); matrix[Number(input)][Number(ear)] = level(text, 'Send'); return setHeadphoneMatrix(c, id, matrix); }
      case 'set.label': getBus(c, i).label = text.trim(); return null;
      case 'set.subShare': getBus(c, i).subShare = text; return null;
      case 'set.out': { const [id, ear] = i.split(','); const ids = [...getBus(c, id).outputIds]; ids[Number(ear)] = Number(text); return setBusOutputs(c, id, ids); }
      case 'set.pair': { const [id, ear] = i.split(','); const pair = [...getBus(c, id).inputPair]; pair[Number(ear)] = Number(text); return setHeadphonePair(c, id, pair); }
      case 'usb.return': return setUsbReturn(c, Number(i), text === '' ? null : Number(text));
      case 'io.danteRx': return setDanteRx(c, Number(text));
      case 'io.danteTx': return setDanteTx(c, Number(text));
      case 'src.label': c.sources.find(s => s.id === i).label = text.trim(); return null;
      case 'src.levelDb': c.sources.find(s => s.id === i).levelDb = number(text, 'Level'); return null;
      case 'src.first': c.sources.find(s => s.id === i).first = Number(text); return null;
      case 'src.from': return setSourceFrom(c, i, text);
      case 'src.layout': return setSourceLayout(c, i, text);
      case 'strip.tap': return setStripTap(c, i, text);
      case 'strip.gate.mode': c.sources.find(s => s.id === i).strip.gate.mode = text; return null;
      case 'strip.gate.detector': c.sources.find(s => s.id === i).strip.gate.detector = text; return null;
      case 'strip.gate.thresholdDb': c.sources.find(s => s.id === i).strip.gate.thresholdDb = number(text, 'Gate threshold'); return null;
      case 'strip.gate.ratio': c.sources.find(s => s.id === i).strip.gate.ratio = number(text, 'Gate ratio'); return null;
      case 'strip.gate.rangeDb': c.sources.find(s => s.id === i).strip.gate.rangeDb = number(text, 'Gate range'); return null;
      case 'strip.gate.attackMs': c.sources.find(s => s.id === i).strip.gate.attackMs = number(text, 'Gate attack'); return null;
      case 'strip.gate.holdMs': c.sources.find(s => s.id === i).strip.gate.holdMs = number(text, 'Gate hold'); return null;
      case 'strip.gate.releaseMs': c.sources.find(s => s.id === i).strip.gate.releaseMs = number(text, 'Gate release'); return null;
      case 'strip.eq.type': { const [sid, bi] = i.split(','); c.sources.find(s => s.id === sid).strip.eq.bands[Number(bi)].type = text; return null; }
      case 'strip.eq.frequency': { const [sid, bi] = i.split(','); c.sources.find(s => s.id === sid).strip.eq.bands[Number(bi)].frequency = number(text, 'Frequency'); return null; }
      case 'strip.eq.gainDb': { const [sid, bi] = i.split(','); c.sources.find(s => s.id === sid).strip.eq.bands[Number(bi)].gainDb = number(text, 'Gain'); return null; }
      case 'strip.eq.q': { const [sid, bi] = i.split(','); c.sources.find(s => s.id === sid).strip.eq.bands[Number(bi)].q = number(text, 'Q'); return null; }
      case 'strip.comp.detector': c.sources.find(s => s.id === i).strip.comp.detector = text; return null;
      case 'strip.comp.thresholdDb': c.sources.find(s => s.id === i).strip.comp.thresholdDb = number(text, 'Comp threshold'); return null;
      case 'strip.comp.ratio': c.sources.find(s => s.id === i).strip.comp.ratio = number(text, 'Comp ratio'); return null;
      case 'strip.comp.kneeDb': c.sources.find(s => s.id === i).strip.comp.kneeDb = number(text, 'Comp knee'); return null;
      case 'strip.comp.attackMs': c.sources.find(s => s.id === i).strip.comp.attackMs = number(text, 'Comp attack'); return null;
      case 'strip.comp.releaseMs': c.sources.find(s => s.id === i).strip.comp.releaseMs = number(text, 'Comp release'); return null;
      case 'strip.comp.makeupDb': c.sources.find(s => s.id === i).strip.comp.makeupDb = number(text, 'Comp makeup'); return null;
      case 'band.frequency': case 'band.gainDb': case 'band.q': c.outputs[eqOpen].bands[Number(i)][f.slice(5)] = number(text, 'Band'); return mirrorLinkedEq(c, eqOpen);
      case 'bass.xover': return applyCrossover(c, mains(c), number(text, 'Crossover'));
      case 'lfe.lowpassHz': c.lfe.lowpassHz = number(text, 'LFE low-pass'); return null;
      case 'lfe.trimDb': c.lfe.trimDb = number(text, 'LFE level'); return null;
      case 'lfe.input': c.sends[c.lfe.input].fill(null); c.sends[Number(text)].fill(null); c.lfe.input = Number(text); return null;
      case 'headroom': c.headroomDb = number(text, 'Level into the processing'); return null;
      case 'route.role': setOutputRole(c, Number(i), text); return null;
      case 'route.move': { const to = Number(text), from = Number(i); if (to === from) return null; route = {row: to, col: null}; if (eqOpen === from) eqOpen = to; else if (eqOpen === to) eqOpen = from; return swapOutputs(c, from, to); }
      default: return null;
    }
  });
}

const STEPS = {'bass.xover': 5, 'lfe.lowpassHz': 5, 'lfe.trimDb': 0.5, headroom: 0.5};
function bassStep(f, direction) {
  const c = config, m = mains(c);
  const current = f === 'bass.xover' ? (m.length ? c.inputs[m[0]].highpassHz : 80) : f === 'lfe.lowpassHz' ? c.lfe.lowpassHz : f === 'lfe.trimDb' ? c.lfe.trimDb : c.headroomDb;
  setField(f, '', String(Math.round((current + direction * STEPS[f]) * 10) / 10));
}
function bandStep(key, direction) {
  const b = config.outputs[eqOpen].bands[band];
  const next = key === 'frequency' ? Math.max(20, Math.min(20000, b.frequency * 2 ** (direction / 12)))
    : key === 'gainDb' ? Math.max(-18, Math.min(18, b.gainDb + direction * 0.5)) : Math.max(0.1, Math.min(18, b.q * 1.1 ** direction));
  setField(`band.${key}`, String(band), String(Math.round(next * 100) / 100));
}

function previewAlign() {
  const distances = config.outputs.map((_, i) => parseDistance(align.text[i]));
  if (distances.some(Number.isNaN)) { align.preview = null; align.error = 'A distance is a number, like 2.5.'; return; }
  try { align.preview = delaysFromDistances(distances, align.unit); align.error = ''; }
  catch (e) { align.preview = null; align.error = e.message; return; }
  const held = align.preview.limited.map(i => config.outputs[i].label);
  align.note = held.length ? `${held.join(', ')}: more than 10 ms would be needed, so ${held.length === 1 ? 'it is' : 'they are'} held at 10 ms and will arrive early.` : '';
}

function openExport() {
  exportState = {scope: eqOpen === null ? 'all' : 'one', name: ''};
  renderExport();
  $('#export-dialog').showModal();
}
function renderExport() {
  const one = exportState.scope === 'one' && eqOpen !== null;
  const file = exportEq(config, one ? [eqOpen] : null), text = JSON.stringify(file, null, 2);
  const name = exportState.name || `${presetSlug(config.name) || 'preset'}-eq${one ? `-out${eqOpen + 1}` : ''}`;
  exportState.text = text; exportState.file = `${name.replace(/[^A-Za-z0-9 ._-]/g, '-')}.json`;
  $('#export-dialog').innerHTML = `<div class="ask"><div class="row-head"><strong class="title">Export EQ</strong><button type="button" data-export="close">Close</button></div>
    ${eqOpen === null ? '' : `<div class="segmented" role="group" aria-label="What to export"><button type="button" data-export="one" aria-pressed="${one}">${esc(config.outputs[eqOpen].label)} only</button><button type="button" data-export="all" aria-pressed="${!one}">All 16 outputs</button></div>`}
    <span class="muted">${one ? `The sixteen bands of ${esc(config.outputs[eqOpen].label)}.` : 'The sixteen bands of every output.'} Import EQ reads this file back, one output at a time.</span>
    <label class="stack">What goes in the file<textarea rows="9" readonly>${esc(text)}</textarea></label>
    <label class="stack">File name<input type="text" id="export-name" value="${esc(name)}"></label>
    <div class="toolbar"><button type="button" class="primary" data-export="download">Download</button><span class="muted" id="export-file-note">Saves as ${esc(exportState.file)}</span></div></div>`;
}

// ------------------------------------------------------------------ events

function act(name, v, i) {
  const c = config;
  switch (name) {
    case 'undo': undo(); return;
    case 'redo': redo(); return;
    case 'clear-clips': Object.values(holds).forEach(hold => hold.clearClips()); if (meterShown) for (const bank of Object.values(meterShown)) bank?.forEach(channel => { channel.clip = false; }); drawMeters(); return;
    // Outputs
    case 'pol': edit(d => { d.outputs[i].invert = !d.outputs[i].invert; }); return;
    case 'onoff': edit(d => { d.outputs[i].mute = !d.outputs[i].mute; }); return;
    case 'eq-open': if (eqOpen === null) eqReturnFocus = {act: 'eq-open', v: '', i: String(i)}; eqOpen = eqOpen === i ? null : i; band = 0; eqImport = null; render(); return;
    case 'eq-close': eqOpen = null; eqImport = null; render(); return;
    case 'eq-prev': gotoEq(-1); return;
    case 'eq-next': gotoEq(1); return;
    case 'eq-toggle': edit(d => { d.outputs[eqOpen].eqEnabled = !d.outputs[eqOpen].eqEnabled; return mirrorLinkedEq(d, eqOpen); }); return;
    case 'eq-bypass': edit(d => setEqBypass(d, !d.eqBypass)); return;
    case 'eq-reset-all': confirmResetAll = true; render(); return;
    case 'eq-reset-all-cancel': confirmResetAll = false; render(); return;
    case 'eq-reset-all-go': confirmResetAll = false; edit(d => resetEq(d, null)); return;
    case 'eq-reset': edit(d => mirrorLinkedEq(resetEq(d, eqOpen), eqOpen)); return;
    case 'eq-copy': eqClipboard = {label: c.outputs[eqOpen].label, eqEnabled: c.outputs[eqOpen].eqEnabled, bands: clone(c.outputs[eqOpen].bands)}; render(); return;
    case 'eq-paste': if (eqClipboard) edit(d => { d.outputs[eqOpen].bands = clone(eqClipboard.bands); d.outputs[eqOpen].eqEnabled = eqClipboard.eqEnabled; return mirrorLinkedEq(d, eqOpen); }); return;
    case 'eq-link': edit(d => setBusEqLink(d, v, !getBus(d, v).linkEq)); return;
    case 'eq-export': openExport(); return;
    case 'eq-import': eqImport = eqImport ? null : {text: '', error: '', note: '', ready: false, bands: null}; render(); return;
    case 'eq-import-run': if (eqImport?.bands) { const bands = eqImport.bands; eqImport = null; edit(d => { d.outputs[eqOpen].bands = clone(bands); d.outputs[eqOpen].eqEnabled = true; return mirrorLinkedEq(d, eqOpen); }); } return;
    case 'band-pick': band = Number(v); render(); return;
    case 'band-toggle': edit(d => { const b = d.outputs[eqOpen].bands[band]; b.enabled = !b.enabled; return mirrorLinkedEq(d, eqOpen); }); return;
    case 'band-type': edit(d => { d.outputs[eqOpen].bands[band].type = v; return mirrorLinkedEq(d, eqOpen); }); return;
    case 'band-reset': edit(d => { d.outputs[eqOpen].bands[band] = resetBand(d.outputs[eqOpen].bands[band], band); return mirrorLinkedEq(d, eqOpen); }); return;
    case 'band-step': { const [key, direction] = v.split(','); bandStep(key, Number(direction)); return; }
    case 'align-open': align.open = !align.open; if (align.open) previewAlign(); render(); return;
    case 'align-close': align.open = false; render(); return;
    case 'align-unit': align.unit = v; previewAlign(); render(); return;
    case 'align-apply': if (align.preview) { const delays = align.preview.delays; edit(d => { delays.forEach((ms, n) => { if (ms !== null) d.outputs[n].delayMs = ms; }); }); } return;
    // Routing
    case 'route-cell': { const [row, col] = v.split(',').map(Number); route = {row, col}; render(); return; }
    case 'route-row': route = route.row === Number(v) && route.col === null ? {row: null, col: null} : {row: Number(v), col: null}; render(); return;
    case 'route-col': route = route.row === null && route.col === Number(v) ? {row: null, col: null} : {row: null, col: Number(v)}; render(); return;
    case 'route-feed': { const [row, col] = v.split(',').map(Number); edit(d => { d.outputs[row].source = col; const owner = d.buses.find(bus => bus.outputIds.includes(row)); if (owner) owner.layoutId = 'custom'; }); return; }
    case 'route-pair': { const [id, ear, col] = v.split(','); edit(d => { const pair = [...getBus(d, id).inputPair]; pair[Number(ear)] = Number(col); return setHeadphonePair(d, id, pair); }); return; }
    case 'route-toggle': { const [f, key] = v.split(';'); const x = crosspoint(c, route.row, route.col); setField(f, key, x.on ? 'off' : '0'); return; }
    // Speakers & headphones
    case 'set-detail': setDetail = setDetail === v ? null : v; render(); return;
    case 'set-add-phones': { const freeIds = c.outputs.map((o, n) => o.busId === null ? n : null).filter(n => n !== null); let n = 1, id = 'headphones'; while (c.buses.some(bus => bus.id === id)) { n += 1; id = `headphones-${n}`; } if (edit(d => createHeadphoneBus(d, id, freeIds.slice(-2)))) setDetail = id; return; }
    case 'set-remove': edit(d => removeBus(d, v)); return;
    case 'set-link': edit(d => setBusEqLink(d, v, !getBus(d, v).linkEq)); return;
    case 'addset-open': addSet = freshAddSet({label: '', layoutId: 'stereo', subShare: null, outputIds: [], error: ''}); render(); refocus({id: 'addset-label'}); return;
    case 'addset-close': addSet = null; render(); return;
    case 'addset-layout': addSet = freshAddSet({...addSet, layoutId: v, subShare: null, outputIds: [], error: ''}); render(); return;
    case 'addset-sub': addSet = freshAddSet({...addSet, subShare: v, outputIds: addSet.outputIds, error: ''}); render(); return;
    case 'addset-out': { const n = Number(v), ids = addSet.outputIds.includes(n) ? addSet.outputIds.filter(i => i !== n) : [...addSet.outputIds, n].sort((a, b) => a - b); addSet = {...addSet, outputIds: ids, error: ''}; render(); return; }
    case 'addset-go': {
      const wanted = addSet;
      let made = null;
      if (edit(d => { made = addSpeakerSet(d, {layoutId: wanted.layoutId, outputIds: wanted.outputIds, subShare: wanted.subShare, label: wanted.label.trim() || null}); return made; })) {
        addSet = null; toast(`${made.buses.at(-1).label} added. Switch to it in the Control Room once the preset is applied.`); render();
      } else if (addSet) { addSet.error = 'The speaker set was not added.'; render(); }
      return;
    }
    // Sources
    case 'src-add': edit(d => { addSource(d, {from: v === 'dante' ? 'dante' : 'usb', layout: '2.0'}); }); return;
    case 'src-remove': if (openStrip === v) openStrip = null; edit(d => removeSource(d, v)); return;
    case 'usb-return-reset': edit(d => resetUsbReturn(d)); return;
    case 'usb-return-cell': { const [row, col] = v.split(',').map(Number); const current = usbReturnOf(c.io)[row]; edit(d => setUsbReturn(d, row, current === col ? null : col)); return; }
    case 'dante-out-reset': edit(d => resetDanteOut(d)); return;
    case 'dante-out-cell': { const [row, col] = v.split(',').map(Number); const current = danteOutOf(c.io)[row]; edit(d => setDanteOut(d, row, current === col ? null : col)); return; }
    case 'usb-return-high-cell': {
      const [row, col] = v.split(',').map(Number), high = returnHighNow();
      if (!high) return;
      returnHighEdit = setReturnHigh(high, row, high[row] === col ? null : col); render(); scheduleUsbReturn(); return;
    }
    case 'dante-direct-cell': {
      const [row, col] = v.split(',').map(Number), direct = txDirectNow();
      if (!direct) return;
      try { txDirectEdit = setTxDirect(direct, danteOutOf(c.io), row, direct[row] === col ? null : col); }
      catch (e) { toast(e.message); return; }
      render(); scheduleDanteTx(); return;
    }
    case 'src-offer': { const [id, busId] = v.split(','); edit(d => { const s = d.sources.find(x => x.id === id); return setSourceOffered(d, id, busId, !(s.offered === null || s.offered.includes(busId))); }); return; }
    case 'src-offer-all': edit(d => { d.sources.find(s => s.id === v).offered = null; }); return;
    case 'src-level-step': { const [id, direction] = v.split(','); const s = c.sources.find(x => x.id === id); if (s) setField('src.levelDb', id, String(Math.max(SOURCE_LIMITS.levelDb[0], Math.min(SOURCE_LIMITS.levelDb[1], Math.round((s.levelDb + Number(direction) * 0.5) * 10) / 10)))); return; }
    // Input strips (Phase B)
    case 'strip-add': if (edit(d => { addStripToSource(d, v, 'monitor'); })) { openStrip = v; render(); } return;
    case 'strip-remove': if (openStrip === v) openStrip = null; edit(d => removeStripFromSource(d, v)); return;
    case 'strip-open': openStrip = openStrip === v ? null : v; render(); return;
    case 'strip-bypass': edit(d => { const s = d.sources.find(x => x.id === v); if (s?.strip) s.strip.bypass = !s.strip.bypass; }); return;
    case 'strip-reset': edit(d => { const s = d.sources.find(x => x.id === v); if (s?.strip) s.strip = defaultStrip(s.strip.tap); }); return;
    case 'strip-gate-en': edit(d => { const s = d.sources.find(x => x.id === v); if (s?.strip) s.strip.gate.enabled = !s.strip.gate.enabled; }); return;
    case 'strip-eq-en': edit(d => { const s = d.sources.find(x => x.id === v); if (s?.strip) s.strip.eq.enabled = !s.strip.eq.enabled; }); return;
    case 'strip-band-en': { const [sid, bi] = v.split(','); edit(d => { const s = d.sources.find(x => x.id === sid); if (s?.strip) s.strip.eq.bands[Number(bi)].enabled = !s.strip.eq.bands[Number(bi)].enabled; }); return; }
    case 'strip-comp-en': edit(d => { const s = d.sources.find(x => x.id === v); if (s?.strip) s.strip.comp.enabled = !s.strip.comp.enabled; }); return;
    case 'strip-gate-mode': { const [sid, mode] = v.split(','); edit(d => { const s = d.sources.find(x => x.id === sid); if (s?.strip) s.strip.gate.mode = mode; }); return; }
    case 'strip-gate-det': { const [sid, det] = v.split(','); edit(d => { const s = d.sources.find(x => x.id === sid); if (s?.strip) s.strip.gate.detector = det; }); return; }
    case 'strip-comp-det': { const [sid, det] = v.split(','); edit(d => { const s = d.sources.find(x => x.id === sid); if (s?.strip) s.strip.comp.detector = det; }); return; }
    case 'strip-band-pick': { const [sid, bi] = v.split(','); stripBand = {...stripBand, [sid]: Number(bi)}; render(); return; }
    case 'strip-band-type': { const [sid, bi, type] = v.split(','); stripBand = {...stripBand, [sid]: Number(bi)}; edit(d => { const s = d.sources.find(x => x.id === sid); if (s?.strip) s.strip.eq.bands[Number(bi)].type = type; }); return; }
    // Bass management
    case 'bass-toggle': edit(d => { d.bassEnabled = !d.bassEnabled; }); return;
    case 'bass-hp': edit(d => { d.inputs[Number(v)].crossover = !d.inputs[Number(v)].crossover; }); return;
    case 'bass-slope': edit(d => { for (const n of mains(d)) d.inputs[n].slope = Number(v); }); return;
    case 'lfe-slope': edit(d => { d.lfe.slope = Number(v); }); return;
    case 'bass-step': { const [f, direction] = v.split(','); bassStep(f, Number(direction)); return; }
    // New preset and layout
    case 'new-open': chooser = {mode: 'new', layoutId: null, name: 'New preset', error: ''}; ptab = 'outputs'; tab = 'processor'; render(); return;
    case 'layout-open': chooser = {mode: 'layout', layoutId: null, name: '', error: ''}; render(); return;
    case 'chooser-close': chooser = null; render(); return;
    case 'chooser-layout': chooser.layoutId = v; chooser.error = ''; render(); return;
    case 'chooser-blank': case 'chooser-go': {
      if (chooser.mode === 'layout') {
        const main = c.buses.find(bus => bus.kind === 'speakers'), layout = LAYOUTS.find(l => l.id === chooser.layoutId);
        const freeIds = c.outputs.map((o, n) => o.busId === null ? n : null).filter(n => n !== null);
        const ids = [...main.outputIds, ...freeIds].slice(0, Math.max(main.outputIds.length, layout.routing.length));
        const said = chooserNotes(layout.id);
        if (edit(d => { const next = applyBusLayout(d, main.id, layout.id, ids); next.bassEnabled = next.bassEnabled && next.outputs.some(o => o.role === 'sub'); return next; })) { chooser = null; eqOpen = null; if (said.length) toast(said.join(' ')); }
        return;
      }
      const taken = Object.keys(presetStore.cache || {}), title = chooser.name.trim();
      const problem = nameProblem(title, taken);
      if (problem) { chooser.error = problem; render(); return; }
      try {
        const made = name === 'chooser-blank' ? blankConfig(title) : (() => { const d = applyLayout(createConfig(), chooser.layoutId); d.name = title; return validateConfig(d); })();
        adopt(made, {isFresh: true}); editedSinceLoad = true; render();
      } catch (e) { chooser.error = e.message; render(); }
      return;
    }
    // System
    case 'big-toggle': prefs = {...prefs, big: !prefs.big}; if (!savePrefs(prefs)) toast('This browser will not remember the setting.'); render(); return;
    case 'sys-action': runAction(v); return;
    case 'sf-start': if (monitor && monitor.limits.start !== v) changeLimits({start: v}); return;
    case 'sf-lock': if (monitor) changeLimits({lock: !monitor.limits.lock}); return;
    case 'ptp-ts': changePtpTimestamps(v); return;
    case 'sample-rate': changeRate(Number(v)); return;
    case 'dante-follow': changeFollow(); return;
    case 'preset-run': { const [kind, target] = v.split(';'); runPreset(kind, target); return; }
    case 'preset-open': openPreset(v); return;
    case 'preset-rename': renamePreset(v); return;
    case 'preset-duplicate': duplicatePreset(v); return;
    case 'preset-export': download(`${presetSlug(v) || 'preset'}.json`, JSON.stringify(presetStore.cache[v], null, 2)); return;
    case 'preset-uninstall': uninstallListed(v); return;
    case 'preset-remove': removeListed(v); return;
    case 'log-refresh': loadLogs(); return;
    case 'log-copy': copyText(logLive[logService] || '').then(() => toast('Log copied.'), () => toast('This browser did not allow copying. Select the text instead.')); return;
    default:
  }
}

// The Clipboard API exists only on secure pages (HTTPS or localhost); on plain
// HTTP the older execCommand copy from a hidden text area still works.
function copyText(text) {
  if (navigator.clipboard?.writeText) return navigator.clipboard.writeText(text);
  const area = document.createElement('textarea');
  area.value = text;
  area.setAttribute('readonly', '');
  area.style.position = 'fixed';
  area.style.opacity = '0';
  document.body.append(area);
  area.select();
  let ok = false;
  try { ok = document.execCommand('copy'); } catch { ok = false; }
  area.remove();
  return ok ? Promise.resolve() : Promise.reject(new Error('copy refused'));
}

document.addEventListener('click', event => {
  for (const menu of document.querySelectorAll('details.menu[open]')) if (!menu.contains(event.target) || event.target.closest('.menu-items button')) menu.open = false;
  const b = event.target.closest('button');
  if (!b || b.disabled) return;
  if (b.dataset.tab) { tab = settleTab(role, b.dataset.tab); if (tab === 'control' || tab === 'system') refreshMonitor(); render(); return; }
  if (b.dataset.cr) {
    if (suppressStepClick && isStepOp(b.dataset.cr)) { suppressStepClick = false; return; }
    controlClick(b.dataset.cr, event); return;
  }
  if (b.dataset.ptab) { ptab = b.dataset.ptab; render(); return; }
  if (b.dataset.bar) { ({discard: discardChanges, keep: keepLive, apply: () => applyDraft(), 'save-as': () => applyDraft({saveAs: true}), save: saveOnly})[b.dataset.bar](); return; }
  if (b.dataset.export) {
    if (b.dataset.export === 'close') $('#export-dialog').close();
    else if (b.dataset.export === 'download') { download(exportState.file, exportState.text); $('#export-dialog').close(); }
    else { exportState.scope = b.dataset.export; renderExport(); }
    return;
  }
  if (b.dataset.act) {
    const d = b.dataset;
    // A segmented group names its target in the action: "set-mode:<id>".
    if (d.act.startsWith('set-mode:')) { const id = d.act.slice(9); edit(c => setHeadphoneMode(c, id, d.v)); return; }
    act(d.act, d.v, d.i === undefined || d.i === '' ? undefined : Number(d.i));
  }
});

document.addEventListener('change', async event => {
  const el = event.target;
  if (el.id === 'log-service') { logService = el.value; render(); return; }
  if (el.id === 'preset-import') { const file = el.files[0]; el.value = ''; if (file) importPresetFile(file); return; }
  if (el.id === 'eq-import-file') {
    const file = el.files[0]; if (!file || !eqImport) return;
    try { if (file.size > 200000) throw new Error('The file is too large to be an EQ'); eqImport.text = await file.text(); }
    catch (e) { eqImport.error = e.message; }
    checkImport(); render(); return;
  }
  if (el.dataset.f) setField(el.dataset.f, el.dataset.i ?? '', el.value);
  if (el.dataset.m) controlField(el.dataset.m, el.dataset.v ?? '', el.value);
});

function checkImport() {
  if (!eqImport) return;
  try { const result = importEq(eqImport.text); Object.assign(eqImport, {bands: result.bands, ready: true, error: '', note: `${result.count} band${result.count === 1 ? '' : 's'} from ${result.source === 'REW' ? 'REW' : 'an EQ file'}, ready to import. The other bands are switched off or flat.`}); }
  catch (e) { Object.assign(eqImport, {bands: null, ready: false, error: eqImport.text.trim() ? e.message : '', note: ''}); }
}

document.addEventListener('input', event => {
  const el = event.target;
  if (el.id === 'log-filter') {
    logQuery = el.value;
    const {logShown, logCount} = filterLogState();
    const out = $('#log-output'), count = $('#log-count');
    if (out) out.textContent = logShown;
    if (count) count.textContent = logCount;
    return;
  }
  if (el.id === 'chooser-name' && chooser) { chooser.name = el.value; return; }
  if (el.id === 'addset-label' && addSet) { addSet.label = el.value; return; }
  if (el.dataset.m === 'group-name' && crGroupEdit) { crGroupEdit.name = el.value; return; }
  if (el.id === 'export-name' && exportState) {
    const one = exportState.scope === 'one' && eqOpen !== null;
    exportState.name = el.value.trim();
    const name = exportState.name || `${presetSlug(config.name) || 'preset'}-eq${one ? `-out${eqOpen + 1}` : ''}`;
    exportState.file = `${name.replace(/[^A-Za-z0-9 ._-]/g, '-')}.json`;
    const note = $('#export-file-note');
    if (note) note.textContent = `Saves as ${exportState.file}`;
    return;
  }
  if (el.id === 'eq-import-text' && eqImport) {
    eqImport.text = el.value; checkImport();
    const note = $('#eq-import-note'); note.textContent = eqImport.error || eqImport.note; note.className = eqImport.error ? 'warn-text' : 'muted';
    $('#eq-import-run').disabled = !eqImport.ready; return;
  }
  if (el.dataset.align !== undefined) {
    align.text[Number(el.dataset.align)] = el.value; previewAlign();
    config.outputs.forEach((_, i) => { const node = document.getElementById(`align-ms-${i}`); if (node) { const ms = align.preview?.delays?.[i]; node.textContent = ms === null || ms === undefined ? '' : `${msText(ms)} ms`; } });
    const note = $('#align-note'); note.textContent = align.error || align.note || 'A delay is at most 10 ms, about 3.4 m (11 ft) of difference.'; note.className = align.error ? 'warn-text' : 'muted';
    document.querySelector('[data-act="align-apply"]').disabled = !align.preview || align.preview.farthest === null || Boolean(align.error);
  }
});

document.addEventListener('keydown', event => {
  const typing = event.target.matches?.('input, textarea, select');
  if (event.key === 'Escape' && eqDrag) { event.preventDefault(); endEqDrag(true); render(); return; }
  if ((event.metaKey || event.ctrlKey) && event.key.toLowerCase() === 'z' && !typing && tab === 'processor' && !document.querySelector('dialog[open]')) {
    event.preventDefault(); if (event.shiftKey) redo(); else undo(); return;
  }
  // Enter in a field takes the value, as leaving the field does.
  if (event.key === 'Enter' && event.target.matches?.('input[data-f], input[data-m]')) { event.target.blur(); return; }
  if (tab === 'control' && controlKey(event, typing)) return;
  const node = event.target.closest?.('[data-eq-node]');
  if (!node || node.disabled || !['ArrowLeft', 'ArrowRight', 'ArrowUp', 'ArrowDown'].includes(event.key)) return;
  event.preventDefault();
  const index = Number(node.dataset.eqNode), b = config.outputs[eqOpen].bands[index];
  if (index !== band) { band = index; render(); return; }
  if (!b.enabled) return;
  // A run of nudges on one band is one step to undo.
  const key = `${eqOpen}:${index}`;
  if (nudgeKey !== key) { history.record(clone(config)); nudgeKey = key; }
  const dx = event.key === 'ArrowRight' ? 1 / 600 : event.key === 'ArrowLeft' ? -1 / 600 : 0, dy = event.key === 'ArrowUp' ? -1 / 480 : event.key === 'ArrowDown' ? 1 / 480 : 0;
  const next = dragEqBand(b, dx, dy, event.metaKey || event.ctrlKey);
  config.outputs[eqOpen].bands[index] = next;
  linkEq(); markDraft(); drawEq();
  const dlg = $('#eq-dialog');
  const freqInput = dlg.querySelector('[data-f="band.frequency"]');
  const gainInput = dlg.querySelector('[data-f="band.gainDb"]');
  const qInput = dlg.querySelector('[data-f="band.q"]');
  if (freqInput) freqInput.value = next.frequency >= 1000 ? next.frequency.toFixed(0) : next.frequency.toFixed(1);
  if (gainInput) gainInput.value = dbText(next.gainDb);
  if (qInput) qInput.value = next.q.toFixed(2);
  renderBar();
});

// --------------------------------------------------- the control service
//
// The page is fully usable with no device. One slow poll keeps the state
// current; the service publishes a cached snapshot, so the poll costs the
// device the same for one browser or ten.

let pollTimer = null, healthBusy = false;
onAccessProblem(problem => { access = problem; renderChrome(); });

async function pollHealth() {
  if (healthBusy) return;
  healthBusy = true;
  try {
    const read = await readHealth();
    if (read.access) {
      // Signed out, refused or rate-limited: the service is there, so the page
      // stays connected on its last snapshot. A later good read clears it.
      access = read.access; renderChrome(); return;
    }
    access = null;
    const next = read.health, wasConnected = Boolean(health), before = JSON.stringify(health?.profile);
    health = next;
    settleWideEdits();
    const wasRole = role;
    role = pageRole(next, role);
    // The monitor role reads no presets and follows no Apply (role.mjs).
    const operator = operatorRole(role);
    if (!wasConnected && next) {
      if (rebootRequested) { rebootRequested = false; actionLocal = null; toast('The Pi is back.'); }
      if (operator) { await adoptStore(piStore()); followLivePreset(next); } else render();
    } else if (wasConnected && !next) {
      toast(!operator ? 'Lost the device. The Control Room comes back when it answers again.'
        : shutdownRequested ? 'The device has powered off. When its lights stop, unplug the USB cable, then the network cable.'
        : rebootRequested ? 'The Pi is rebooting. This page reconnects by itself when it answers again; your draft is still here.'
        : 'Lost the device. Your draft is still here; presets are back in this browser.');
      shutdownRequested = false; meterShown = null; srcShown = null;
      await adoptStore(browserStore(storageKey));
    } else if (role !== wasRole) {
      // Signed in or out without a reload: what the page reads follows the role.
      if (operator) { await adoptStore(piStore()); followLivePreset(next); }
      else { stopApplyPolling(); cancelLiveCompile(); liveQueue.cancel(); render(); }
    } else if (next && operator && before !== JSON.stringify(next.profile)) {
      // The running preset changed (from here or elsewhere): the list of presets may have too.
      try { await presetStore.refresh(); } catch { /* the next poll tries again */ }
      followLivePreset(next);
    }
    if (next?.apply && !applyPoll && operator) {
      applyStatus = null; // the snapshot is the truth while nothing of ours is running
      if (next.apply.inFlight || next.apply.pending) startApplyPolling();
    }
    if (!next) { cancelLiveCompile(); liveQueue.cancel(); liveLastSent = null; sender.cancel(); overlay.clear(); monitor = null; }
    // The Control Room is drawn only while the device offers it.
    if (tab === 'control' && !monitorOffered(next) && !monitorEngine(next) && operator) { tab = 'status'; render(); }
    if (tab === 'control' && monitorOffered(next) && !monitor) refreshMonitor();
    if (tab === 'system' && monitorKind(next, 'monitor-limits')) refreshMonitor();
    // Self-heal: the engine runs something other than what this page last
    // sent, and nothing is pending or in flight: send the draft again.
    const foreign = next?.dspLive?.state === 'applied' && liveLastSent && next.dspLive.sha256 !== liveLastSent ? next.dspLive.sha256 : null;
    liveForeignSeen = foreign && foreign === liveForeignSeen.sha ? {sha: foreign, polls: liveForeignSeen.polls + 1} : {sha: foreign, polls: foreign ? 1 : 0};
    if (foreign && liveForeignSeen.polls >= 2 && Date.now() - liveLastReceiptAt > 3000 && foreign !== liveAnsweredForeign
        && !liveQueue.busy && !next.apply?.pending && !next.apply?.inFlight && effectiveLive().state === 'live') {
      liveAnsweredForeign = foreign; liveLastSent = null;
      scheduleLive();
    }
    renderLive();
  } finally { healthBusy = false; }
}

/** Swap the preset store, keeping the page usable if the new one cannot be read. */
async function adoptStore(store) {
  try { await store.refresh(); presetStore = store; }
  catch (e) { toast(`Could not read the presets from ${store.label}: ${e.message}`); return; }
  render();
}

function startPolling() {
  if (pollTimer) return;
  pollHealth();
  // Pause while the tab is hidden: an idle page should not keep the device busy.
  pollTimer = setInterval(() => { if (!document.hidden) pollHealth(); }, POLL_MS);
}
document.addEventListener('visibilitychange', () => {
  syncMonitorStream();
  if (!document.hidden) {
    pollHealth();
    if ((tab === 'control' && monitorOffered(health)) || (tab === 'system' && monitorKind(health, 'monitor-limits'))) refreshMonitor();
    pollMeters();
  }
});

render();
startPolling();
