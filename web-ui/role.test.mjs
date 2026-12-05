import test from 'node:test';
import assert from 'node:assert/strict';
import { pageRole, operatorRole, tabsShown, settleTab, SIGNIN_PATH, TABS } from './role.mjs';

const health = role => ({ok: true, access: {role, openMonitor: true}});

test('the role is the device\'s word, operator when it says nothing', () => {
  assert.equal(pageRole(health('monitor')), 'monitor');
  assert.equal(pageRole(health('operator')), 'operator');
  assert.equal(pageRole({ok: true}), 'operator', 'a 1.9.0 service has no access block');
  assert.equal(pageRole({ok: true, access: {role: 'admin'}}), 'operator', 'an unknown word is not a narrower role');
});

test('with no snapshot the last role stands; a page that never connected is the operator\'s', () => {
  assert.equal(pageRole(null), 'operator');
  assert.equal(pageRole(null, 'monitor'), 'monitor');
  assert.equal(pageRole(null, 'operator'), 'operator');
  assert.equal(pageRole(health('operator'), 'monitor'), 'operator', 'signed in since');
});

test('the monitor role has the Control Room alone, offered or not', () => {
  assert.deepEqual(tabsShown('monitor', true), ['control']);
  assert.deepEqual(tabsShown('monitor', false), ['control']);
  for (const tab of TABS) assert.equal(settleTab('monitor', tab), 'control');
  assert.equal(operatorRole('monitor'), false);
});

test('the operator keeps every tab, the Control Room while it is offered, and the tab chosen', () => {
  assert.deepEqual(tabsShown('operator', true), ['status', 'control', 'processor', 'system']);
  assert.deepEqual(tabsShown('operator', false), ['status', 'processor', 'system']);
  for (const tab of TABS) assert.equal(settleTab('operator', tab), tab);
  assert.equal(operatorRole('operator'), true);
  assert.equal(SIGNIN_PATH, '/signin');
});
