// The list under "Presets on the device": what the device can run without
// processing, and every preset, whether it is saved for editing, installed to
// run, or both. Pure: the page hands in what the device reported.

/** The rule the web service and the applier use for a preset's name on the device. */
export function presetSlug(name) {
  const slug = String(name || '').toLowerCase().replace(/[^a-z0-9]+/g, '-').replace(/^-+|-+$/g, '').slice(0, 24).replace(/-+$/, '');
  return /^[a-z0-9][a-z0-9-]{0,23}$/.test(slug) ? slug : '';
}

/** A name the preset store accepts: letters, digits, spaces, dots, dashes and underscores. */
export function storeName(name) {
  return String(name ?? '').replace(/[^A-Za-z0-9 ._-]/g, '-').replace(/\s+/g, ' ').trim().slice(0, 64);
}

/** Why a typed preset name cannot be used, or '' when it can. `taken` are the names/slugs in use. */
export function nameProblem(name, taken = [], except = null) {
  const trimmed = String(name ?? '').trim();
  if (!trimmed) return 'Give it a name.';
  if (trimmed.length > 64) return 'Names are at most 64 characters.';
  if (storeName(trimmed) !== trimmed) return 'Use letters, digits, spaces, dots, dashes and underscores.';
  const slug = presetSlug(trimmed);
  if (!slug) return 'The name needs at least one letter or digit.';
  const exceptSlug = except != null ? presetSlug(except) : '';
  if (taken.some(other => other !== except && (!exceptSlug || presetSlug(other) !== exceptSlug) && presetSlug(other) === slug)) {
    return 'Another preset already has this name.';
  }
  return '';
}

/**
 * Why installing a preset under `name` would exceed the device's installed
 * preset cap, or '' when it fits (including when replacing an existing slug).
 */
export function presetCapacityProblem(name, installed = [], cap = 32) {
  const slug = presetSlug(name);
  if (!slug || !Number.isInteger(cap) || cap <= 0) return '';
  if (installed.some(row => row.slug === slug)) return '';
  if (installed.length < cap) return '';
  return `All ${cap} device preset slots are in use. Uninstall an unused preset in System → Presets (its saved settings stay intact), or Save this draft without installing.`;
}

/**
 * Partition installed device presets into those eligible for non-destructive
 * eviction (not running, and backed by a saved copy in `stored`) and those
 * protected from eviction (running or installed-only with no saved copy).
 */
export function evictablePresets({stored = {}, installed = []}) {
  const storedBySlug = new Map();
  for (const name of Object.keys(stored)) {
    const slug = presetSlug(name);
    if (slug && !storedBySlug.has(slug)) storedBySlug.set(slug, name);
  }
  const eligible = [], protectedRows = [];
  for (const row of installed) {
    const storedName = storedBySlug.get(row.slug);
    if (row.live) protectedRows.push({name: storedName || row.slug, slug: row.slug, reason: 'Running now'});
    else if (!storedName) protectedRows.push({name: row.slug, slug: row.slug, reason: 'Installed only (no saved copy)'});
    else eligible.push({name: storedName, slug: row.slug});
  }
  eligible.sort((a, b) => a.name.localeCompare(b.name));
  return {eligible, protectedRows};
}

/**
 * stored     the preset store's {name: document}
 * installed  userPresets(health): [{name, slug, description, live}]
 * profiles   the device's other profiles (no processing of yours): [{name, description, live}]
 * canApply   the device can switch and install
 * cap        maximum installed user presets on the device, or null when not connected
 * Returns {fixed, presets, installedCount, cap}. Each preset row: {name, slug, stored, installed,
 * running, status, canRun, canEdit, canRename, canUninstall, canRemove, note}.
 */
export function presetRows({stored = {}, installed = [], profiles = [], canApply = false, cap = null}) {
  const fixed = profiles.map(row => ({
    name: row.name, title: row.name === 'direct' ? 'Direct' : row.name,
    note: row.name === 'direct' ? 'No processing: audio passes through unchanged' : (row.description || ''),
    running: Boolean(row.live), canRun: canApply && !row.live,
  }));
  const bySlug = new Map();
  for (const name of Object.keys(stored)) {
    const slug = presetSlug(name);
    // Two saved names with one slug cannot both be installed; the first keeps the slug.
    const key = slug && !bySlug.has(slug) ? slug : `:${name}`;
    bySlug.set(key, {name, slug, stored: true, installed: false, running: false});
  }
  for (const row of installed) {
    const found = bySlug.get(row.slug);
    if (found) Object.assign(found, {installed: true, running: Boolean(row.live)});
    else bySlug.set(row.slug, {name: row.slug, slug: row.slug, stored: false, installed: true, running: Boolean(row.live)});
  }
  const presets = [...bySlug.values()].map(row => ({
    ...row,
    status: row.running ? 'running' : row.installed && row.stored ? 'installed' : row.installed ? 'installed-only' : 'saved',
    canRun: canApply && !row.running && (row.installed || (row.stored && Boolean(row.slug))),
    canEdit: row.stored,
    canRename: row.stored && !row.running,
    canUninstall: canApply && row.installed && !row.running && row.stored,
    canRemove: !row.running,
    note: row.running ? 'Running now'
      : row.installed && row.stored ? 'On the device, ready to run'
      : row.installed ? 'On the device. Its settings were not saved with it, so it can run but not be opened here'
      : canApply ? 'Saved. Running it installs it first' : 'Saved',
  })).sort((a, b) => Number(b.running) - Number(a.running) || a.name.localeCompare(b.name));
  return {fixed, presets, installedCount: installed.length, cap};
}
