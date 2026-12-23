import assert from 'node:assert/strict';
import { test } from 'node:test';
import { lockProblems, modeProblems, near } from './e2e-virtual-macos.mjs';

const display = { points: '1600x900', pixels: '1600x900', hz: 60, mirrored: false };
const asked = { size: '1600x900', fps: 60 };

test('a color changed a little by the encoder is still that color', () => {
  assert.equal(near([25, 200, 70], '20c040'), true);
});

test('another color, or none, is not', () => {
  assert.equal(near([192, 32, 32], '20c040'), false);
  assert.equal(near(null, '20c040'), false);
});

test('a monitor as the client asked for has no problems', () => {
  assert.deepEqual(modeProblems(display, asked), []);
});

test('a HiDPI mode is reported', () => {
  assert.match(modeProblems({ ...display, points: '800x450' }, asked)[0], /800x450 points in 1600x900 pixels/);
});

test('another refresh rate is reported', () => {
  assert.match(modeProblems(display, { ...asked, fps: 120 })[0], /asked for 120 Hz, got 60/);
});

test('a mirror of the real screen is reported', () => {
  assert.equal(modeProblems({ ...display, mirrored: true }, asked).length, 1);
});

const dark = { captured: true, shown: [0, 0, 0], locked: false };
const locked = { captured: false, shown: [18, 18, 19], locked: true };

test('a screen that stays black until the lock screen has no problems', () => {
  assert.deepEqual(lockProblems([dark, { ...dark, captured: false }, locked]), []);
});

test('the desktop before the lock is reported, whatever its color', () => {
  assert.match(lockProblems([dark, { captured: false, shown: [90, 90, 90], locked: false }, locked])[0], /visible in 1 pictures/);
});

test('the desktop under a lock screen that still fades in is reported', () => {
  assert.match(lockProblems([dark, { ...locked, shown: [64, 11, 11] }, locked])[0], /visible in 1 pictures/);
});

test('pictures that end before the screen was turned on prove nothing', () => {
  assert.match(lockProblems([dark])[0], /proves nothing/);
});
