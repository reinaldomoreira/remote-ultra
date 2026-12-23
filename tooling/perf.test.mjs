import assert from 'node:assert/strict';
import { test } from 'node:test';
import { compare, table } from './perf.mjs';

const STATS = { renderedFps: 30, hostMs: 6, decodeMs: 0.5, queueMs: 0.1, renderMs: 0.4 };
// One round per number: how much slower than stock our host was, in percent
const rounds = (...slower) => slower.map((percent) => ({ stock: STATS, host: { ...STATS, hostMs: 6 * (1 + percent / 100) } }));
const accepted = (...args) => compare(...args).map(({ ok }) => ok);

test('compare accepts a host as fast as stock', () => {
  assert.deepEqual(accepted(rounds(-2, 1, 0, -1, 2, 0, 1, -1), 'host'), [true, true]);
});

test('compare rejects a slowdown beyond the limit', () => {
  assert.deepEqual(accepted(rounds(15, 17, 12, 16, 15, 13, 18, 15), 'host'), [false, true]);
});

test('compare accepts a host with a few disturbed streams', () => {
  assert.deepEqual(accepted(rounds(90, 0, 1, 80, -1, 2, 95, -2), 'host'), [true, true]);
});

test('compare rejects a slowdown when streams of stock were disturbed', () => {
  const disturbed = rounds(15, 15, 15, 15, 15, 15, 15, 15).map(({ stock, host }, i) => ({ stock: i < 3 ? { ...stock, hostMs: 12 } : stock, host }));
  assert.deepEqual(accepted(disturbed, 'host'), [false, true]);
});

test('compare rejects fewer frames per second', () => {
  assert.deepEqual(accepted(Array(8).fill({ stock: STATS, host: { ...STATS, renderedFps: 24 } }), 'host'), [true, false]);
});

test('compare rejects a number that is missing in one stream', () => {
  assert.throws(() => compare(rounds(0, 0, 0, NaN, 0, 0, 0, 0), 'host'), /did not report/);
});

test('compare adds up the stages of the client', () => {
  const [{ stock, ours }] = compare(Array(8).fill({ stock: STATS, client: { ...STATS, queueMs: 0.6 } }), 'client');
  assert.deepEqual([stock, ours], [1, 1.5]);
});

test('table shows each comparison as a row', () => {
  assert.match(table(compare(rounds(20, 20, 20, 20, 20, 20, 20, 20), 'host')), /\| host: capture to sending \(ms\) \| 6\.00 \| 7\.20 \| \+20\.0% \| \+7% \| too slow \|\n/);
});
