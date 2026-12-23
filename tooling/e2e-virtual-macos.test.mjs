import assert from 'node:assert/strict';
import { test } from 'node:test';
import { modeProblems, near } from './e2e-virtual-macos.mjs';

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
