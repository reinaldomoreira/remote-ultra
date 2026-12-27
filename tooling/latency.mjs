// Measures the time from screen capture to presentation, per frame, with our host and client streaming on one machine.
//   node tooling/latency.mjs [--codec HEVC] [--resolution 2560x1440] [--fps 120] [--bitrate 150000] [--seconds 45] [--repeat 5]
//   node tooling/latency.mjs --compare-encryption [--noise-floor] [the same options, except --repeat]
//   node tooling/latency.mjs --compare-tunnel [--noise-floor] [the same]
// --compare-tunnel: what the tunnel of tunnel/ adds to a direct stream, both encrypted and both with packets of 1024 bytes.
// Windows only. Shows a flickering noise window and loads the GPU: not on a machine in use. Needs an unlocked session
// with the display on. "Presented" is when Present() returns: GPU completion, compositor and scanout come after it.
import { execFile, spawn } from 'node:child_process';
import { existsSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { parseArgs, promisify } from 'node:util';
import { CLIENT, HOST, stream } from './e2e-stream.mjs';

const WARMUP_SECONDS = 5;
const RTP_HEADER_BYTES = 16; // the host's MAX_RTP_HEADER_SIZE

// The value below which `p` percent of the values lie (nearest rank).
export function percentile(values, p) {
  const sorted = [...values].sort((a, b) => a - b);
  return sorted[Math.max(0, Math.ceil((p / 100) * sorted.length) - 1)];
}

const mean = (values) => values.reduce((sum, value) => sum + value, 0) / values.length;

// The frames the host sent, from its verbose log, with capture times in steady_clock microseconds.
export function sentFrames(log) {
  const epoch = Number(/Video epoch \[(\d+)\]/.exec(log)?.[1] ?? NaN);
  const frames = new Map();
  for (const [, seq, pts, shards, rest] of log.matchAll(/Sent Frame seq \[(\d+)\] pts \[(\d+)\] shards \[(\d+)\/\d+%\](.*)/g)) {
    const known = frames.get(seq);
    // A frame of several FEC blocks logs one line each, and only the first one tells that it is repeated
    if (known) known.shards += Number(shards);
    // Signed: the first image can be older than the epoch
    else frames.set(seq, { pts: Number(pts), captured: epoch + ((Number(pts) | 0) * 100) / 9, shards: Number(shards), dupe: / Dupe\b/.test(rest) });
  }
  return [...frames.values()];
}

// The client's trace (moonlight-qt/app/remote_ultra/latencytrace.h), by pts.
export function presentedFrames(csv) {
  return new Map(csv.split('\n').filter(Boolean).map((line) => {
    const [pts, decoded, render, present] = line.split(',').map(Number);
    return [pts, { decoded, render, present }];
  }));
}

// Joins both sides. `stats`: what stream() returned. Throws when the numbers can't be trusted.
export function analyse(hostLog, csv, stats, bitrateKbps) {
  const sent = sentFrames(hostLog);
  const presented = presentedFrames(csv);
  const shown = sent.filter((frame) => presented.has(frame.pts));
  if (!shown.length) throw new Error('no frame appears in both the host log and the client trace');
  const from = shown[0].captured + WARMUP_SECONDS * 1e6;
  const to = shown.at(-1).captured; // what the host sent later was cut off by the end of the stream
  const inWindow = sent.filter(({ captured }) => captured >= from && captured <= to);
  const images = inWindow.filter(({ dupe }) => !dupe);
  const frames = images.filter(({ pts }) => presented.has(pts)).map((frame) => ({ ...frame, ...presented.get(frame.pts) }));
  if (!frames.length) throw new Error('no new screen image was presented after the warm-up');

  const ms = (start, end) => frames.map((frame) => (frame[end] - frame[start]) / 1000);
  const summary = (values) => ({ p50: percentile(values, 50), p95: percentile(values, 95), p99: percentile(values, 99) });
  const packetBytes = Number(/x-nv-video\[0\]\.packetSize:(\d+)/.exec(hostLog)?.[1] ?? NaN) + RTP_HEADER_BYTES;
  const toDecoded = ms('captured', 'decoded');
  const report = {
    frames: frames.length,
    present: summary(ms('captured', 'present')),
    decoded: summary(toDecoded),
    queueMs: mean(ms('decoded', 'render')),
    renderMs: mean(ms('render', 'present')),
    unpresentedPercent: (1 - frames.length / images.length) * 100,
    // FEC included, as in the bitrate the client asks for
    mbps: (inWindow.reduce((sum, { shards }) => sum + shards, 0) * packetBytes * 8) / (to - from),
    // What the averages of both sides don't explain: sending, network and reassembly, or clocks that disagree
    gapMs: percentile(toDecoded, 50) - stats.hostMs - stats.decodeMs,
  };

  // Negated, so that a missing number fails too
  const found = [];
  if (!(percentile(toDecoded, 0) >= 0)) found.push('a frame was decoded before its capture: the clocks disagree');
  if (!(report.gapMs >= -0.5 && report.gapMs <= 10)) found.push(`${report.gapMs.toFixed(2)} ms between capture and decoding are unexplained`);
  if (!(report.mbps >= 0.7 * (bitrateKbps / 1000))) found.push(`the stream reached only ${report.mbps.toFixed(1)} Mbps`);
  if (found.length) throw new Error(found.join('; '));
  return report;
}

// Whether identical runs agree: their p50 within 0.5 ms or 10%, whichever is larger.
export function repeatable(p50s) {
  return Math.max(...p50s) - Math.min(...p50s) <= Math.max(0.5, 0.1 * percentile(p50s, 50));
}

// What encryption may add at 150 Mbps and still be on by default.
const LIMITS = { p50Ms: 0.2, p95Ms: 0.5, hostCpuPercent: 2, clientCpuPercent: 2, unpresentedPercent: 0.05 };
// What the tunnel may add, where there is no direct connection. Raising it needs the owner's approval.
export const TUNNEL_LIMITS = { p50Ms: 1, p95Ms: 2, unpresentedPercent: 0.1 };
const TUNNEL_PACKET_BYTES = 1024; // what a client uses through a tunnel
const LIMITS_KBPS = 150_000;
const STUDENT_T_95 = { 8: 1.895, 16: 1.753 }; // one-sided, by number of pairs

// The added cost over `pairs` of runs [{ off, on }], with one-sided 95% bounds. The run is the unit: the frames
// within one are correlated.
export function comparePairs(pairs, limits = LIMITS) {
  const costs = Object.entries(limits).map(([name, limit]) => {
    const added = pairs.map(({ off, on }) => on[name] - off[name]);
    const average = mean(added);
    const deviation = Math.sqrt(added.reduce((sum, value) => sum + (value - average) ** 2, 0) / (added.length - 1));
    const margin = (STUDENT_T_95[pairs.length] * deviation) / Math.sqrt(pairs.length);
    return { name, added: average, lower: average - margin, upper: average + margin, limit };
  });
  let verdict = 'inconclusive';
  if (costs.every(({ upper, limit }) => upper <= limit)) verdict = 'pass';
  else if (costs.some(({ lower, limit }) => lower > limit)) verdict = 'fail';
  return { costs, verdict };
}

const tooling = dirname(fileURLToPath(import.meta.url));
const powershell = (script, ...args) => ['powershell', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', join(tooling, script), ...args.map(String)]];

// One stream. `dir` keeps the logs of the last one.
async function measure({ motion, ...opt }, dir, { encryptionMode, ...more } = {}) {
  const trace = join(dir, 'client.csv');
  rmSync(trace, { force: true }); // the client appends
  let cpu;
  const { hostLog, ...stats } = await stream({
    ...opt,
    ...more,
    clientEnv: { REMOTE_ULTRA_LATENCY_TRACE: trace },
    hostSettings: encryptionMode === undefined ? {} : { lan_encryption_mode: encryptionMode },
    onStreaming: async ({ hostPid, launcherPid }) => {
      const { stdout } = await promisify(execFile)(...powershell('cpu-use.ps1', hostPid, launcherPid, WARMUP_SECONDS, opt.seconds - WARMUP_SECONDS));
      cpu = JSON.parse(stdout);
    },
  });
  writeFileSync(join(dir, 'host.log'), hostLog);
  if (!motion.pid || motion.exitCode !== null) throw new Error('the noise window did not stay open');
  if (!existsSync(trace)) throw new Error('the client wrote no latency trace: is it our build?');
  if (encryptionMode !== undefined && stats.encrypted !== (encryptionMode === 1)) {
    throw new Error(`lan_encryption_mode ${encryptionMode}, but encrypted is ${stats.encrypted}`);
  }
  const report = { ...analyse(hostLog, readFileSync(trace, 'utf8'), stats, opt.bitrateKbps), ...cpu, encrypted: stats.encrypted, shownFps: stats.renderedFps, lostPercent: stats.networkDropPercent };
  console.log(report);
  return report;
}

async function repeat(opt, dir, times) {
  const p50s = [];
  for (let run = 1; run <= times; run++) {
    console.log(`run ${run}/${times}`);
    p50s.push((await measure(opt, dir)).present.p50);
  }
  console.log('capture to present, p50 of each run (ms):', p50s.map((value) => value.toFixed(2)).join(' '));
  if (!repeatable(p50s)) throw new Error('the runs do not agree');
}

// What can be compared: how each side streams, as options of measure(), and what the second may add
const encryption = { limits: LIMITS, off: { encryptionMode: 0 }, on: { encryptionMode: 1 } };
const direct = { encryptionMode: 1, packetSize: TUNNEL_PACKET_BYTES };
const tunnel = { limits: TUNNEL_LIMITS, off: direct, on: { ...direct, tunnel: 'direct' } };

async function compare(sides, opt, dir, noiseFloor) {
  const judged = opt.bitrateKbps === LIMITS_KBPS;
  const pairs = [];
  let result;
  for (const target of [8, 16]) {
    while (pairs.length < target) {
      const pair = {};
      // ABBA, so that a drift of the machine weighs on both sides alike
      for (const side of pairs.length % 2 ? ['on', 'off'] : ['off', 'on']) {
        const how = noiseFloor ? sides.off : sides[side];
        console.log(`pair ${pairs.length + 1}/${target}`, how);
        const { present, ...run } = await measure(opt, dir, how);
        pair[side] = { ...run, p50Ms: present.p50, p95Ms: present.p95 };
      }
      pairs.push(pair);
    }
    result = comparePairs(pairs, sides.limits);
    console.table(result.costs);
    if (!judged || result.verdict !== 'inconclusive') break;
  }
  if (!judged) console.log(`no verdict: the limits are for ${LIMITS_KBPS} Kbps`);
  else if (result.verdict !== 'pass') throw new Error(`the added cost against the limits: ${result.verdict}`);
}

async function main() {
  const { values } = parseArgs({
    options: {
      codec: { type: 'string', default: 'HEVC' },
      resolution: { type: 'string', default: '2560x1440' },
      fps: { type: 'string', default: '120' },
      bitrate: { type: 'string', default: String(LIMITS_KBPS) },
      seconds: { type: 'string', default: '45' },
      repeat: { type: 'string', default: '5' },
      'compare-encryption': { type: 'boolean', default: false },
      'compare-tunnel': { type: 'boolean', default: false },
      'noise-floor': { type: 'boolean', default: false }, // both sides as the first: what the comparison can't tell apart
      host: { type: 'string', default: HOST },
      client: { type: 'string', default: CLIENT },
    },
  });
  for (const name of ['fps', 'bitrate', 'seconds', 'repeat']) {
    if (!/^[1-9]\d*$/.test(values[name])) throw new Error(`--${name} must be a positive whole number`);
  }
  if (values['compare-encryption'] && values['compare-tunnel']) throw new Error('one comparison at a time');
  const sides = values['compare-encryption'] ? encryption : values['compare-tunnel'] ? tunnel : undefined;
  if (values['noise-floor'] && !sides) throw new Error('--noise-floor needs --compare-encryption or --compare-tunnel');
  const { codec, resolution, host, client } = values;
  const opt = { codec, resolution, host, client, fps: Number(values.fps), bitrateKbps: Number(values.bitrate), seconds: Number(values.seconds) };
  if (opt.seconds <= WARMUP_SECONDS) throw new Error(`--seconds must be more than the ${WARMUP_SECONDS} of warm-up`);

  const dir = mkdtempSync(join(tmpdir(), 'remote-ultra-latency-'));
  // An idle desktop repeats frames without a capture time, and the bitrate follows the content
  const motion = spawn(...powershell('motion.ps1', process.pid), { stdio: ['ignore', 'ignore', 'inherit'] });
  motion.on('error', () => {}); // measure() notices that it doesn't run
  opt.motion = motion;
  try {
    if (sides) await compare(sides, opt, dir, values['noise-floor']);
    else await repeat(opt, dir, Number(values.repeat));
  } catch (error) {
    console.error(`logs of the last complete stream, if any: ${dir}`);
    throw error;
  } finally {
    motion.kill();
  }
  rmSync(dir, { recursive: true, force: true, maxRetries: 10 });
  console.log('DONE');
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  main().catch((error) => {
    console.error(`FAIL: ${error.message}`);
    process.exitCode = 1;
  });
}
