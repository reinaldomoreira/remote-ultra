import assert from 'node:assert/strict';
import { test } from 'node:test';
import { received, releasedByClient, texts, usbKeyboard } from './e2e-android-keyboard.mjs';

const wevKey = (code, state, name) => `[14:      wl_keyboard] key: serial: 21; time: 7; key: ${code}; state: ${state} (${state ? 'pressed' : 'released'})
                      sym: ${name.padEnd(12)} (97), utf8: ''
`;

test('received lists the keys pressed and counts those still down', () => {
  const log = wevKey(50, 1, 'Shift_L') + wevKey(38, 1, 'A') + wevKey(38, 0, 'A');
  assert.deepEqual(received(log), { pressed: 'Shift_L A', down: 1 });
  // The name changes when Shift goes up first
  assert.deepEqual(received(log + wevKey(50, 0, 'Shift_L') + wevKey(38, 1, 'a') + wevKey(38, 0, 'A')), { pressed: 'Shift_L A a', down: 0 });
});

test('texts finds what came as text', () => {
  assert.deepEqual(texts('x: --begin unicode packet--\ntext [é]\n--end unicode packet--\n--begin unicode packet--\ntext [😀]\n'), ['é', '😀']);
});

test('releasedByClient needs a release after the press', () => {
  const packet = (action, code) => `--begin keyboard packet--\nkeyAction [${action}]\nkeyCode [${code}]\nmodifiers [00]\n`;
  assert.equal(releasedByClient(packet('03000000', '80A0') + packet('04000000', '80A0') + packet('03000000', '8041'), '80a0'), true);
  assert.equal(releasedByClient(packet('03000000', '80A0'), '80a0'), false);
  assert.equal(releasedByClient('', '80a0'), false);
});

test('usbKeyboard releases every key it presses', () => {
  const reports = usbKeyboard([[1, 6]]).split('\n').map((line) => JSON.parse(line)).filter(({ command }) => command === 'report');
  assert.deepEqual(reports.map(({ report }) => report.slice(0, 3)), [[1, 0, 0], [1, 0, 6], [1, 0, 0], [0, 0, 0]]);
});
