// Processor > Routing: which computer channel feeds which output. Columns are
// the sixteen channels from the computer, rows the device's sixteen outputs.
// Three kinds of crosspoint, as the preset model has them: a speaker's feed
// (one per speaker), bass sent to a subwoofer (a level), and a headphone mix.
import { esc, pad, pressed, numField, options, dbText, disabledAttr } from './ui.mjs';
import { usbReturnOf, isIdentityReturn, USB_RETURN_CHANNELS, danteOutOf, isIdentityDanteOut, DANTE_TX_CHANNELS } from './sources.mjs';
import { effectiveDirect } from './usb-wide.mjs';

/** What sits at (output row, computer column): {kind, on, text, level}. */
export function crosspoint(config, row, col) {
  const o = config.outputs[row], bus = config.buses.find(b => b.outputIds.includes(row));
  if (!bus || o.role === 'unused') return {kind: 'none', on: false, text: ''};
  if (bus.kind === 'headphones') {
    const ear = bus.outputIds.indexOf(row);
    if (bus.inputMode === 'downmix') {
      const level = bus.downmixMatrix?.[col]?.[ear] ?? null;
      return {kind: 'mix', on: level !== null, level, ear, busId: bus.id, text: level === null ? '' : dbText(level)};
    }
    return {kind: 'pair', on: bus.inputPair?.[ear] === col, ear, busId: bus.id, text: bus.inputPair?.[ear] === col ? '●' : ''};
  }
  if (o.role === 'sub') {
    const level = config.sends[col][row];
    return {kind: 'bass', on: level !== null, level, text: level === null ? '' : dbText(level)};
  }
  return {kind: 'feed', on: o.source === col, text: o.source === col ? '●' : ''};
}

function detail(S) {
  const c = S.config, {row, col} = S.route;
  if (row === null && col === null) return '<span class="muted">Click a crosspoint to change it, an output\'s name to move it or change its job, or a computer channel to name it.</span>';
  if (row === null) {
    return `<strong>Computer channel ${col + 1}</strong><label class="inline">Name <input type="text" data-f="in.label" data-i="${col}" data-k="in.label:${col}" value="${esc(c.inputs[col].label)}" maxlength="64" aria-label="Name of computer channel ${col + 1}"></label>
      <span class="muted">Names belong to this preset. The computer still sees channels 1 to 16.</span>`;
  }
  const o = c.outputs[row], bus = c.buses.find(b => b.outputIds.includes(row));
  if (col === null) {
    const roles = [['speaker', 'Speaker'], ['sub', 'Subwoofer'], ['unused', 'Not in use']];
    return `<strong>Output ${row + 1} · ${esc(o.label)}</strong>
      <label class="inline">Move to channel <select data-f="route.move" data-i="${row}" aria-label="Move this output to channel">${options(c.outputs.map((v, i) => [i, `${pad(i)} · ${i === row ? 'here' : v.label}`]), row)}</select></label>
      ${bus?.kind === 'headphones' ? '<span class="muted">Part of the headphones.</span>' : `<label class="inline">Use as <select data-f="route.role" data-i="${row}" aria-label="What this output is used as">${options(roles, o.role)}</select></label>`}
      <span class="muted">Moving trades places with the output on that channel; level, delay and EQ go with each.</span>`;
  }
  const x = crosspoint(c, row, col), name = `${c.inputs[col].label} to ${o.label}`;
  if (x.kind === 'none') return `<strong>${esc(o.label)}</strong><span class="muted">This output is not in use. Click its name to give it a job.</span>`;
  if (x.kind === 'feed') return `<strong>${esc(name)}</strong>${x.on ? '<span class="muted">This is the speaker\'s feed. A speaker has one.</span>'
    : `<button type="button" class="primary" data-act="route-feed" data-v="${row},${col}">Feed ${esc(o.label)} from ${esc(c.inputs[col].label)}</button>`}`;
  if (x.kind === 'pair') return `<strong>${esc(name)}</strong>${x.on ? '<span class="muted">This ear is fed from this channel.</span>'
    : `<button type="button" class="primary" data-act="route-pair" data-v="${esc(x.busId)},${x.ear},${col}">Feed this ear from ${esc(c.inputs[col].label)}</button>`}`;
  const f = x.kind === 'bass' ? 'send' : 'mix', i = x.kind === 'bass' ? `${col},${row}` : `${x.busId},${col},${x.ear}`;
  const blocked = x.kind === 'bass' && col !== c.lfe.input && !c.bassEnabled;
  return `<strong>${esc(name)}</strong>
    <button type="button" class="toggle" data-act="route-toggle" data-v="${f};${esc(i)}" ${pressed(x.on)}>${x.on ? 'On' : 'Off'}</button>
    ${numField({f, i, value: dbText(x.level), label: `Send level of ${name}, in dB, or off`, unit: 'dB'})}
    <span class="muted">${blocked ? 'Bass management is off, so this send is silent until it is switched on.' : 'Type a level, or off.'}</span>`;
}

export function routingView(S) {
  const c = S.config, {row: selRow, col: selCol} = S.route;
  const head = `<tr><th scope="col" class="corner">Output ↓ · Computer →</th>${c.inputs.map((v, i) => `<th scope="col"><button type="button" class="col-head" data-act="route-col" data-v="${i}" ${pressed(selRow === null && selCol === i)} aria-label="Computer channel ${i + 1}, ${esc(v.label)}"><span>${i + 1}</span><strong>${esc(v.label)}</strong></button></th>`).join('')}</tr>`;
  const body = c.outputs.map((o, row) => `<tr class="${o.role === 'unused' ? 'row-spare' : ''}"><th scope="row"><button type="button" class="row-head-btn" data-act="route-row" data-v="${row}" ${pressed(selRow === row && selCol === null)} aria-label="Output ${row + 1}, ${esc(o.label)}">${pad(row)} ${esc(o.label)}</button></th>${c.inputs.map((v, col) => {
    const x = crosspoint(c, row, col);
    return `<td><button type="button" class="x x-${x.kind} ${x.on ? 'on' : ''}" data-act="route-cell" data-v="${row},${col}" ${pressed(selRow === row && selCol === col)} aria-label="${esc(v.label)} to ${esc(o.label)}${x.on ? `, ${x.kind === 'feed' || x.kind === 'pair' ? 'connected' : `${x.text} dB`}` : ', off'}">${esc(x.text)}</button></td>`;
  }).join('')}</tr>`).join('');
  return `<section class="panel" aria-label="Routing">
    <div class="row-head"><div><strong class="title">Routing</strong> <span class="muted">Columns are the channels from the computer, rows are the device's outputs.
      <span class="key x-feed">Speaker feed</span> <span class="key x-bass">bass to a subwoofer</span> <span class="key x-mix">headphone mix</span>. A number is that send's level in dB.</span></div></div>
    <div class="route-detail" id="route-detail">${detail(S)}</div>
    <div class="table-scroll dense"><table class="route-grid"><thead>${head}</thead><tbody>${body}</tbody></table></div>
    <p class="muted">Patch the sixteen logical outputs onto Dante transmit channels and the Dante receive channels onto USB inputs below.</p></section>
  ${danteOutSection(S)}
  ${usbReturnSection(S)}`;
}

const bankDividerClass = (col, width) => (width > 16 && col === 16 ? ' class="bank-split"' : col > 0 && col % 8 === 0 ? ' class="bank-group"' : '');

/**
 * Dante outputs: which Dante transmit channel (1..N) each of the sixteen
 * logical device outputs is sent on. Picking a channel already in use swaps
 * the two outputs so two outputs never collide on the same Dante transmit slot.
 * S.txDirect (a 32-channel device, else null): USB 17-32's direct transmit
 * channels, drawn as sixteen more rows; they are the device's, not the preset's.
 */
export function danteOutSection(S) {
  const c = S.config, map = danteOutOf(c.io), width = c.io.danteTx ?? 16;
  const identity = isIdentityDanteOut(map), cols = Array.from({length: width}, (_, n) => n);
  const split = col => bankDividerClass(col, width);
  const head = `<tr><th scope="col" class="corner">Output ↓ · Dante →</th>${cols.map(col => `<th scope="col"${split(col)}><span class="usb-ret-col">${col + 1}</span></th>`).join('')}</tr>`;
  const body = Array.from({length: DANTE_TX_CHANNELS}, (_, row) => {
    const o = c.outputs[row], v = map[row], patched = Number.isInteger(v) && v < width;
    const label = o?.label || `Out ${row + 1}`;
    return `<tr class="${o?.role === 'unused' ? 'row-spare' : ''}"><th scope="row" class="usb-ret-head"><span class="usb-ret-name dante-out-name">${pad(row)} ${esc(label)}</span><span class="usb-ret-tag${patched ? '' : ' off'}">${patched ? `· ${v + 1}` : 'Off'}</span></th>${cols.map(col => {
      const on = patched && v === col;
      return `<td${split(col)}><button type="button" class="x x-feed${on ? ' on' : ''}" data-act="dante-out-cell" data-v="${row},${col}" ${pressed(on)} aria-label="Output ${row + 1} ${esc(label)} to Dante ${col + 1}${on ? ', connected' : ', off'}">${on ? '●' : ''}</button></td>`;
    }).join('')}</tr>`;
  }).join('') + directRows(S, map, width, cols, split);
  const device = S.deviceIo ? ` This device transmits ${S.deviceIo.danteTx}.` : '';
  const engine = S.danteTxEngine === false
    ? '<p class="banner warn dante-out-engine" role="status"><strong>Warning:</strong> This device does not take a Dante TX map now (it needs the Dante engine with the Dante TX map, and Apply). Outputs stay on Dante 1–16 until it does; the patch is kept in the preset.</p>' : '';
  const problem = S.danteTxProblem ? `<p class="banner warn dante-out-width" role="status"><strong>Warning:</strong> ${esc(S.danteTxProblem)}</p>` : '';
  return `<section class="panel dante-out-panel" aria-label="Dante outputs">
    <div class="row-head"><div><strong class="title">Dante outputs</strong> <span class="tag${identity ? '' : ' on'}">${identity ? 'outputs 1–16 on Dante 1–16' : 'custom patch'}</span>
      <span class="muted">Which of the ${width} Dante outputs each of the 16 outputs${S.txDirect ? ' and USB 17–32' : ''} is sent on. Picking one already in use swaps the two.</span></div>
      <div class="toolbar"><label class="inline">Dante transmit <select data-f="io.danteTx" aria-label="Dante transmit channels of this preset">${options([['16', '16 channels'], ['32', '32 channels']], String(width))}</select></label>
        <button type="button" data-act="dante-out-reset" ${disabledAttr(identity)} title="${identity ? 'Outputs 1–16 already go to Dante 1–16' : 'Outputs 1–16 go to Dante 1–16 again'}">Reset to 1–16</button></div></div>
    <p class="muted dante-out-note">Preset made for ${width} Dante transmit channels.${device} Changes play at once; no restart.</p>${S.txDirect ? `
    <p class="muted dante-direct-note">USB 17–32 are sent direct: they bypass the processor and are not delay-aligned with the processed outputs. They are this device's patch, not the preset's.</p>` : ''}
    ${engine}${problem}
    <div class="table-scroll dense"><table class="route-grid usb-ret-matrix dante-out-matrix${width > 16 ? ' wide' : ''}"><thead>${head}</thead><tbody>${body}</tbody></table></div>
  </section>`;
}

/** USB 17-32 sent direct (S.txDirect), as rows under the sixteen outputs; '' on a 16-channel device. */
function directRows(S, map, width, cols, split) {
  if (!S.txDirect) return '';
  const outputs = map.map(v => (Number.isInteger(v) && v < width ? v : null));
  const direct = effectiveDirect(outputs, S.txDirect);
  return direct.map((v, n) => {
    const usb = n + 17, patched = Number.isInteger(v) && v < width;
    return `<tr class="dante-direct-row"><th scope="row" class="usb-ret-head"><span class="usb-ret-name dante-out-name">${pad(n + 16)} USB ${usb} direct</span><span class="usb-ret-tag${patched ? '' : ' off'}">${patched ? `· ${v + 1}` : 'Off'}</span></th>${cols.map(col => {
      const on = patched && v === col, owner = outputs.indexOf(col);
      const taken = owner >= 0 ? ` disabled title="Dante ${col + 1} is used by output ${owner + 1}"` : '';
      return `<td${split(col)}><button type="button" class="x x-feed${on ? ' on' : ''}" data-act="dante-direct-cell" data-v="${n},${col}" ${pressed(on)}${taken} aria-label="USB ${usb} direct to Dante ${col + 1}${on ? ', connected' : ', off'}">${on ? '●' : ''}</button></td>`;
    }).join('')}</tr>`;
  }).join('');
}

/**
 * To the computer (USB return): which Dante receive channel each of the
 * computer's sixteen USB inputs records, as a crosspoint matrix. One column
 * per Dante receive channel (16 or 32), one row per USB input; a row has at
 * most one crosspoint on, a column may feed several rows. S.usbReturnEngine:
 * whether the device takes a map now (null when not connected).
 * S.danteRxProblem: why this preset's Dante width does not fit the device.
 * S.deviceIo: the device's widths from health, or null. S.returnHigh (a
 * 32-channel device, else null): USB 17-32's entries, drawn as sixteen more
 * rows; they are the device's, not the preset's.
 */
export function usbReturnSection(S) {
  const c = S.config, map = usbReturnOf(c.io), width = c.io.danteRx;
  const identity = isIdentityReturn(map), cols = Array.from({length: width}, (_, n) => n);
  const split = col => bankDividerClass(col, width);
  const head = `<tr><th scope="col" class="corner">USB ↓ · Dante →</th>${cols.map(col => `<th scope="col"${split(col)}><span class="usb-ret-col">${col + 1}</span></th>`).join('')}</tr>`;
  const body = Array.from({length: USB_RETURN_CHANNELS}, (_, row) => {
    const v = map[row], patched = Number.isInteger(v) && v < width;
    return `<tr><th scope="row" class="usb-ret-head"><span class="usb-ret-name">${pad(row)} USB ${row + 1}</span><span class="usb-ret-tag${patched ? '' : ' off'}">${patched ? `D${v + 1}` : 'Off'}</span></th>${cols.map(col => {
      const on = patched && v === col;
      return `<td${split(col)}><button type="button" class="x x-feed${on ? ' on' : ''}" data-act="usb-return-cell" data-v="${row},${col}" ${pressed(on)} aria-label="USB ${row + 1} from Dante ${col + 1}${on ? ', connected' : ', off'}">${on ? '●' : ''}</button></td>`;
    }).join('')}</tr>`;
  }).join('') + returnHighRows(S, width, cols, split);
  const device = S.deviceIo ? ` This device receives ${S.deviceIo.danteRx}.` : '';
  const engine = S.usbReturnEngine === false
    ? '<p class="banner warn usb-ret-engine" role="status"><strong>Warning:</strong> This device does not take a USB return map now (it needs the Dante engine with the selector, and Apply). The computer gets Dante 1–16 until it does; the map is kept in the preset.</p>' : '';
  const problem = S.danteRxProblem ? `<p class="banner warn usb-ret-width" role="status"><strong>Warning:</strong> ${esc(S.danteRxProblem)}</p>` : '';
  return `<section class="panel usb-ret-panel" aria-label="To the computer (USB return)">
    <div class="row-head"><div><strong class="title">To the computer (USB return)</strong> <span class="muted">Columns are the Dante receive channels (1–${width}), rows the computer's ${S.returnHigh ? 'thirty-two' : 'sixteen'} USB inputs. Click a crosspoint to patch it, click it again to switch that input off. Changes play at once; no restart.</span></div>
      <div class="toolbar"><label class="inline">Dante receive <select data-f="io.danteRx" aria-label="Dante receive channels of this preset">${options([['16', '16 channels'], ['32', '32 channels']], String(width))}</select></label>
        <button type="button" data-act="usb-return-reset" ${disabledAttr(identity)} title="${identity ? 'USB 1–16 already carry Dante 1–16' : 'USB 1–16 carry Dante 1–16 again'}">Reset to 1–16</button></div></div>
    <p class="muted usb-ret-note">Preset made for ${width} Dante receive channels.${device} Changes apply immediately to the device and persist across audio restarts.${S.returnHigh ? ' USB 17–32 are this device\'s patch, not the preset\'s.' : ''}</p>
    ${engine}${problem}
    <div class="table-scroll dense"><table class="route-grid usb-ret-matrix${width > 16 ? ' wide' : ''}"><thead>${head}</thead><tbody>${body}</tbody></table></div>
  </section>`;
}

/** USB inputs 17-32 (S.returnHigh), as rows under the sixteen; '' on a 16-channel device. */
function returnHighRows(S, width, cols, split) {
  if (!S.returnHigh) return '';
  return S.returnHigh.map((v, n) => {
    const usb = n + 17, patched = Number.isInteger(v) && v < width;
    return `<tr class="usb-ret-high-row"><th scope="row" class="usb-ret-head"><span class="usb-ret-name">${pad(n + 16)} USB ${usb}</span><span class="usb-ret-tag${patched ? '' : ' off'}">${patched ? `D${v + 1}` : 'Off'}</span></th>${cols.map(col => {
      const on = patched && v === col;
      return `<td${split(col)}><button type="button" class="x x-feed${on ? ' on' : ''}" data-act="usb-return-high-cell" data-v="${n},${col}" ${pressed(on)} aria-label="USB ${usb} from Dante ${col + 1}${on ? ', connected' : ', off'}">${on ? '●' : ''}</button></td>`;
    }).join('')}</tr>`;
  }).join('');
}
