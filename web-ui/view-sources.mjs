// Processor > Sources (preset model v4): what the speakers and headphones can
// listen to. A source is a run of channels from the computer (USB) or from
// the Dante inputs, laid onto the programme; which one plays is chosen in the
// Control Room. Saved in the preset. Pure: state in, HTML text out.
//
// The input strip (gate, EQ, compressor) of a source is a later phase: a
// source's `strip` is kept as it is and nothing here draws or edits it.
import { SOURCE_LAYOUTS, SOURCE_LAYOUT_IDS, SOURCE_LIMITS, CUSTOM_LAYOUT, domainWidth, firstChoices, channelSpan, sourceOffered,
  loopbackRisks, offeredBounds, isDefaultUsbOnlySources } from './sources.mjs';
import { esc, pressed, options, disabledAttr, numField, dbText } from './ui.mjs';

const DOMAINS = [['usb', 'USB'], ['dante', 'Dante']];
const words = db => `${db < 0 ? '−' : db > 0 ? '+' : ''}${Math.abs(Math.round(db * 10) / 10).toFixed(1)} dB`;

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
  return `<div class="src-row" data-source="${id}">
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
      <span class="src-meter"><span class="mini-meter" id="srcm-${id}" aria-hidden="true"><i></i><b></b></span><span class="muted" id="srcp-${id}">${S.connected ? 'No signal' : ''}</span></span>
    </div>
  </div>`;
}

/**
 * S.config is the draft. S.sourcesEngine: true when the device's engine
 * takes sources, false when it does not, null when not connected.
 * S.sourceChanges: sourceChanges(baseline, draft) from changes.mjs, or absent.
 */
export function sourcesView(S) {
  const c = S.config, sources = c.sources, full = sources.length >= SOURCE_LIMITS.sources;
  const plain = isDefaultUsbOnlySources(sources);
  const risks = loopbackRisks(sources);
  const bounds = offeredBounds(c).filter(b => b.count > 1);
  const ch = S.sourceChanges;
  const pending = !ch || (!ch.live && !ch.restart) ? ''
    : `<p class="banner note src-pending" role="status">${ch.restart ? `${ch.restart} change${ch.restart === 1 ? '' : 's'} to the sources need${ch.restart === 1 ? 's' : ''} a restart of audio (Apply).` : ''}${ch.live ? ` ${ch.live} level or name change${ch.live === 1 ? '' : 's'} ${ch.restart ? 'would otherwise play at once' : `play${ch.live === 1 ? 's' : ''} at once on a device running this preset`}.` : ''}</p>`;
  return `<section class="panel src-panel" aria-label="Sources">
    <div class="row-head"><div><strong class="title">Sources</strong> <span class="muted">What the speakers and headphones can listen to: runs of channels from the computer (USB) or from Dante. Which one plays is chosen in the Control Room. A level or a name changes as you type; anything else needs a restart.</span></div>
      <div class="toolbar"><span class="muted">${sources.length} of ${SOURCE_LIMITS.sources}</span>
        <button type="button" data-act="src-add" data-v="usb" ${disabledAttr(full)} title="${full ? `A preset has at most ${SOURCE_LIMITS.sources} sources` : 'Two channels from the computer, to start with'}">Add USB source</button>
        <button type="button" data-act="src-add" data-v="dante" ${disabledAttr(full)} title="${full ? `A preset has at most ${SOURCE_LIMITS.sources} sources` : 'Two Dante inputs, to start with'}">Add Dante source</button></div></div>
    ${S.sourcesEngine === false && !plain ? '<p class="banner warn src-engine" role="status"><strong>Warning:</strong> This device\'s engine does not take sources yet: it plays the computer\'s sixteen channels and nothing else. A preset with other sources cannot be applied until the engine is updated.</p>' : ''}
    ${risks.length ? `<p class="banner note src-loop" role="status">${esc(risks.map(r => `${r.label} (Dante ${r.span})`).join(', '))} listen${risks.length === 1 ? 's' : ''} to Dante inputs 1–16. If this device's own outputs come back on those inputs (a loop return), the source carries the computer's audio a few milliseconds late: played together with the computer it sounds hollow (comb filtering), and at full level it can feed back. Keep such a source turned down, or do not sum it with the computer.</p>` : ''}
    ${pending}
    <div class="src-rows">${sources.map((source, n) => row(S, source, n)).join('')}</div>
    ${bounds.length ? `<p class="muted src-bounds">If every source offered played at once: ${bounds.map(b => `${esc(b.label)} ${Number.isFinite(b.sumDb) ? esc(words(b.sumDb)) : 'silent'}`).join(' · ')}. Above 0 dB the sum can clip before the level knob; the Control Room shows the sum of what is actually picked.</p>` : ''}
    <p class="muted">Each source is laid onto the same sixteen programme channels the rest of the preset works in (L R C LFE Ls Rs …), so routing, bass management and EQ treat every source alike. Mono (L+R) plays on left and right, 3 dB down each; Mono (C) plays on the centre.</p>
  </section>`;
}
