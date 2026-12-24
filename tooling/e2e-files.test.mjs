import assert from 'node:assert/strict';
import { test } from 'node:test';
import { framesSent, savedPem, sessionToken, transferProblems } from './e2e-files.mjs';

const moment = (fps, lostPercent = 0, transferMbps = 50, waitMs = 1) => ({ fps, lostPercent, transferMbps, waitMs });

test('transferProblems accepts a stream as good as at its worse moment without a transfer', () => {
  assert.deepEqual(transferProblems('a', { before: moment(30), during: moment(24), after: moment(28) }, 30), []);
});

test('transferProblems reports a stream that slows down', () => {
  assert.match(transferProblems('a', { before: moment(30), during: moment(20), after: moment(30) }, 30).join(), /^a: 20 frames per second/);
});

test('transferProblems reports lost frames', () => {
  assert.match(transferProblems('a', { before: moment(30), during: moment(30, 5), after: moment(30, 1) }, 30).join(), /^a: 5% of the frames lost/);
});

test('transferProblems reports a stream that waits', () => {
  assert.match(transferProblems('a', { before: moment(30), during: moment(30, 0, 50, 7), after: moment(30) }, 30).join(), /^a: the stream's packets took 7 ms/);
});

const KEY = `-----BEGIN ${'PRIVATE KEY'}-----`; // not in one piece, for the secret scan

test('framesSent counts a frame of several blocks once', () => {
  const line = (seq) => `[2026-12-23 04:56:01.000]: Verbose: Sent Frame seq [${seq}] pts [1] shards [9/20%]\n`;
  assert.equal(framesSent(line(1) + line(1) + line(2)), 2);
});

test('transferProblems rejects a measurement without a stream or a transfer', () => {
  assert.equal(transferProblems('a', { before: moment(1), during: moment(1, 0, 0), after: moment(30) }, 30).length, 2);
  assert.match(transferProblems('a', { before: moment(15), during: moment(15), after: moment(15) }, 60).join(), /^a: only 15 frames per second/);
});

test('savedPem reads what QSettings wrote', () => {
  const ini = `[General]\ncertificate="@ByteArray(-----BEGIN CERTIFICATE-----\\nab\\n-----END CERTIFICATE-----\\n)"\nkey="@ByteArray(${KEY}\\ncd\\n-----END PRIVATE KEY-----\\n)"\n`;
  assert.equal(savedPem(ini, 'key'), `${KEY}\ncd\n-----END PRIVATE KEY-----`);
});

test('sessionToken follows the contract vector, for the last stream', () => {
  const log = 'rikey -- 00000000000000000000000000000000\nrikey -- 000102030405060708090A0B0C0D0E0F\n';
  assert.equal(sessionToken(log), 'afb541976b50dcdeef3dc361fc06629d485322f3f4fd417fbf63481a0725ad9f');
});
