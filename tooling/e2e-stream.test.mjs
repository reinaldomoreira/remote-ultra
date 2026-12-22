import assert from 'node:assert/strict';
import { test } from 'node:test';
import { problems, videoStats } from './e2e-stream.mjs';

const LOG = `00:00:15 - SDL Info (0):
Global video stats
------------------
Incoming frame rate from network: 60.42 FPS
Decoding frame rate: 60.42 FPS
Rendering frame rate: 59.09 FPS
Host processing latency min/max/average: 1.0/9.9/3.3 ms
Frames dropped by your network connection: 0.50%
Frames dropped due to network jitter: 0.10%
Average network latency: 1 ms (variance: 0 ms)
Average decoding time: 1.84 ms
`;
const GOOD = { decodedFps: 60.42, renderedFps: 59.09, networkDropPercent: 0.5, hostMs: 3.3, decodeMs: 1.84 };

test('videoStats reads the numbers of the final block', () => {
  assert.deepEqual(videoStats(LOG), GOOD);
});

test('videoStats returns null for a stream that never showed a frame', () => {
  assert.equal(videoStats('V-sync disabled'), null);
});

test('problems accepts a healthy stream', () => {
  assert.deepEqual(problems(GOOD), []);
});

test('problems rejects a client without statistics', () => {
  assert.equal(problems(null).length, 1);
});

test('problems rejects a stalled stream', () => {
  assert.equal(problems({ ...GOOD, decodedFps: 1, renderedFps: 0 }).length, 2);
});

test('problems rejects a stream that loses frames', () => {
  assert.equal(problems({ ...GOOD, networkDropPercent: 12 }).length, 1);
});

test('problems rejects statistics it could not read', () => {
  assert.equal(problems({ ...GOOD, networkDropPercent: null, decodedFps: null }).length > 0, true);
});
