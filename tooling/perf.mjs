// Is our host or client slower than the stock release? Streams with each on this machine, in turns, and compares them.
//   node tooling/perf.mjs --stock-host <sunshine> --stock-client <moonlight> [--host <sunshine>] [--client <moonlight>]
// Each of ours streams with the stock other side: without a GPU both share the processor, and there our client's smoother
// scaling of the picture adds up to a third to the host's times. Same platforms and cautions as e2e-stream.mjs.
// Against a pinned release, not the previous build, so that small losses add up until they show. Against it on the same
// machine, not a stored number: the same build takes 6 ms on one CI machine and 19 ms on another.
import { appendFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { parseArgs } from 'node:util';
import { stream } from './e2e-stream.mjs';

const ROUNDS = 8;
const SECONDS = 10;
const FPS = 30; // a CI machine can't keep up with 60, and then the times are those of waiting for the processor

// `limit`: how much slower than stock ours may be, in percent. Raising one accepts a slower product: AGENTS.md §3.
// On CI machines stock differs from itself by up to 3% (host) and 8% (client). A slowdown near the limit may pass.
const perFrame = { name: 'time per frame shown (ms)', value: ({ renderedFps }) => 1000 / renderedFps, limit: 10 };
const METRICS = {
  host: [{ name: 'capture to sending (ms)', value: ({ hostMs }) => hostMs, limit: 7 }, perFrame],
  client: [{ name: 'decoding to shown (ms)', value: ({ decodeMs, queueMs, renderMs }) => decodeMs + queueMs + renderMs, limit: 20 }, perFrame],
};

const median = (values) => {
  const sorted = [...values].sort((a, b) => a - b);
  return (sorted[Math.floor((sorted.length - 1) / 2)] + sorted[Math.ceil((sorted.length - 1) / 2)]) / 2;
};

// Compares our `side`, host or client, with stock over rounds of one stream each, [{ stock, host, client }]. Medians:
// other work on the machine slows down single streams, by half and more.
export function compare(rounds, side) {
  return METRICS[side].map(({ name, value, limit }) => {
    if (!rounds.every((round) => Number.isFinite(value(round.stock)) && Number.isFinite(value(round[side])))) {
      throw new Error(`${side}: ${name}: a stream did not report it`);
    }
    const stock = median(rounds.map((round) => value(round.stock)));
    const ours = median(rounds.map((round) => value(round[side])));
    const slower = (ours / stock - 1) * 100;
    return { name: `${side}: ${name}`, stock, ours, slower, limit, ok: slower <= limit };
  });
}

export function table(results) {
  return [
    '| | Stock | Ours | Difference | Limit | |',
    '|---|---|---|---|---|---|',
    ...results.map(({ name, stock, ours, slower, limit, ok }) => (
      `| ${name} | ${stock.toFixed(2)} | ${ours.toFixed(2)} | ${slower < 0 ? '' : '+'}${slower.toFixed(1)}% | +${limit}% | ${ok ? 'ok' : 'too slow'} |`)),
  ].join('\n');
}

async function main() {
  const { values: opt } = parseArgs({
    options: { 'stock-host': { type: 'string' }, 'stock-client': { type: 'string' }, host: { type: 'string' }, client: { type: 'string' } },
  });
  const { 'stock-host': stockHost, 'stock-client': stockClient } = opt;
  if (!stockHost || !stockClient || !(opt.host || opt.client)) throw new Error('needs --stock-host, --stock-client, and --host or --client');
  // Sunshine v2026.914 doesn't time its frames on macOS and sends them even of a still screen: no reference for ours
  if (opt.host && process.platform === 'darwin') throw new Error('on macOS only the client can be compared');
  const programs = { stock: [stockHost, stockClient], host: [opt.host, stockClient], client: [stockHost, opt.client] };
  const ours = ['host', 'client'].filter((side) => opt[side]);
  const sides = ['stock', ...ours];
  const rounds = [];
  let results;
  // The first round only warms up: programs start slower the first time. Too slow takes as many rounds again to confirm.
  for (let i = 0; i <= ROUNDS || (i <= 2 * ROUNDS && results.some(({ ok }) => !ok)); i++) {
    const round = {};
    // The order alternates, so that a machine getting slower or faster weighs on all alike
    for (const side of i % 2 ? sides.toReversed() : sides) {
      const [host, client] = programs[side];
      const { hostLog, ...stats } = await stream({
        host, client, seconds: SECONDS, fps: FPS, codec: 'H.264', encoder: 'software', decoder: 'software',
        stockHost: host === stockHost, stockClient: client === stockClient,
      });
      round[side] = stats;
      console.log(`round ${i}, ${side}: ${JSON.stringify(stats)}`);
    }
    if (i > 0) rounds.push(round);
    if (i === ROUNDS || i === 2 * ROUNDS) results = ours.flatMap((side) => compare(rounds, side));
  }

  const report = table(results);
  console.log(report);
  if (process.env.GITHUB_STEP_SUMMARY) appendFileSync(process.env.GITHUB_STEP_SUMMARY, `### Speed against stock, ${process.platform}\n\n${report}\n`);
  const lost = results.filter(({ ok }) => !ok);
  if (lost.length) throw new Error(`slower than stock beyond the limit: ${lost.map(({ name }) => name).join('; ')}`);
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  main().catch((error) => {
    console.error(`FAIL: ${error.message}`);
    process.exitCode = 1;
  });
}
