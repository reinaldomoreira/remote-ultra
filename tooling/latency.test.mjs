import assert from 'node:assert/strict';
import { test } from 'node:test';
import { analyse, comparePairs, percentile, repeatable, sentFrames, TUNNEL_LIMITS } from './latency.mjs';

const EPOCH = 1_000_000_000;
const STATS = { hostMs: 3, decodeMs: 1 };
const KBPS = 1000;

// 10 s at 10 fps. Capture to decoded 5 ms, queue 1 ms, render 2 ms; 10 shards of 1392 + 16 bytes are about 1.1 Mbps.
function streamed({ frames = 100, decodedAfterUs = 5000, line = () => '', drop = () => false } = {}) {
  let host = `Debug: Video epoch [${EPOCH}]\nDebug: payload :: a=x-nv-video[0].packetSize:1392 \n`;
  let csv = '';
  for (let i = 0; i < frames; i++) {
    const pts = i * 9000;
    host += `Verbose: Sent Frame seq [${i + 1}] pts [${pts}] shards [10/20%]${line(i)}\n`;
    const decoded = EPOCH + i * 100_000 + decodedAfterUs;
    if (!drop(i)) csv += `${pts},${decoded},${decoded + 1000},${decoded + 3000}\n`;
  }
  return [host, csv];
}

test('percentile takes the nearest rank', () => {
  const values = Array.from({ length: 100 }, (_, i) => 100 - i);
  assert.deepEqual([50, 95, 99].map((p) => percentile(values, p)), [50, 95, 99]);
});

test('sentFrames converts pts to the time of capture', () => {
  assert.equal(sentFrames(`Video epoch [${EPOCH}]\nSent Frame seq [1] pts [90000] shards [4/20%]`)[0].captured, EPOCH + 1_000_000);
});

test('sentFrames places an image captured before the epoch before it', () => {
  assert.equal(sentFrames(`Video epoch [${EPOCH}]\nSent Frame seq [1] pts [${2 ** 32 - 9}] shards [4/20%]`)[0].captured, EPOCH - 100);
});

test('sentFrames joins the blocks of one frame and keeps what the first says', () => {
  const [frame, ...others] = sentFrames(`Video epoch [${EPOCH}]
Sent Frame seq [1] pts [9] shards [200/20%] Dupe Key
Sent Frame seq [1] pts [9] shards [50/20%] Key`);
  assert.deepEqual([others.length, frame.shards, frame.dupe], [0, 250, true]);
});

test('analyse reports the delays between capture and presentation', () => {
  const report = analyse(...streamed(), STATS, KBPS);
  assert.deepEqual(report.present, { p50: 8, p95: 8, p99: 8 });
  assert.deepEqual(report.decoded, { p50: 5, p95: 5, p99: 5 });
  assert.deepEqual([report.queueMs, report.renderMs, report.gapMs], [1, 2, 1]);
});

test('analyse leaves out the first 5 seconds', () => {
  assert.equal(analyse(...streamed(), STATS, KBPS).frames, 50);
});

test('analyse leaves out repeated frames', () => {
  assert.equal(analyse(...streamed({ line: (i) => (i % 2 ? ' Dupe' : '') }), STATS, KBPS).frames, 25);
});

test('analyse counts the images that were never presented', () => {
  assert.equal(analyse(...streamed({ drop: (i) => i === 60 }), STATS, KBPS).unpresentedPercent.toFixed(3), '2.000');
});

test('analyse does not count what the end of the stream cut off as unpresented', () => {
  assert.equal(analyse(...streamed({ drop: (i) => i > 95 }), STATS, KBPS).unpresentedPercent, 0);
});

test('analyse rejects a frame decoded before its capture', () => {
  assert.throws(() => analyse(...streamed({ decodedAfterUs: -100 }), STATS, KBPS), /clocks disagree/);
});

test('analyse rejects a delay that neither side explains', () => {
  assert.throws(() => analyse(...streamed({ decodedAfterUs: 20_000 }), STATS, KBPS), /unexplained/);
});

test('analyse rejects statistics it could not read', () => {
  assert.throws(() => analyse(...streamed(), { ...STATS, hostMs: NaN }, KBPS), /unexplained/);
});

test('analyse rejects a stream far below its bitrate', () => {
  assert.throws(() => analyse(...streamed(), STATS, 2 * KBPS), /Mbps/);
});

test('analyse rejects a host log without the clock origin', () => {
  const [host, csv] = streamed();
  assert.throws(() => analyse(host.replace(/Video epoch.*/, ''), csv, STATS, KBPS));
});

test('analyse rejects a trace of another stream', () => {
  assert.throws(() => analyse(streamed()[0], '1,2,3,4\n', STATS, KBPS), /both/);
});

test('repeatable accepts runs within half a millisecond', () => {
  assert.equal(repeatable([2, 2.1, 2.2, 2.3, 2.5]), true);
});

test('repeatable accepts slow runs within a tenth', () => {
  assert.equal(repeatable([20, 20.5, 21, 21.5, 22]), true);
});

test('repeatable rejects runs further apart', () => {
  assert.equal(repeatable([2, 2.1, 2.2, 2.3, 2.6]), false);
});

const OFF = { p50Ms: 8, p95Ms: 10, hostCpuPercent: 20, clientCpuPercent: 10, unpresentedPercent: 0 };
// Pairs whose p50 rises by `added`, give or take `spread`
const pairs = (added, spread, count = 8) => Array.from({ length: count }, (_, i) => (
  { off: OFF, on: { ...OFF, p50Ms: OFF.p50Ms + added + (i % 2 ? spread : -spread) } }
));

test('comparePairs bounds the mean of the paired differences', () => {
  const [p50] = comparePairs(pairs(0.1, 0.05)).costs;
  // t(7) * s / sqrt(8), with s = 0.05 * sqrt(8 / 7)
  assert.equal(p50.added.toFixed(4), '0.1000');
  assert.equal(p50.upper.toFixed(4), '0.1358');
});

test('comparePairs passes a cost surely below the limits', () => {
  assert.equal(comparePairs(pairs(0.1, 0.05)).verdict, 'pass');
});

test('comparePairs fails a cost surely above a limit', () => {
  assert.equal(comparePairs(pairs(0.4, 0.05)).verdict, 'fail');
});

test('comparePairs judges the tunnel by its own limits', () => {
  assert.deepEqual([0.4, 1.4].map((added) => comparePairs(pairs(added, 0.05), TUNNEL_LIMITS).verdict), ['pass', 'fail']);
});

test('comparePairs does not decide on noisy runs', () => {
  assert.equal(comparePairs(pairs(0.1, 0.5)).verdict, 'inconclusive');
});

test('comparePairs decides with 16 pairs what 8 leave open', () => {
  assert.deepEqual([8, 16].map((count) => comparePairs(pairs(0.1, 0.18, count)).verdict), ['inconclusive', 'pass']);
});

test('comparePairs does not pass on a missing number', () => {
  assert.equal(comparePairs(pairs(NaN, 0)).verdict, 'inconclusive');
});
