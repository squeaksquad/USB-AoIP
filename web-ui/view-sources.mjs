// Processor > Sources (preset model v4 + Phase B fixed-strip input DSP):
// what the speakers and headphones can listen to, plus each source's optional
// linked Gate/Expander -> 4-band Biquad EQ -> Compressor channel strip,
// live gain-reduction bars, and real-time CPU budget readout.
// Pure: state in, HTML text out (zero inline styles, zero inline handlers).
import { SOURCE_LAYOUTS, SOURCE_LAYOUT_IDS, SOURCE_LIMITS, CUSTOM_LAYOUT, domainWidth, firstChoices, channelSpan, sourceOffered,
  loopbackRisks, offeredBounds, isDefaultUsbOnlySources, usbReturnOf, isIdentityReturn, USB_RETURN_CHANNELS } from './sources.mjs';
import { estimateConfigBudget, stripSummaryText, STRIP_BAND_TYPES } from './strip.mjs';
import { esc, pressed, options, disabledAttr, numField, dbText } from './ui.mjs';

const DOMAINS = [['usb', 'USB'], ['dante', 'Dante']];
const BAND_TYPE_OPTIONS = [
  ['bell', 'Bell'],
  ['lowShelf', 'Low shelf'],
  ['highShelf', 'High shelf'],
  ['highPass', 'High pass'],
  ['lowPass', 'Low pass'],
];
const GATE_MODE_OPTIONS = [['expander', 'Expander'], ['gate', 'Gate']];
const DETECTOR_OPTIONS = [['peak', 'Peak'], ['rms', 'RMS']];
const words = db => `${db < 0 ? '−' : db > 0 ? '+' : ''}${Math.abs(Math.round(db * 10) / 10).toFixed(1)} dB`;
const plainNum = (v, digits = 1) => String(Math.round(v * (10 ** digits)) / (10 ** digits));

function stripDrawer(source) {
  const st = source.strip;
  const id = esc(source.id);
  const name = esc(source.label);
  const g = st.gate, e = st.eq, comp = st.comp;
  const isDante = source.from === 'dante';
  const tapOptions = isDante ? [['monitor', 'Monitor'], ['print', 'Print']] : [['monitor', 'Monitor']];

  const bandRows = e.bands.map((band, bi) => {
    const k = `${source.id},${bi}`;
    const pass = band.type === 'highPass' || band.type === 'lowPass';
    return `<div class="strip-eq-row${band.enabled ? '' : ' is-off'}">
      <button type="button" class="toggle strip-band-en" data-act="strip-band-en" data-v="${esc(k)}" ${pressed(band.enabled)} aria-label="Enable EQ band ${bi + 1} on ${name}">B${bi + 1}</button>
      <select data-f="strip.eq.type" data-i="${esc(k)}" aria-label="Band ${bi + 1} type on ${name}">${options(BAND_TYPE_OPTIONS, band.type)}</select>
      ${numField({f: 'strip.eq.frequency', i: k, value: plainNum(band.frequency, 0), label: `Band ${bi + 1} frequency (Hz)`, unit: 'Hz'})}
      ${pass
        ? '<span class="muted strip-eq-flat">12 dB/oct</span>'
        : numField({f: 'strip.eq.gainDb', i: k, value: dbText(band.gainDb), label: `Band ${bi + 1} gain (dB)`, unit: 'dB'})}
      ${numField({f: 'strip.eq.q', i: k, value: plainNum(band.q, 2), label: `Band ${bi + 1} Q`, unit: 'Q'})}
    </div>`;
  }).join('');

  return `<div class="strip-drawer" data-strip-editor="${id}">
    <div class="strip-head">
      <div class="strip-head-left">
        <strong>Input strip · ${source.width} ch linked</strong>
        <label class="inline">Tap <select data-f="strip.tap" data-i="${id}" aria-label="Input strip tap for ${name}">${options(tapOptions, st.tap)}</select></label>
        <button type="button" class="toggle strip-bypass-btn" data-act="strip-bypass" data-v="${id}" ${pressed(st.bypass)} aria-label="Bypass input strip on ${name}">${st.bypass ? 'Bypassed' : 'Active'}</button>
      </div>
      <div class="strip-head-right">
        <button type="button" data-act="strip-reset" data-v="${id}" title="Reset gate, EQ and compressor to defaults">Reset</button>
        <button type="button" data-act="strip-remove" data-v="${id}" title="Remove this input strip (needs Apply)">Remove strip</button>
      </div>
    </div>
    ${st.tap === 'print'
      ? '<p class="banner note strip-print-note"><strong>Print tap:</strong> Processes Dante RX before both USB recording and Control Room monitoring. When bypassed (settled), skips float conversion completely so Dante→USB stays bit-exact.</p>'
      : '<p class="muted strip-note"><strong>Monitor tap:</strong> Processes this source ahead of Control Room mixing only. DAW recording and any overlapping unstriped sources stay dry. Parameter and bypass changes play live without restarting audio.</p>'}
    <div class="strip-grid">
      <div class="strip-card${g.enabled ? ' is-on' : ''}">
        <div class="strip-card-head">
          <strong>Gate / Expander</strong>
          <button type="button" class="toggle" data-act="strip-gate-en" data-v="${id}" ${pressed(g.enabled)}>${g.enabled ? 'On' : 'Off'}</button>
        </div>
        <div class="strip-fields">
          <label class="strip-field"><span>Mode</span><select data-f="strip.gate.mode" data-i="${id}">${options(GATE_MODE_OPTIONS, g.mode)}</select></label>
          <label class="strip-field"><span>Detector</span><select data-f="strip.gate.detector" data-i="${id}">${options(DETECTOR_OPTIONS, g.detector)}</select></label>
          <label class="strip-field"><span>Threshold</span>${numField({f: 'strip.gate.thresholdDb', i: source.id, value: dbText(g.thresholdDb), label: 'Gate threshold (dB)', unit: 'dB'})}</label>
          ${g.mode === 'expander' ? `<label class="strip-field"><span>Ratio</span>${numField({f: 'strip.gate.ratio', i: source.id, value: plainNum(g.ratio, 1), label: 'Expander ratio', unit: ':1'})}</label>` : ''}
          <label class="strip-field"><span>Range</span>${numField({f: 'strip.gate.rangeDb', i: source.id, value: plainNum(g.rangeDb, 1), label: 'Gate max attenuation (dB)', unit: 'dB'})}</label>
          <label class="strip-field"><span>Attack</span>${numField({f: 'strip.gate.attackMs', i: source.id, value: plainNum(g.attackMs, 1), label: 'Gate attack (ms)', unit: 'ms'})}</label>
          <label class="strip-field"><span>Hold</span>${numField({f: 'strip.gate.holdMs', i: source.id, value: plainNum(g.holdMs, 0), label: 'Gate hold (ms)', unit: 'ms'})}</label>
          <label class="strip-field"><span>Release</span>${numField({f: 'strip.gate.releaseMs', i: source.id, value: plainNum(g.releaseMs, 0), label: 'Gate release (ms)', unit: 'ms'})}</label>
        </div>
      </div>

      <div class="strip-card strip-card-eq${e.enabled ? ' is-on' : ''}">
        <div class="strip-card-head">
          <strong>4-Band EQ</strong>
          <button type="button" class="toggle" data-act="strip-eq-en" data-v="${id}" ${pressed(e.enabled)}>${e.enabled ? 'On' : 'Off'}</button>
        </div>
        <div class="strip-eq-list">${bandRows}</div>
      </div>

      <div class="strip-card${comp.enabled ? ' is-on' : ''}">
        <div class="strip-card-head">
          <strong>Compressor</strong>
          <button type="button" class="toggle" data-act="strip-comp-en" data-v="${id}" ${pressed(comp.enabled)}>${comp.enabled ? 'On' : 'Off'}</button>
        </div>
        <div class="strip-fields">
          <label class="strip-field"><span>Detector</span><select data-f="strip.comp.detector" data-i="${id}">${options(DETECTOR_OPTIONS, comp.detector)}</select></label>
          <label class="strip-field"><span>Threshold</span>${numField({f: 'strip.comp.thresholdDb', i: source.id, value: dbText(comp.thresholdDb), label: 'Compressor threshold (dB)', unit: 'dB'})}</label>
          <label class="strip-field"><span>Ratio</span>${numField({f: 'strip.comp.ratio', i: source.id, value: plainNum(comp.ratio, 1), label: 'Compressor ratio', unit: ':1'})}</label>
          <label class="strip-field"><span>Knee</span>${numField({f: 'strip.comp.kneeDb', i: source.id, value: plainNum(comp.kneeDb, 1), label: 'Compressor soft knee (dB)', unit: 'dB'})}</label>
          <label class="strip-field"><span>Attack</span>${numField({f: 'strip.comp.attackMs', i: source.id, value: plainNum(comp.attackMs, 1), label: 'Compressor attack (ms)', unit: 'ms'})}</label>
          <label class="strip-field"><span>Release</span>${numField({f: 'strip.comp.releaseMs', i: source.id, value: plainNum(comp.releaseMs, 0), label: 'Compressor release (ms)', unit: 'ms'})}</label>
          <label class="strip-field"><span>Makeup</span>${numField({f: 'strip.comp.makeupDb', i: source.id, value: dbText(comp.makeupDb), label: 'Compressor makeup gain (dB)', unit: 'dB'})}</label>
        </div>
      </div>
    </div>
  </div>`;
}

function row(S, source, n) {
  const c = S.config, name = esc(source.label), id = esc(source.id);
  const custom = source.map !== null;
  const layouts = [...(custom ? [[CUSTOM_LAYOUT, `Custom map · ${source.width} ch`]] : []),
    ...SOURCE_LAYOUT_IDS.filter(key => SOURCE_LAYOUTS[key].width <= domainWidth(source.from, c.io)).map(key => [key, SOURCE_LAYOUTS[key].label])];
  const firsts = firstChoices(source.from, source.width, c.io).map(first => [first, channelSpan(first, source.width)]);
  const all = source.offered === null;
  const offers = `<div class="src-offers" role="group" aria-label="Who can listen to ${name}">
      <button type="button" class="toggle" data-act="src-offer-all" data-v="${id}" ${pressed(all)} title="Every speaker set and headphones, also ones added later">All</button>
      ${c.buses.map(bus => `<button type="button" class="toggle" data-act="src-offer" data-v="${id},${esc(bus.id)}" ${pressed(sourceOffered(source, bus.id))} aria-label="Offer ${name} to ${esc(bus.label)}">${esc(bus.label)}</button>`).join('')}</div>`;
  const hasStrip = source.strip !== null && source.strip !== undefined;
  const isOpen = hasStrip && S.openStrip === source.id;
  const stripControls = hasStrip
    ? `<div class="src-strip-ctl">
        <button type="button" class="toggle strip-byp-mini" data-act="strip-bypass" data-v="${id}" ${pressed(source.strip.bypass)} aria-label="Bypass strip on ${name}">${source.strip.bypass ? 'Bypassed' : 'Strip on'}</button>
        <button type="button" class="toggle strip-edit-btn" data-act="strip-open" data-v="${id}" ${pressed(isOpen)} aria-label="Edit input strip on ${name}">${esc(stripSummaryText(source.strip))}</button>
        <span class="strip-gr" id="srcgr-${id}" title="Gain reduction (Gate / Comp)">
          <span class="muted">G</span><span class="gr-bar gate" id="srcgrg-${id}" aria-hidden="true"><i></i></span>
          <span class="muted">C</span><span class="gr-bar comp" id="srcgrc-${id}" aria-hidden="true"><i></i></span>
          <span class="muted strip-gr-text" id="srcgrt-${id}">0.0 dB</span>
        </span>
      </div>`
    : `<div class="src-strip-ctl"><button type="button" data-act="strip-add" data-v="${id}" title="Add a linked Gate / 4-band EQ / Compressor input strip">Add strip</button></div>`;

  return `<div class="src-row${isOpen ? ' is-open' : ''}" data-source="${id}">
    <div class="src-main">
      <span class="num">${String(n + 1).padStart(2, '0')}</span>
      <input type="text" class="name" data-f="src.label" data-i="${id}" data-k="src.label:${id}" value="${name}" maxlength="${SOURCE_LIMITS.label}" aria-label="Name of source ${n + 1}">
      <label class="inline">From <select data-f="src.from" data-i="${id}" aria-label="Where ${name} comes from">${options(DOMAINS, source.from)}</select></label>
      <label class="inline">Layout <select data-f="src.layout" data-i="${id}" aria-label="Layout of ${name}">${options(layouts, custom ? CUSTOM_LAYOUT : source.layout)}</select></label>
      <label class="inline">Channels <select data-f="src.first" data-i="${id}" aria-label="${source.from === 'usb' ? 'Computer' : 'Dante'} channels of ${name}">${options(firsts, source.first)}</select></label>
      <div class="stepper src-level"><span>Level</span>
        <button type="button" data-act="src-level-step" data-v="${id},-1" aria-label="Lower the level of ${name} by 0.5 dB">−</button>
        ${numField({f: 'src.levelDb', i: source.id, value: dbText(source.levelDb), label: `Level of ${source.label}, in dB, from −60 to +12`, unit: 'dB'})}
        <button type="button" data-act="src-level-step" data-v="${id},1" aria-label="Raise the level of ${name} by 0.5 dB">+</button></div>
      <button type="button" data-act="src-remove" data-v="${id}" ${disabledAttr(c.sources.length <= 1)} aria-label="Remove ${name}" title="${c.sources.length <= 1 ? 'A preset keeps at least one source' : 'Remove this source'}">Remove</button>
    </div>
    <div class="src-sub">
      <span class="muted">Offered to</span>${offers}
      ${stripControls}
      <span class="src-meter"><span class="mini-meter" id="srcm-${id}" aria-hidden="true"><i></i><b></b></span><span class="muted" id="srcp-${id}">${S.connected ? 'No signal' : ''}</span></span>
    </div>
    ${isOpen ? stripDrawer(source) : ''}
  </div>`;
}

/**
 * To the computer (USB return, Milestone D2): which Dante receive channel
 * each of the sixteen USB inputs of the computer carries. S.usbReturnEngine:
 * whether the device takes a map now (null when not connected).
 * S.danteRxProblem: why this preset's Dante width does not fit the device.
 * S.deviceIo: the device's widths from health, or null.
 */
function usbReturnSection(S) {
  const c = S.config, map = usbReturnOf(c.io), width = c.io.danteRx;
  const choices = [['', 'Off'], ...Array.from({length: width}, (_, n) => [String(n), `Dante ${n + 1}`])];
  const identity = isIdentityReturn(map);
  const rows = Array.from({length: USB_RETURN_CHANNELS}, (_, n) => {
    const v = map[n];
    return `<label class="usb-ret-row"><span class="usb-ret-usb">USB ${n + 1}</span><span class="usb-ret-arrow" aria-hidden="true">←</span>
      <select data-f="usb.return" data-i="${n}" aria-label="What USB ${n + 1} to the computer carries">${options(choices, v === null || v === undefined ? '' : String(v))}</select></label>`;
  }).join('');
  const device = S.deviceIo ? ` This device receives ${S.deviceIo.danteRx}.` : '';
  const engine = S.usbReturnEngine === false
    ? '<p class="banner warn usb-ret-engine" role="status"><strong>Warning:</strong> This device does not take a USB return map now (it needs the Dante engine with the selector, and Apply). The computer gets Dante 1–16 until it does; the map is kept in the preset.</p>' : '';
  const problem = S.danteRxProblem ? `<p class="banner warn usb-ret-width" role="status"><strong>Warning:</strong> ${esc(S.danteRxProblem)}</p>` : '';
  return `<section class="panel usb-ret-panel" aria-label="To the computer (USB return)">
    <div class="row-head"><div><strong class="title">To the computer (USB return)</strong> <span class="muted">Which Dante input each of the computer's sixteen inputs records. Changes play at once on a device running this preset; no restart.</span></div>
      <div class="toolbar"><label class="inline">Dante receive <select data-f="io.danteRx" aria-label="Dante receive channels of this preset">${options([['16', '16 channels'], ['32', '32 channels']], String(width))}</select></label>
        <button type="button" data-act="usb-return-reset" ${disabledAttr(identity)} title="${identity ? 'USB 1–16 already carry Dante 1–16' : 'USB 1–16 carry Dante 1–16 again'}">Reset to 1–16</button></div></div>
    <p class="muted usb-ret-note">Preset made for ${width} Dante receive channels.${device} Changes apply immediately to the device and persist across audio restarts.</p>
    ${engine}${problem}
    <div class="usb-ret-grid">${rows}</div>
  </section>`;
}

/**
 * S.config is the draft. S.sourcesEngine / S.stripsEngine: engine capability
 * flags from /api/health (null when not connected). S.openStrip: source ID of
 * the currently expanded input strip drawer (or null).
 */
export function sourcesView(S) {
  const c = S.config, sources = c.sources, full = sources.length >= SOURCE_LIMITS.sources;
  const plain = isDefaultUsbOnlySources(sources);
  const hasStrips = sources.some(s => s.strip !== null && s.strip !== undefined);
  const rate = S.rate || c.sampleRate || 48000;
  const budget = S.stripBudget || estimateConfigBudget(c, rate);
  const risks = loopbackRisks(sources);
  const bounds = offeredBounds(c).filter(b => b.count > 1);
  const ch = S.sourceChanges;
  const pending = !ch || (!ch.live && !ch.restart) ? ''
    : `<p class="banner note src-pending" role="status">${ch.restart ? `${ch.restart} change${ch.restart === 1 ? '' : 's'} to the sources need${ch.restart === 1 ? 's' : ''} a restart of audio (Apply).` : ''}${ch.live ? ` ${ch.live} live change${ch.live === 1 ? '' : 's'} ${ch.restart ? 'would otherwise play at once' : `play${ch.live === 1 ? 's' : ''} at once on a device running this preset`}.` : ''}</p>`;
  const budgetRow = hasStrips
    ? `<div class="src-budget${budget.overBudget ? ' is-over' : ''}" role="status">
        <span class="src-budget-label"><strong>DSP budget (${Math.round(rate / 100) / 10} kHz):</strong> ${budget.totalUs.toFixed(1)} / ${budget.ceilingUs.toFixed(0)} µs/ms (${Math.round(budget.pct)}%)</span>
        <meter class="src-budget-bar" min="0" max="${budget.ceilingUs}" low="${Math.round(budget.ceilingUs * 0.7)}" high="${Math.round(budget.ceilingUs * 0.9)}" optimum="${Math.round(budget.ceilingUs * 0.3)}" value="${Math.min(budget.totalUs, budget.ceilingUs)}"></meter>
        ${budget.overBudget ? '<span class="warn-text">Over real-time budget — remove or narrow strips before applying.</span>' : '<span class="muted">Worst-case active load (all strips un-bypassed)</span>'}
      </div>`
    : '';
  // Guard unused import lint while keeping band types verified.
  void STRIP_BAND_TYPES;
  return `<section class="panel src-panel" aria-label="Sources">
    <div class="row-head"><div><strong class="title">Sources</strong> <span class="muted">What the speakers and headphones can listen to: runs of channels from the computer (USB) or from Dante. Levels, names and strip parameters play live; routing or adding/removing strips needs a restart.</span></div>
      <div class="toolbar"><span class="muted">${sources.length} of ${SOURCE_LIMITS.sources}</span>
        <button type="button" data-act="src-add" data-v="usb" ${disabledAttr(full)} title="${full ? `A preset has at most ${SOURCE_LIMITS.sources} sources` : 'Two channels from the computer, to start with'}">Add USB source</button>
        <button type="button" data-act="src-add" data-v="dante" ${disabledAttr(full)} title="${full ? `A preset has at most ${SOURCE_LIMITS.sources} sources` : 'Two Dante inputs, to start with'}">Add Dante source</button></div></div>
    ${S.sourcesEngine === false && !plain ? '<p class="banner warn src-engine" role="status"><strong>Warning:</strong> This device\'s engine does not take sources yet: it plays the computer\'s sixteen channels and nothing else. A preset with other sources cannot be applied until the engine is updated.</p>' : ''}
    ${S.stripsEngine === false && hasStrips ? '<p class="banner warn src-strips-engine" role="status"><strong>Warning:</strong> This device\'s engine does not support input DSP strips yet. Remove the strips or update the audio engine before applying.</p>' : ''}
    ${budgetRow}
    ${risks.length ? `<p class="banner note src-loop" role="status">${esc(risks.map(r => `${r.label} (Dante ${r.span})`).join(', '))} listen${risks.length === 1 ? 's' : ''} to Dante inputs 1–16. If this device's own outputs come back on those inputs (a loop return), the source carries the computer's audio a few milliseconds late: played together with the computer it sounds hollow (comb filtering), and at full level it can feed back. Keep such a source turned down, or do not sum it with the computer.</p>` : ''}
    ${pending}
    <div class="src-rows">${sources.map((source, n) => row(S, source, n)).join('')}</div>
    ${bounds.length ? `<p class="muted src-bounds">If every source offered played at once: ${bounds.map(b => `${esc(b.label)} ${Number.isFinite(b.sumDb) ? esc(words(b.sumDb)) : 'silent'}`).join(' · ')}. Above 0 dB the sum can clip before the level knob; the Control Room shows the sum of what is actually picked.</p>` : ''}
    <p class="muted">Each source is laid onto the same sixteen programme channels the rest of the preset works in (L R C LFE Ls Rs …), so routing, bass management and EQ treat every source alike. Mono (L+R) plays on left and right, 3 dB down each; Mono (C) plays on the centre.</p>
  </section>
  ${usbReturnSection(S)}`;
}
