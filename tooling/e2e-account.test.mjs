import assert from 'node:assert/strict';
import { test } from 'node:test';
import { sentLastSecond } from './e2e-account.mjs';

const frame = (second, seq) => `[2026-12-23 12:00:${second}]: Verbose: Sent Frame seq [${seq}] pts [1] shards [4/20%]`;

test('the frames of the last second, each once, count back from the last one', () => {
  const log = [frame('01.000', 1), frame('02.500', 2), frame('03.000', 3), frame('03.000', 3), frame('03.400', 4)].join('\n');
  assert.equal(sentLastSecond(log), 3);
});
