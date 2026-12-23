// TEMPORARY proof: where clicks land when the monitors change while two streams run
import { spawn, spawnSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { setTimeout as sleep } from 'node:timers/promises';

const ROUNDS = 10;
const sway = (...args) => {
  const { status, stdout, stderr } = spawnSync('swaymsg', args, { encoding: 'utf8' });
  if (status !== 0) throw new Error(`swaymsg ${args.join(' ')}: ${stdout}${stderr}`);
  return stdout;
};
const outputs = () => JSON.parse(sway('-t', 'get_outputs', '-r')).map((o) => o.name);
const logs = ['', ''];
for (const i of [0, 1]) {
  sway('focus', 'output', `HEADLESS-${i + 1}`);
  const wev = spawn('stdbuf', ['-oL', 'wev'], { stdio: ['ignore', 'pipe', 'inherit'] });
  wev.stdout.on('data', (part) => { logs[i] += part; });
  await sleep(2000);
}
const host = spawn(process.argv[2], ['--gtest_filter=TemporaryDesktopSize.*'], { env: { ...process.env, DESKTOP_SIZE: '1' }, stdio: ['pipe', 'pipe', 'inherit', 'pipe'] });
let output = '';
host.stdout.on('data', (part) => { output += part; });
host.stdio[3].on('data', (part) => { output += part; });
let closed = null;
host.on('close', (...how) => { closed = how; });
const hostLog = () => { try { console.log(readFileSync('test_sunshine.log', 'utf8').slice(-12000)); } catch (error) { console.log(error.message); } };
const said = async (pattern) => {
  for (let i = 0; i < 300; i += 1) {
    const match = output.match(pattern);
    if (match) return match;
    if (closed) break;
    await sleep(100);
  }
  if (!closed) console.log(spawnSync('sudo', ['gdb', '-batch', '-p', String(host.pid), '-ex', 'thread apply all bt 25'], { encoding: 'utf8', timeout: 120000 }).stdout?.split('\n').filter((l) => /^(#|Thread)/.test(l)).map((l) => l.slice(0, 200)).join('\n'));
  hostLog();
  console.log(output.slice(-6000), 'ended with', closed);
  host.kill('SIGKILL');
  process.exit(1);
};
const send = async (line, pause = 100) => { host.stdin.write(`${line}\n`); await sleep(pause); };
const frames = async () => { output = ''; host.stdin.write('frames\n'); return (await said(/frames (\d+) (\d+) (\d+) (\d+)/)).slice(1).map(Number); };
await said(/ready/);
await sleep(5000);

const near = (log, x, y) => [...log.matchAll(/x, y: (-?[\d.]+), (-?[\d.]+)/g)].filter((m) => Math.abs(m[1] - x) < 1.5 && Math.abs(m[2] - y) < 1.5).map((m) => m.index);
const count = {};
let shown = 0;
const check = async (step, scale = [1, 1]) => {
  count[step] ??= { position: 0, press: 0, of: 0 };
  for (const session of [0, 1]) {
    const x = 200 + (shown % 20) * 40;
    const y = 300 + session * 100;
    logs[0] = logs[1] = '';
    await send(`move ${session} ${x} ${y}`);
    await send(`press ${session}`);
    await send(`release ${session}`, 200);
    const log = logs[session];
    count[step].of += 1;
    count[step].position += near(log, x / scale[session], y / scale[session]).length > 0;
    count[step].press += /button: .*pressed/.test(log);
    if (shown < 14) console.log(`${step}, stream ${session + 1}, sent ${x},${y}\n${logs.map((l, i) => l.split('\n').filter((s) => /x, y|button/.test(s)).map((s) => `  monitor ${i + 1}: ${s.trim()}`).join('\n')).join('\n')}`);
    shown += 1;
  }
};
const change = async (...args) => { sway('--', ...args); await sleep(1000); };
let drags = 0;
const before = await frames();
const started = Date.now();
for (let round = 0; round < ROUNDS; round += 1) {
  await check('two monitors');
  const known = outputs();
  // A drag goes on while the monitor is added
  logs[0] = logs[1] = '';
  await send('move 0 300 200');
  await send('press 0');
  await change('create_output');
  const added = outputs().find((name) => !known.includes(name));
  await send('move 0 500 250');
  await send('move 0 600 260');
  await send('release 0', 200);
  const last = near(logs[0], 600, 260).at(-1) ?? -1;
  const released = logs[0].search(/button: .*released/);
  drags += last >= 0 && released > last;
  await check('one added on the right');
  await change('output', added, 'position', '-1280', '0');
  await check('it moves to the left');
  await change('output', added, 'mode', '--custom', '1920x1080@60Hz', 'position', '-1920', '0');
  await check('it is resized');
  await change('output', 'HEADLESS-2', 'scale', '2');
  await check('a streamed one is scaled', [1, 2]);
  await change('output', 'HEADLESS-2', 'scale', '1');
  await change('output', added, 'unplug');
  await check('it is removed');
}
const after = await frames();
const seconds = (Date.now() - started) / 1000;
console.log('drags while a monitor is added', `${drags}/${ROUNDS}`);
console.table(count);
console.log('pictures per second', [0, 1].map((i) => ((after[i] - before[i]) / seconds).toFixed(1)), 'key frames', [2, 3].map((i) => after[i] - before[i]));
output = '';
host.stdin.end();
const killer = setTimeout(() => host.kill('SIGKILL'), 30000);
const code = await new Promise((resolve) => { host.on('close', resolve); });
clearTimeout(killer);
if (code !== 0) { hostLog(); console.log(output.slice(-6000)); }
const good = code === 0 && drags === ROUNDS && Object.values(count).every((c) => c.position === c.of && c.press === c.of);
process.exit(good ? 0 : 1);
