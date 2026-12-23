import assert from 'node:assert/strict';
import { test } from 'node:test';
import { inflateSync } from 'node:zlib';
import { png, pngSize } from './e2e-android-clipboard.mjs';

test('png has the size and color asked for', () => {
  const image = png(2, 1, [1, 2, 3]);
  assert.deepEqual(pngSize(image), [2, 1]);
  const start = image.indexOf('IDAT') + 4;
  assert.deepEqual([...inflateSync(image.subarray(start, start + image.readUInt32BE(start - 8)))], [0, 1, 2, 3, 1, 2, 3]);
});

test('pngSize is null for anything else', () => {
  assert.equal(pngSize(Buffer.from('nothing is copied')), null);
});
