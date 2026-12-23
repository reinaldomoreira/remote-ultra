// TEMPORARY experiment: streams with several builds of the client in turns.
//   node tooling/client-speed.mjs --host <stock host> --rounds 16 [--seconds 10] --variants <json>
// variants: [{ name, client, stock: bool, env: {}, resolution }]
import { parseArgs } from 'node:util';
import { stream } from './e2e-stream.mjs';

const { values: opt } = parseArgs({ options: { host: { type: 'string' }, rounds: { type: 'string' }, seconds: { type: 'string', default: '10' }, variants: { type: 'string' } } });
const variants = JSON.parse(opt.variants);
const rows = {};
for (let i = 0; i <= Number(opt.rounds); i++) {
  const turn = variants.map((_, k) => variants[(k + i) % variants.length]);
  for (const { name, client, stock, env = {}, resolution = '1280x720' } of i % 2 ? turn.reverse() : turn) {
    try {
      const { hostLog, clientLog, ...stats } = await stream({
        host: opt.host, client, seconds: Number(opt.seconds), fps: 30, codec: 'H.264', encoder: 'software', decoder: 'software',
        stockHost: true, stockClient: !!stock, clientEnv: env, resolution,
      });
      if (i === 0) console.log(`log ${name}:\n${clientLog.split('\n').filter((line) => /version|renderer|Window|window|display|DPI|FFmpeg|decoder|threads|scal|SDL/i.test(line)).slice(0, 60).join('\n')}`);
      console.log(`round ${i}, ${name}: ${JSON.stringify(stats)}`);
      if (i) (rows[name] ??= []).push(stats);
    } catch (error) {
      console.log(`round ${i}, ${name}: failed: ${error.message}`);
    }
  }
}
const median = (v) => { v = [...v].sort((a, b) => a - b); return (v[(v.length - 1) >> 1] + v[v.length >> 1]) / 2; };
for (const [name, list] of Object.entries(rows)) {
  const total = list.map((s) => s.decodeMs + s.queueMs + s.renderMs);
  console.log(`median ${name.padEnd(24)} n=${list.length} decode ${median(list.map((s) => s.decodeMs)).toFixed(3)} queue ${median(list.map((s) => s.queueMs)).toFixed(3)} render ${median(list.map((s) => s.renderMs)).toFixed(3)} total ${median(total).toFixed(3)} host ${median(list.map((s) => s.hostMs)).toFixed(2)}`);
}
