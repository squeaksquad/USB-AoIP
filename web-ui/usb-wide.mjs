// USB 32 x 32 (2026-12-11): a device whose owner runs --usb-channels 32 says
// so in health, control.usbReturn.usb and control.danteTx.usb = 32, with the
// entries for USB 17-32 beside the 16 the preset holds: control.usbReturn.high
// (which Dante receive channel USB inputs 17-32 record) and
// control.danteTx.direct (which Dante transmit channel USB 17-32 are sent on,
// direct: past the processor, not delay-aligned with the processed outputs).
//
// The preset model stays sixteen wide: USB 17-32 are the device's, not the
// preset's. The page keeps them beside the draft and sends the device one
// 32-entry map (the preset's 16 and these 16), so sending the preset's part
// never silences USB 17-32. On a 16-channel device every function here says
// so (null) and nothing else changes.

export const WIDE_CHANNELS = 32;
const HALF = 16;

const isEntryList = (list, length) => Array.isArray(list) && list.length === length &&
  list.every(v => v === null || (Number.isInteger(v) && v >= 0 && v < 32));

/** USB 17-32's return entries (16, each null or a Dante receive channel) when
 *  the device is 32 wide, or null. */
export function deviceReturnHigh(health) {
  const control = health?.control?.usbReturn;
  return control?.usb === WIDE_CHANNELS && isEntryList(control.high, HALF) ? [...control.high] : null;
}

/** USB 17-32's direct transmit entries (16, each null or a Dante transmit
 *  channel) when the device is 32 wide, or null. */
export function deviceTxDirect(health) {
  const control = health?.control?.danteTx;
  return control?.usb === WIDE_CHANNELS && isEntryList(control.direct, HALF) ? [...control.direct] : null;
}

/** The return map to send: the 16 entries alone, or with `high` the 32. Entries
 *  at or above `rx` (what the device receives) go as off. */
export function composeReturn(map16, high, rx = 32) {
  const clip = v => (v === null || v >= rx ? null : v);
  return high ? [...map16.map(clip), ...high.map(clip)] : map16.map(clip);
}

/** The direct entries that can play beside the processed outputs `out16`: one
 *  on a Dante transmit channel an output already uses is off (the output wins). */
export function effectiveDirect(out16, direct) {
  const used = new Set(out16.filter(v => v !== null));
  return direct.map(v => (v === null || used.has(v) ? null : v));
}

/** The Dante TX map to send: the 16 entries alone, or with `direct` the 32
 *  (each transmit channel once across all 32). Entries at or above `tx` go as off. */
export function composeTx(out16, direct, tx = 32) {
  const clip = v => (v === null || v >= tx ? null : v);
  const outputs = out16.map(clip);
  return direct ? [...outputs, ...effectiveDirect(outputs, direct.map(clip))] : outputs;
}

/** USB input 17+row records Dante receive channel `col` (null: off). A new list. */
export function setReturnHigh(high, row, col) {
  if (!Number.isInteger(row) || row < 0 || row >= HALF) throw new Error(`USB ${row + 17}: there is no such input`);
  if (col !== null && (!Number.isInteger(col) || col < 0 || col >= 32)) throw new Error(`USB ${row + 17}: expected off or Dante 1–32`);
  const next = [...high];
  next[row] = col;
  return next;
}

/** USB 17+row goes direct on Dante transmit channel `col` (null: off). A
 *  channel a processed output uses is refused; one another direct source uses
 *  is taken from it (that source is off). A new list. */
export function setTxDirect(direct, out16, row, col) {
  if (!Number.isInteger(row) || row < 0 || row >= HALF) throw new Error(`USB ${row + 17}: there is no such channel`);
  if (col !== null && (!Number.isInteger(col) || col < 0 || col >= 32)) throw new Error(`USB ${row + 17}: expected off or Dante 1–32`);
  if (col !== null) {
    const output = out16.indexOf(col);
    if (output >= 0) throw new Error(`Dante ${col + 1} is used by output ${output + 1}; move that output first`);
  }
  return direct.map((v, i) => (i === row ? col : col !== null && v === col ? null : v));
}
