// TEMPORARY proof: does the compositor see the first position and press of a stream?
import { spawn, spawnSync } from 'node:child_process';
import { setTimeout as sleep } from 'node:timers/promises';

const TRIALS = 40;
let log = '';
const wev = spawn('stdbuf', ['-oL', 'wev'], { stdio: ['ignore', 'pipe', 'inherit'] });
wev.stdout.on('data', (part) => { log += part; });
await sleep(2000);
const count = { stock: { first: 0, press: 0, later: 0 }, prepared: { first: 0, press: 0, later: 0 } };
for (let trial = 0; trial < TRIALS * 2; trial += 1) {
  const mode = trial % 2 ? 'prepared' : 'stock';
  const x = 100 + trial * 10;
  log = '';
  const child = spawn(process.argv[2], ['--gtest_filter=TemporaryFirstPosition.*'], {
    env: { ...process.env, FIRST_POSITION: mode, FIRST_X: String(x) }, stdio: ['ignore', 'pipe', 'pipe'],
  });
  let output = '';
  child.stdout.on('data', (part) => { output += part; });
  child.stderr.on('data', (part) => { output += part; });
  const killer = setTimeout_(child);
  const code = await new Promise((resolve) => child.on('exit', resolve));
  clearTimeout(killer);
  await sleep(200);
  if (code !== 0) { console.log(output.slice(-3000)); process.exit(1); }
  const at = (y) => [...log.matchAll(/x, y: ([\d.]+), ([\d.]+)/g)].some((m) => Math.abs(m[1] - x) < 3 && Math.abs(m[2] - y) < 3);
  const seen = { first: at(200), press: /button: .*pressed/.test(log), later: at(500) };
  for (const key of Object.keys(seen)) count[mode][key] += seen[key];
  if (trial < 4) console.log(`${mode} x=${x}\n${log.split('\n').filter((l) => /pointer/.test(l)).join('\n')}`);
}
function setTimeout_(child) { return globalThis.setTimeout(() => child.kill('SIGKILL'), 30000); }
console.log(`of ${TRIALS} streams each`, JSON.stringify(count));
console.log(spawnSync('swaymsg', ['-t', 'get_inputs', '-r']).stdout.toString().slice(0, 500));
wev.kill();
