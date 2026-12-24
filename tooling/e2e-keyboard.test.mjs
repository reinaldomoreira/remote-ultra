import assert from 'node:assert/strict';
import { test } from 'node:test';
import { events, sentKeys } from './e2e-keyboard.mjs';

test('a chord holds its first keys and releases them in reverse', () => {
  assert.deepEqual(events('ShiftLeft+KeyA KeyB'), [
    ['ShiftLeft', true], ['KeyA', true], ['KeyA', false], ['ShiftLeft', false], ['KeyB', true], ['KeyB', false],
  ]);
});

const packet = (action, code, modifiers) => `[2026-12-23 12:00:00.000]: Debug: --begin keyboard packet--
keyAction [${action}]
keyCode [${code}]
modifiers [${modifiers}]
flags [00]
--end keyboard packet--
`;

test('the keys in the host log: no sides or extended flag in the modifiers', () => {
  const log = packet('00000003', '80A3', '12') + packet('00000003', '8043', '02') + packet('00000004', '8043', '02') + packet('00000004', '80A3', '10');
  assert.equal(sentKeys(log), 'a3/2 43/2 -43/2 -a3/0');
});
