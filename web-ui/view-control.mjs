// Control Room (phase 3): a card per speaker set and per headphones (or one
// Main volume card and the set switch when there are several speaker sets),
// the Sources grid when the device's monitor has sources (version 2),
// and the overview of each playing speaker set. Pure: C is controlRoom(...)
// from monitor.mjs, out comes HTML text. Nothing here is part of a preset.
//
// Three numbers are set from script after a redraw, as custom properties, as
// the meters are: the knob's angle (data-rot), a tile's place in the room
// (data-x, data-y) and every meter level (by id). No inline styles.
import { esc, pressed, disabledAttr } from './ui.mjs';
import { dbWords, LEVEL_MIN } from './monitor.mjs';
import { SIGNIN_PATH } from './role.mjs';

const cr = (...parts) => `data-cr="${esc(parts.join(';'))}"`;

function bank(c) {
  if (c.vertical) {
    return `<div class="cr-bank" aria-hidden="true">${c.outputs.map((o, i) => `<div class="cr-bar-cell${c.outputs.length > 8 && i % 2 ? ' low' : ''}">
      <span class="clip-light" id="cro-${esc(c.key)}-${o.n}"></span><span class="bar cr-bar" id="crm-${esc(c.key)}-${o.n}"><i></i><b></b></span>
      <span class="cr-tag${o.sub ? ' sub' : ''}">${esc(o.tag)}</span></div>`).join('')}</div>`;
  }
  return `<div class="cr-hbank" aria-hidden="true">${c.outputs.map(o => `<div class="cr-hrow"><span class="cr-tag${o.sub ? ' sub' : ''}">${esc(o.tag)}</span>
    <span class="mini-meter" id="crm-${esc(c.key)}-${o.n}"><i></i><b></b></span><span class="clip-light" id="cro-${esc(c.key)}-${o.n}"></span></div>`).join('')}</div>`;
}

function card(c) {
  const k = c.key, t = c.title;
  const trims = !c.trims ? '' : `<div class="cr-trims" role="group" aria-label="Speaker sets and their trims">${c.trims.map(s => `<div class="cr-trim${s.playing ? ' playing' : ''}">
      <span class="cr-trim-name"><i class="dot${s.playing ? ' on' : ''}" aria-hidden="true"></i><strong>${esc(s.label)}</strong><span class="muted">plays at ${esc(s.plays)}</span></span>
      <span class="muted">Trim</span>
      <button type="button" class="step" ${cr('trim-step', s.id, -1)} aria-label="Lower the ${esc(s.label)} trim by 0.5 dB">−</button>
      <input type="text" inputmode="text" class="cr-num" data-m="trim" data-v="${esc(s.id)}" value="${esc(dbWords(s.trim))}" aria-label="${esc(s.label)} trim in dB, from −12 to +12">
      <button type="button" class="step" ${cr('trim-step', s.id, 1)} aria-label="Raise the ${esc(s.label)} trim by 0.5 dB">+</button></div>`).join('')}</div>`;
  const folds = !c.showFolds ? '' : `<div class="cr-folds" role="group" aria-label="Listen as"><span class="muted">Listen as</span>${c.folds.map(f => `<button type="button" ${cr('fold', k, f.fold)} ${pressed(f.on)} aria-label="Listen as ${esc(f.label)}">${esc(f.label)}</button>`).join('')}</div>`;
  const subs = !c.subs ? '' : `<button type="button" class="cr-subs${c.subs.on ? '' : ' off'}" ${cr('subs')} ${pressed(c.subs.on)}
      title="${c.subs.on ? 'The subwoofers are playing. Click to mute them; their bass is not sent to the main speakers.' : 'The subwoofers are muted, and their bass is not sent to the main speakers. Click to turn them on.'}"
      aria-label="${c.subs.on ? 'Subwoofers on. Mute the subwoofers; their bass is not sent to the main speakers.' : 'Subwoofers off: muted, their bass is not sent to the main speakers. Turn them on.'}">${c.subs.on ? 'Subwoofers on' : 'Subwoofers off'}</button>`;
  const refFields = !c.refOpen ? '' : !c.canStore
    ? `<span class="muted">Reference ${esc(dbWords(c.ref))}${c.note ? ` · ${esc(c.note)}` : ''}.</span>`
    : c.locked
    ? `<span class="muted">Reference ${esc(dbWords(c.ref))}${c.note ? ` · ${esc(c.note)}` : ''}. The reference is locked on the System tab.</span>`
    : `<span class="muted">Reference</span><input type="text" inputmode="text" class="cr-num cr-ref" data-m="ref" data-v="${esc(k)}" value="${esc(dbWords(c.ref))}" aria-label="${esc(t)} reference level in dB" ${disabledAttr(c.busy)}>
      <input type="text" class="cr-note" data-m="note" data-v="${esc(k)}" value="${esc(c.note)}" maxlength="64" placeholder="What it measures, e.g. 79 dB SPL" aria-label="What the ${esc(t)} reference measures" ${disabledAttr(c.busy)}>`;
  const refRow = c.refOpen || subs ? `<div class="cr-refrow">${subs}${refFields}</div>` : '';
  return `<section class="cr-card kind-${esc(c.kind)}${c.wide ? ' wide' : ''}" id="cr-card-${esc(k)}" aria-label="${esc(t)} level">
    <div class="cr-knob-box">
      <div class="cr-ring" aria-hidden="true">${c.leds.map(cls => `<i class="led${cls ? ` ${cls}` : ''}"></i>`).join('')}</div>
      <button type="button" class="cr-knob" role="slider" data-knob="${esc(k)}" data-rot="${c.angle}" aria-label="${esc(t)} level. Drag up or down, or use the arrow keys."
        aria-valuemin="${LEVEL_MIN}" aria-valuemax="${c.maxDb}" aria-valuenow="${c.level}" aria-valuetext="${esc(dbWords(c.level))}"><span class="cr-pointer${c.mute ? ' muted' : ''}" aria-hidden="true"></span></button>
    </div>
    <div class="cr-controls dense">
      <div class="cr-head"><strong class="cr-title">${esc(t)}</strong>
        <button type="button" class="cr-state${c.tone ? ` tone-${c.tone}` : ''}" ${cr('ref-toggle', k)} aria-expanded="${c.refOpen}" aria-label="Reference settings for ${esc(t)}: ${esc(c.state)}" title="Reference settings">${esc(c.state)}</button></div>
      <input type="text" inputmode="text" class="cr-level" data-m="level" data-v="${esc(k)}" value="${esc(dbWords(c.level))}" aria-label="${esc(t)} level in dB, from ${esc(dbWords(LEVEL_MIN))} to ${esc(dbWords(c.maxDb))}">
      <div class="cr-buttons">
        <button type="button" ${cr('step', k, -1)} aria-label="Lower ${esc(t)} by 1 dB">−</button>
        <button type="button" ${cr('step', k, 1)} aria-label="Raise ${esc(t)} by 1 dB">+</button>
        <button type="button" class="cr-dim" ${cr('dim', k)} ${pressed(c.dim)}>Dim</button>
        <button type="button" class="cr-mute" ${cr('mute', k)} ${pressed(c.mute)}>Mute</button>
      </div>
      <div class="cr-ref-buttons">
        <button type="button" ${cr('to-ref', k)} aria-label="Go to the reference level, ${esc(dbWords(c.ref))}" title="Go to the reference level, ${esc(dbWords(c.ref))}">Ref</button>
        ${c.locked || !c.canStore ? '' : `<button type="button" class="cr-set" ${cr('set-ref', k)} aria-label="Store ${esc(dbWords(c.level))} as the reference for ${esc(t)}" title="Store ${esc(dbWords(c.level))} as the reference for ${esc(t)}" ${disabledAttr(c.busy)}>Set</button>`}
      </div>
    </div>
    <div class="cr-side">
      <span class="cr-peak"><span class="cr-hearing${c.hearing === 'Silent' ? ' silent' : ''}" title="${esc(c.hearing)}">${esc(c.hearing)}</span><span id="crp-${esc(k)}">${esc(c.peakText)}</span></span>
      ${bank(c)}
    </div>
    ${trims}${folds}${refRow}
  </section>`;
}

function talkbackBar(C) {
  const T = C.talkback;
  if (!T) return '';
  return `<div class="cr-talkback" role="group" aria-label="Talkback">
    <button type="button" class="cr-tb-btn" ${cr('talk')} ${pressed(T.on)} title="${esc(T.title)}" aria-label="${esc(T.aria)}">${T.on ? 'Talking' : 'Talkback'}</button>
    <select class="cr-tb-in" data-m="talk-in" aria-label="Talkback microphone">${T.options.map(o => `<option value="${o.n}"${o.selected ? ' selected' : ''}>${esc(o.label)}</option>`).join('')}</select>
    <div class="cr-tb-trim"><span class="muted">Level</span><button type="button" class="step" ${cr('talk-db-step', -1)} aria-label="Lower the talkback level by 0.5 dB">−</button>
      <input type="text" inputmode="text" class="cr-num" data-m="talk-db" value="${esc(dbWords(T.db))}" aria-label="Talkback level in dB, from −24 to +12">
      <button type="button" class="step" ${cr('talk-db-step', 1)} aria-label="Raise the talkback level by 0.5 dB">+</button></div>
  </div>`;
}

// Sources (a version 2 monitor): a row per source, a column per speaker set
// and headphones. One source plays in a set unless its Sum is on; headphones
// follow the speakers until Follow is switched off, and then, with Sum, each
// source has a level of its own in them (the cue mix).
function sourcesGrid(C, sourceTrimsOpen) {
  const S = C.sources;
  if (!S) return '';
  const head = S.columns.map(col => `<div class="cr-src-col kind-${esc(col.kind)}" role="columnheader">
      <strong>${esc(col.label)}</strong>
      <span class="cr-src-toggles">${col.follow === null ? '' : `<button type="button" class="cr-follow" ${cr('follow', col.id)} ${pressed(col.follow)} aria-label="${esc(col.label)} follow the speakers" title="${col.follow ? `Playing what ${esc(col.following || 'the speakers')} plays. Click to choose sources for ${esc(col.label)} alone.` : `Click to play what the speakers play.`}">Follow</button>`}
        <button type="button" class="cr-sum" ${cr('sum', col.id)} ${pressed(col.sum)} ${disabledAttr(Boolean(col.following))} aria-label="Sum sources in ${esc(col.label)}" title="${col.sum ? 'Every picked source plays, added together. Click to play one at a time.' : 'One source plays at a time. Click to add sources together.'}">Sum</button></span>
      <span class="cr-src-sum${col.hot ? ' hot' : ''}${col.silent ? ' silent' : ''}" id="crh-${esc(col.id)}" title="${col.silent ? 'Nothing is picked: this set is silent.' : 'The most the picked sources can add up to, before the level knob'}">${col.silent ? 'Silent' : col.several || col.hot ? `Sum ${esc(col.sumText)}` : esc(col.sumText)}</span></div>`).join('');
  const rows = S.rows.map(row => `<div class="cr-src-row" id="crs-row-${esc(row.id)}" role="row">
      <div class="cr-src-name" role="rowheader"><span class="cr-src-label"><strong>${esc(row.label)}</strong><span class="tag from-${esc(row.from)}">${esc(row.badge)}</span></span>
        <span class="cr-src-meter"><span class="mini-meter" id="crsm-${esc(row.id)}" aria-hidden="true"><i></i><b></b></span><span class="cr-src-peak muted" id="crsp-${esc(row.id)}">No signal</span></span></div>
      <div class="cr-src-trim" role="cell"><button type="button" class="step" ${cr('src-trim-step', row.id, -1)} aria-label="Lower the ${esc(row.label)} trim by 0.5 dB">−</button>
        <input type="text" inputmode="text" class="cr-num" data-m="src-trim" data-v="${esc(row.id)}" value="${esc(dbWords(row.trim))}" aria-label="${esc(row.label)} trim in dB, from −24 to ${esc(dbWords(S.srcMaxDb))}">
        <button type="button" class="step" ${cr('src-trim-step', row.id, 1)} aria-label="Raise the ${esc(row.label)} trim by 0.5 dB">+</button></div>
      ${row.cells.map((cell, n) => { const col = S.columns[n]; return `<div class="cr-src-cell" role="cell">${cell.offered
        ? `<button type="button" class="cr-src-pick${cell.locked ? ' locked' : ''}" ${cr('src', cell.set, row.id)} ${pressed(cell.on)} ${disabledAttr(cell.locked)} aria-label="${cell.locked ? `${esc(col.label)} follow the speakers: ${esc(row.label)} ${cell.on ? 'is playing' : 'is not playing'}` : col.sum ? `${cell.on ? 'Take' : 'Add'} ${esc(row.label)} ${cell.on ? 'out of' : 'to'} ${esc(col.label)}` : `Listen to ${esc(row.label)} on ${esc(col.label)}`}"><i class="dot${cell.on ? ' on' : ''}" aria-hidden="true"></i><span>${cell.on ? 'On' : col.sum && !cell.locked ? 'Add' : 'Off'}</span></button>`
        : '<span class="muted" title="This source is not offered to this set (Processor, Sources)">—</span>'}</div>`; }).join('')}</div>`).join('');
  const cues = S.cues.map(mix => `<div class="cr-cues" id="crc-mix-${esc(mix.set)}" role="group" aria-label="${esc(mix.label)} cue mix"><span class="cr-cues-title"><strong>${esc(mix.label)} cue mix</strong><span class="muted">each source's level in ${esc(mix.label)} alone</span></span>
      ${mix.rows.map(r => `<div class="cr-cue" id="crc-${esc(mix.set)}-${esc(r.src)}"><span class="cr-cue-name">${esc(r.label)}</span>
        <button type="button" class="step" ${cr('cue-step', mix.set, `${r.src},-1`)} aria-label="Lower ${esc(r.label)} in ${esc(mix.label)} by 0.5 dB">−</button>
        <input type="text" inputmode="text" class="cr-num" data-m="cue" data-v="${esc(mix.set)},${esc(r.src)}" value="${esc(dbWords(r.cueDb))}" aria-label="${esc(r.label)} cue level in ${esc(mix.label)}, in dB, from −60 to ${esc(dbWords(S.srcMaxDb))}">
        <button type="button" class="step" ${cr('cue-step', mix.set, `${r.src},1`)} aria-label="Raise ${esc(r.label)} in ${esc(mix.label)} by 0.5 dB">+</button></div>`).join('')}</div>`).join('');
  return `<section class="cr-sources" id="cr-sources" aria-label="Sources">
    <div class="row-head"><div class="cr-room-title"><strong>Sources</strong>${S.netActive
      ? '<span class="cr-net" role="status" title="A Dante source is playing. It keeps playing when the computer stops sending audio."><i class="dot on" aria-hidden="true"></i>Dante source live, with or without the computer</span>'
      : '<span class="muted">what each set of speakers and headphones listens to</span>'}</div>
      ${C.canStore ? `<div class="toolbar"><button type="button" class="cr-edit-sources" ${cr('edit-sources')} title="Processor, Sources: which sources the preset has and who they are offered to">Edit sources</button></div>` : ''}</div>
    <div class="cr-src-scroll"><div class="cr-src-grid cols-${S.columns.length}" role="table" aria-label="Sources and where they play">
      <div class="cr-src-row cr-src-head" role="row"><div role="columnheader" class="muted">Source
        <button type="button" class="cr-trims-toggle" ${cr('source-trims')} aria-expanded="${sourceTrimsOpen}" aria-label="Source trims">Trim</button></div><div role="columnheader" class="muted">Trim</div>${head}</div>
      ${rows}</div></div>
    ${cues}
    <p class="muted cr-src-hint">Click to switch what a column hears. A dash means the source is not offered there${C.canStore ? ' (Edit sources)' : ''}.</p>
    ${talkbackBar(C)}
  </section>`;
}

function setSwitch(C) {
  if (!C.several) return '';
  return `<div class="cr-sets" role="group" aria-label="Which speakers are playing">${C.setSwitch.map(s => `<button type="button" class="cr-set-pick${s.id === 'all' ? ' all' : ''}" ${cr('active', s.id)} ${pressed(s.on)} aria-label="${esc(s.aria)}">
    <i class="dot${s.lit ? ' on' : ''}" aria-hidden="true"></i><span class="cr-set-text"><strong>${esc(s.label)}</strong><span class="cr-set-sub">${esc(s.sub)}</span></span>
    ${s.meter ? `<span class="mini-meter" id="crs-${esc(s.id)}" aria-hidden="true"><i></i><b></b></span>` : ''}</button>`).join('')}</div>`;
}

function tile(r, t, placed) {
  const what = r.editing ? (t.picked ? `Take ${t.name} out of the new group` : `Add ${t.name} to the new group`) : `${t.soloed ? 'Stop soloing' : 'Solo'} ${t.name}`;
  return `<div class="cr-tile${t.soloed ? ' soloed' : ''}${t.muted ? ' muted' : ''}${t.picked ? ' picked' : ''}"${placed ? ` data-x="${t.x}" data-y="${t.y}"` : ''}>
    <button type="button" class="cr-tile-name" ${cr(r.editing ? 'pick' : 'solo', r.id, t.n)} ${pressed(r.editing ? t.picked : t.soloed)} aria-label="${esc(what)}"><strong>${esc(t.name)}</strong><span class="mini-meter" id="crt-${esc(r.id)}-${t.n}" aria-hidden="true"><i></i><b></b></span></button>
    <button type="button" class="cr-s" ${cr('solo', r.id, t.n)} ${pressed(t.soloed)} aria-label="${t.soloed ? 'Stop soloing' : 'Solo'} ${esc(t.name)}">S</button>
    <button type="button" class="cr-m" ${cr('out-mute', r.id, t.n)} ${pressed(t.muted)} aria-label="${t.muted ? 'Unmute' : 'Mute'} ${esc(t.name)}">M</button></div>`;
}

// The overview's Pre / Post switch: only when the device meters before the level knob.
function taps(C) {
  if (!C.taps) return '';
  return `<div class="cr-taps" role="group" aria-label="Where the overview meters are taken">${C.taps.map(t => `<button type="button" ${cr('overview', t.id)} ${pressed(t.on)} title="${esc(t.title)}" aria-label="${esc(t.title)}">${esc(t.label)}</button>`).join('')}</div>`;
}

function room(C, r) {
  const chips = r.chips.map(g => `<div class="cr-chip${g.soloOn ? ' solo' : g.muteOn ? ' mute' : ''}${g.custom ? ' custom' : ''}"><span>${esc(g.name)}</span>
      <button type="button" class="cr-s" ${cr('group-solo', r.id, g.outs.join(','))} ${pressed(g.soloOn)} aria-label="Solo ${esc(g.name)}. Hold Command or Control to add to the current solo.">S</button>
      <button type="button" class="cr-m" ${cr('group-mute', r.id, g.outs.join(','))} ${pressed(g.muteOn)} aria-label="${g.muteOn ? 'Unmute' : 'Mute'} ${esc(g.name)}">M</button>
      ${g.custom ? `<button type="button" class="cr-x" ${cr('group-remove', r.id, g.custom)} aria-label="Remove the group ${esc(g.name)}">×</button>` : ''}</div>`).join('');
  const editor = !r.editing ? '' : `<div class="cr-group-edit" role="group" aria-label="New group">
      <input type="text" data-m="group-name" value="${esc(r.groupName)}" maxlength="40" placeholder="Group name" aria-label="Group name">
      <span class="muted" id="cr-group-hint">${r.picked ? `${r.picked} picked.` : 'Pick speakers in the room below.'}</span>
      <button type="button" class="primary" ${cr('group-save', r.id)} ${disabledAttr(!r.picked)}>Save group</button><button type="button" ${cr('group-cancel')}>Cancel</button></div>`;
  return `<section class="cr-room-panel" id="cr-room-${esc(r.id)}" aria-label="${esc(r.title)}">
    <div class="row-head"><div class="cr-room-title"><strong>${esc(r.title)}</strong><span class="muted">solo and mute · ${esc(C.overviewNote)}</span></div>
      <div class="toolbar">${C.anySolo ? `<button type="button" class="cr-clear-solo" ${cr('clear-solo')}>Clear solo</button>` : ''}
        <button type="button" class="cr-clear-clips" ${cr('clear-clips')} data-clips ${C.anyClip ? '' : 'hidden'}>Clear clips</button>
        ${r.idle ? `<button type="button" class="cr-new-group" ${cr('group-new', r.id)}>New group</button>` : ''}${taps(C)}</div></div>
    ${chips ? `<div class="cr-chips dense" role="group" aria-label="Solo and mute groups">${chips}</div>` : ''}
    ${editor}
    ${r.tiles.length ? `<div class="cr-room" role="group" aria-label="${esc(r.title)}, seen from above. Click a speaker to solo it. Solo and mute here are not saved.">
      <span class="cr-front" aria-hidden="true">FRONT</span><i class="cr-listener" aria-hidden="true"></i>${r.tiles.map(t => tile(r, t, true)).join('')}</div>` : ''}
    ${r.unplaced.length ? `<span class="muted">Not shown in the room: ${esc(r.unplaced.join(', '))}.</span><div class="cr-loose">${r.loose.map(t => tile(r, t, false)).join('')}</div>` : ''}
  </section>`;
}

export function controlRoomView(C, {sourceTrimsOpen = false} = {}) {
  const head = `<section class="cr-header" aria-label="Control Room">
    <div class="row-head"><div class="toolbar"><strong class="title">Control Room</strong>
      <button type="button" class="quiet cr-keys-btn" ${cr('keys')} aria-expanded="${C.keysOpen}">Keyboard shortcuts</button></div>
      <span class="muted">Everything here is <strong class="cr-instant">instant</strong>, is not part of a preset, and is kept on the device across restarts.</span></div>
    ${C.keysOpen ? `<div class="cr-keys" role="group" aria-label="Keyboard shortcuts">${C.keys.map(([k, text]) => `<span><kbd>${esc(k)}</kbd><span class="muted">${esc(text)}</span></span>`).join('')}
      <span class="muted cr-keys-note">They work while the Control Room has the keyboard focus (click anywhere on it first) and not while you are typing in a field.</span></div>` : ''}
    ${C.refused ? `<p class="banner warn" role="status"><strong>Warning:</strong> The device refused the last change and kept what it had: ${esc(C.refused)}</p>` : ''}
  </section>`;
  if (C.empty) return `${head}<p class="muted">This preset has no speaker sets or headphones, so there is nothing to control.${C.canStore ? ' Add one on Processor.' : ''}</p>`;
  return `${head}
    <div class="cr-cards${C.several || C.cards.length > 2 ? ' grid' : ''}">${C.cards.map(card).join('')}</div>
    ${sourcesGrid(C, sourceTrimsOpen)}
    ${setSwitch(C)}
    ${C.rooms.map(r => room(C, r)).join('')}`;
}

/**
 * The monitor role's Control Room when the device does not offer it (the
 * Dante service down, no monitor in the running preset): a sentence, the
 * device's reason when it gave one, and the way in for an operator.
 */
export function controlUnavailableView(reason = '') {
  return `<section class="cr-header" aria-label="Control Room">
    <p><strong>The Control Room is not available right now.</strong>${reason ? ` <span class="muted">${esc(reason)}</span>` : ''}</p>
    <p class="muted">It comes back by itself when the device offers it again. To change anything else on the device, <a href="${SIGNIN_PATH}">sign in</a>.</p>
  </section>`;
}
