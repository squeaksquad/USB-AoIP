// Real-time CPU budget model & guard for USB-AoIP DSP artifacts (Phase B).
//
// Enforces a 150 us mean per-1ms-block ceiling (~450 us worst-case max at
// 96 kHz) in both the compiler (browser + CLI) and `usb16x16-apply` (Python).
//
// Important safety invariant: every configured input strip is budgeted at its
// full worst-case active cost (Gate + 4-band EQ + Comp), even if currently
// bypassed or with individual stages disabled. Because bypass and stage enables
// are live-editable without a restart, a preset accepted at install time can
// never be pushed over the RT ceiling by a live toggle.

export const CPU_BUDGET_CEILING_US = 150.0;

// Calibrated constants (mean microseconds per 1 ms block at 48 kHz on Pi 5
// Cortex-A76). Pipeline & SourceMix constants come from the Phase A Pi 5
// measurements; Strip constants are calibrated directly from
// `usb16x16-strip-verify --bench-strips` on Pi 5 Cortex-A76 (2026-12-10:
// full_rms 1x2=3.22 us, 1x16=15.28 us, 4x16@96k=115.90 us; ~8% safety margin).
// Keep identical to `CPU_MODEL` in web-control/usb16x16-apply and
// `STRIP_BUDGET_MODEL` in web-ui/strip.mjs.
export const CPU_MODEL = Object.freeze({
  calibrated: true,
  ceilingUs: CPU_BUDGET_CEILING_US,
  baseUs48k: 3.5,
  biquadUs48k: 0.036,
  sourceRowUs48k: 0.055,
  stripFixedUs48k: 1.55,
  stripChUs48k: 0.92,
  printChExtraUs48k: 0.12,
});

/**
 * Estimate mean CPU time per 1 ms block (us) from raw pipeline counts.
 * `strips` is an array of `{ sourceId?, tap: 'monitor'|'print', width, bypass? }`.
 */
export function estimateCpuBudget({rate = 48000, biquads = 0, sourceMixRows = 0, strips = []} = {}) {
  const rateScale = rate / 48000;
  const baseUs = CPU_MODEL.baseUs48k * rateScale;
  const biquadsUs = biquads * CPU_MODEL.biquadUs48k * rateScale;
  const sourceMixUs = sourceMixRows * CPU_MODEL.sourceRowUs48k * rateScale;

  let stripsUs = 0;
  let activeStripsUs = 0;
  const perStrip = strips.map(s => {
    const chCost = CPU_MODEL.stripChUs48k + (s.tap === 'print' ? CPU_MODEL.printChExtraUs48k : 0);
    const worstUs = (CPU_MODEL.stripFixedUs48k + s.width * chCost) * rateScale;
    const activeUs = s.bypass ? 0 : worstUs;
    stripsUs += worstUs;
    activeStripsUs += activeUs;
    return {
      sourceId: s.sourceId ?? s.id ?? '',
      tap: s.tap,
      width: s.width,
      bypass: Boolean(s.bypass),
      worstUs: round2(worstUs),
      activeUs: round2(activeUs),
    };
  });

  const totalUs = baseUs + biquadsUs + sourceMixUs + stripsUs;
  const activeUs = baseUs + biquadsUs + sourceMixUs + activeStripsUs;
  const ceilingUs = CPU_MODEL.ceilingUs;
  return {
    rate,
    ceilingUs,
    totalUs: round2(totalUs),
    activeUs: round2(activeUs),
    pct: round2((totalUs / ceilingUs) * 100),
    overBudget: totalUs > ceilingUs,
    calibrated: CPU_MODEL.calibrated,
    breakdown: {
      baseUs: round2(baseUs),
      biquadsUs: round2(biquadsUs),
      sourceMixUs: round2(sourceMixUs),
      stripsUs: round2(stripsUs),
    },
    strips: perStrip,
  };
}

/** Count total biquad sections (branch + output) in a compiled CamillaDSP config. */
export function countCompiledBiquads(config) {
  const ORDER_SECTIONS = {2: 2, 4: 4, 8: 8};
  let total = 0;
  for (const step of config.pipeline) {
    if (step.type !== 'Filter') continue;
    let stepSections = 0;
    for (const name of step.names) {
      const f = config.filters[name];
      if (!f) continue;
      if (f.type === 'Biquad') stepSections += 1;
      else if (f.type === 'BiquadCombo') stepSections += ORDER_SECTIONS[f.parameters.order] ?? 0;
    }
    total += stepSections * step.channels.length;
  }
  return total;
}

/** Count worst-case source mix rows across all offered (set, source) pairs. */
export function countSourceMixRows(monitor) {
  if (!monitor || monitor.version !== 2 || !monitor.sources || !monitor.offers) return 0;
  let total = 0;
  for (const [, srcIndex] of monitor.offers) {
    total += monitor.sources[srcIndex]?.rows?.length ?? 0;
  }
  return total;
}

/** Estimate CPU budget directly from a `compile()` result (before or after return). */
export function estimatePresetBudget({config, monitor, strips = []}) {
  return estimateCpuBudget({
    rate: config.devices.samplerate,
    biquads: countCompiledBiquads(config),
    sourceMixRows: countSourceMixRows(monitor),
    strips,
  });
}

/** Throw a clear error if `budget.overBudget` is true. */
export function assertWithinBudget(budget) {
  if (!budget.overBudget) return budget;
  throw new Error(
    `Estimated DSP load ${budget.totalUs.toFixed(1)} us/ms at ${budget.rate} Hz exceeds ` +
    `the ${budget.ceilingUs.toFixed(0)} us real-time budget (${budget.pct.toFixed(0)}%). ` +
    'Remove or narrow input strips, or reduce the sample rate.',
  );
}

function round2(n) {
  return Math.round(n * 100) / 100;
}
