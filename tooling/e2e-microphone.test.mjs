import assert from 'node:assert/strict';
import { test } from 'node:test';
import { toneProblems, toneReport } from './e2e-microphone.mjs';

const tone = (hz, seconds = 1) => Int16Array.from({ length: 48000 * seconds }, (_, i) => 16384 * Math.sin((2 * Math.PI * hz * i) / 48000 + 1));

test('toneReport measures a clean tone', () => {
  const report = toneReport(tone(400));
  assert.ok(Math.abs(report.amplitude - 0.5) < 0.01);
  assert.ok(report.share > 0.99);
  assert.equal(report.missingPercent, 0);
  assert.deepEqual(toneProblems(report), []);
});

test('toneProblems rejects silence', () => {
  assert.equal(toneProblems(toneReport(new Int16Array(48000))).length, 1);
});

test('toneProblems rejects an empty recording', () => {
  assert.equal(toneProblems(toneReport(new Int16Array(0))).length, 1);
});

test('toneProblems rejects another tone', () => {
  assert.equal(toneProblems(toneReport(tone(440))).length, 1);
});

test('toneProblems rejects an interrupted tone', () => {
  const samples = tone(400).fill(0, 9600, 14400); // 100 ms
  assert.equal(toneReport(samples).missingPercent, 10);
  assert.equal(toneProblems(toneReport(samples)).length, 1);
});
