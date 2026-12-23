import assert from 'node:assert/strict';
import { test } from 'node:test';
import { difference, isBlack, pixels } from './e2e-secure-desktop.mjs';

// 3 x 2 pixels of 24 bits: rows of 9 bytes, padded to 12
function bmp(rows) {
  const file = Buffer.alloc(54 + 24);
  file.writeUInt32LE(54, 10);
  file.writeInt32LE(3, 18);
  file.writeInt32LE(2, 22);
  file.writeUInt16LE(24, 28);
  rows.forEach((row, y) => row.forEach((value, x) => file.fill(value, 54 + y * 12 + x * 3, 57 + y * 12 + x * 3)));
  return file;
}

test('reads the brightness of a picture whose rows are padded', () => {
  assert.deepEqual([...pixels(bmp([[10, 20, 30], [40, 50, 60]]))], [10, 20, 30, 40, 50, 60]);
});

test('counts the pixels that clearly changed', () => {
  assert.equal(difference(Uint8Array.of(0, 100, 200, 50), Uint8Array.of(10, 200, 100, 50)), 0.5);
});

test('tells a black picture from a small window on black', () => {
  const picture = new Uint8Array(100).fill(10);
  assert.equal(isBlack(picture), true);
  assert.equal(isBlack(picture.fill(250, 0, 10)), false);
});

test('refuses to compare pictures of different sizes', () => {
  assert.throws(() => difference(new Uint8Array(4), new Uint8Array(5)), /sizes/);
});
