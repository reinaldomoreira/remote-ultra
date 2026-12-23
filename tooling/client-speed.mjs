// TEMPORARY experiment: streams with several builds of the client in turns.
//   node tooling/client-speed.mjs --host <stock host> --rounds 16 [--seconds 10] --variants <json>
// variants: [{ name, client, stock: bool, env: {}, resolution }]
import { existsSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { parseArgs } from 'node:util';
import { stream } from './e2e-stream.mjs';

const { values: opt } = parseArgs({ options: { host: { type: 'string' }, rounds: { type: 'string' }, seconds: { type: 'string', default: '10' }, variants: { type: 'string' } } });
const variants = JSON.parse(opt.variants);
const median = (v) => { v = [...v].sort((a, b) => a - b); return (v[(v.length - 1) >> 1] + v[v.length >> 1]) / 2; };
const rows = {};
const frames = {}; // name -> [{ t, total }]
const trace = join(tmpdir(), 'cs-trace.csv');
for (let i = 0; i <= Number(opt.rounds); i++) {
  const turn = variants.map((_, k) => variants[(k + i) % variants.length]);
  for (const { name, client, stock, env = {}, resolution = '1280x720' } of i % 2 ? turn.reverse() : turn) {
    try {
      rmSync(trace, { force: true });
      const { hostLog, clientLog, ...stats } = await stream({
        host: opt.host, client, seconds: Number(opt.seconds), fps: 30, codec: 'H.264', encoder: 'software', decoder: 'software',
        stockHost: true, stockClient: !!stock, clientEnv: name.endsWith('-traced') ? { ...env, REMOTE_ULTRA_LATENCY_TRACE: trace } : env, resolution,
      });
      if (i === 0) console.log(`log ${name}:\n${clientLog.split('\n').filter((line) => /version|renderer|Window|window|display|DPI|FFmpeg|decoder|threads|scal|SDL/i.test(line)).slice(0, 60).join('\n')}`);
      console.log(`round ${i}, ${name}: ${JSON.stringify(stats)}`);
      if (existsSync(trace)) {
        // enqueued, pts at 90 kHz, decoded, render, present. host: how much later than usual the frame came in; client: until shown
        const list = readFileSync(trace, 'utf8').trim().split('\n').map((line) => line.split(',').map(Number)).filter((row) => row.length === 5);
        const came = list.map(([e, pts]) => e / 1000 - pts / 90);
        const usual = median(came.slice(150));
        if (i) (frames[name] ??= {})[i] = list.map(([e, , , , p], k) => ({ t: (e - list[0][0]) / 1e6, host: came[k] - usual, client: (p - e) / 1000 }));
      }
      if (i) (rows[name] ??= []).push(stats);
    } catch (error) {
      console.log(`round ${i}, ${name}: failed: ${error.message}`);
    }
  }
}
for (const [name, list] of Object.entries(rows)) {
  const total = list.map((s) => s.decodeMs + s.queueMs + s.renderMs);
  console.log(`median ${name.padEnd(24)} n=${list.length} decode ${median(list.map((s) => s.decodeMs)).toFixed(3)} queue ${median(list.map((s) => s.queueMs)).toFixed(3)} render ${median(list.map((s) => s.renderMs)).toFixed(3)} total ${median(total).toFixed(3)} host ${median(list.map((s) => s.hostMs)).toFixed(2)}`);
}
const mean = (v) => v.reduce((a, b) => a + b, 0) / v.length;
const most = (v) => Math.max(...v);
for (const [from, to] of [[0, 0.25], [0.25, 0.9], [0.9, 1.25], [1.25, 1.9], [1.9, 2.25], [2.25, 9], [0, 9]]) {
  for (const [what, of] of [['host', (f) => f.host], ['client', (f) => f.client], ['both', (f) => f.host + f.client]]) {
    for (const [how, sum] of [['mean', mean], ['worst', most]]) {
      const value = (name, i) => sum((frames[name][i] ?? []).filter(({ t }) => t >= from && t < to).map(of));
      const base = variants[0].name;
      const line = Object.keys(frames).map((name) => {
        const ids = Object.keys(frames[name]).filter((i) => frames[base][i]);
        const d = ids.map((i) => value(name, i) - value(base, i));
        const again = Array.from({ length: 2000 }, () => mean(d.map(() => d[Math.floor(Math.random() * d.length)]))).sort((a, b) => a - b);
        return `${name} ${mean(ids.map((i) => value(name, i))).toFixed(2)}` + (name === base ? '' : ` (${mean(d).toFixed(2)} [${again[50].toFixed(2)}..${again[1949].toFixed(2)}])`);
      });
      console.log(`span ${from}-${to} ${what} ${how}: ${line.join(' | ')}`);
    }
  }
}
