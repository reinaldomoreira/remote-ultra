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
        stockHost: true, stockClient: !!stock, clientEnv: { ...env, REMOTE_ULTRA_LATENCY_TRACE: trace }, resolution,
      });
      if (i === 0) console.log(`log ${name}:\n${clientLog.split('\n').filter((line) => /version|renderer|Window|window|display|DPI|FFmpeg|decoder|threads|scal|SDL/i.test(line)).slice(0, 60).join('\n')}`);
      console.log(`round ${i}, ${name}: ${JSON.stringify(stats)}`);
      if (existsSync(trace)) {
        const list = readFileSync(trace, 'utf8').trim().split('\n').map((line) => line.split(',').map(Number)).filter((row) => row.length === 5);
        const first = list[0][0];
        const notes = [...clientLog.matchAll(/CSNOTE (\d+) (.*)/g)].map(([, at, what]) => `${((at - first) / 1000).toFixed(0)} ${what.trim()}`);
        if (i < 4) console.log(`notes ${i}, ${name}: ${notes.join(' | ')}`);
        if (i < 4) console.log(`frames ${i}, ${name}: ${list.slice(0, 40).map(([e, , d, r, p]) => `${((e - first) / 1000).toFixed(0)}:${((d - e) / 1000).toFixed(1)}/${((r - d) / 1000).toFixed(1)}/${((p - r) / 1000).toFixed(1)}`).join(' ')}`);
        if (i) (frames[name] ??= []).push(...list.map(([e, , d, r, p]) => ({ t: (e - first) / 1e6, decode: (d - e) / 1000, queue: (r - d) / 1000, render: (p - r) / 1000 })));
      }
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
const mean = (v) => v.reduce((a, b) => a + b, 0) / v.length;
for (const [name, list] of Object.entries(frames)) {
  for (const [from, to] of [[0, 0.25], [0.25, 0.5], [0.5, 1], [1, 2], [2, 5], [5, 5.5], [5.5, 9], [0, 99]]) {
    const part = list.filter(({ t }) => t >= from && t < to);
    if (part.length) console.log(`span ${name.padEnd(16)} ${String(from).padStart(4)}-${String(to).padEnd(4)} s n=${String(part.length).padEnd(5)} mean decode ${mean(part.map((f) => f.decode)).toFixed(3)} queue ${mean(part.map((f) => f.queue)).toFixed(3)} render ${mean(part.map((f) => f.render)).toFixed(3)} | median ${median(part.map((f) => f.decode)).toFixed(3)} ${median(part.map((f) => f.queue)).toFixed(3)} ${median(part.map((f) => f.render)).toFixed(3)}`);
  }
}
