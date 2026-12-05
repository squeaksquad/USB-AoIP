// Who the page is for (docs/web/ACCESS.md, "Open monitor access"). The
// operator, signed in, gets every tab. Anyone else, let in without a login
// by the device's --open-monitor, gets the Control Room and nothing else,
// and the page must not ask the device for anything that role may not read:
// a 401 on a fetch makes the browser ask for a password. The device says
// which in health's `access.role`.

/** Where an operator signs in: always behind a login, it answers with the page. */
export const SIGNIN_PATH = '/signin';
export const TABS = ['status', 'control', 'processor', 'system'];

/**
 * 'monitor' or 'operator' from a health snapshot. With no snapshot (the
 * device lost, or not yet answered) the role seen last stands, so a page let
 * in for the Control Room does not turn into the whole page while it waits;
 * a page that never connected is the operator's (the standalone page).
 */
export function pageRole(health, previous = 'operator') {
  if (!health) return previous === 'monitor' ? 'monitor' : 'operator';
  return health.access?.role === 'monitor' ? 'monitor' : 'operator';
}

/** Whether this role may read the operator's routes (presets, Apply, logs) and send any request but a knob move. */
export const operatorRole = role => role !== 'monitor';

/**
 * The tab buttons drawn: every tab for the operator (the Control Room only
 * while the device offers it), the Control Room alone for the monitor role
 * (which says so when the monitor is not available).
 */
export function tabsShown(role, offered) {
  if (!operatorRole(role)) return ['control'];
  return TABS.filter(tab => tab !== 'control' || offered);
}

/** The tab to show: the monitor role has only the Control Room; the operator's choice is left alone. */
export const settleTab = (role, wanted) => operatorRole(role) ? wanted : 'control';
