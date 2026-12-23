// TEMPORARY proof: the picture of a rotated monitor and where clicks land on it.
// usage: temporary-rotation.mjs <test_sunshine> <kms|wlr> <output> rotate|restart
import { spawn, spawnSync } from 'node:child_process';
import { existsSync, readFileSync, writeFileSync, rmSync, openSync } from 'node:fs';
import { setTimeout as sleep } from 'node:timers/promises';

const [, , PROGRAM, CAPTURE, OUTPUT, WHAT] = process.argv;
const W = 1280, H = 720;
const run = (cmd, args, opts = {}) => spawnSync(cmd, args, { encoding: 'utf8', timeout: 60000, ...opts });
const swaySock = () => run('sh', ['-c', 'ls -t $XDG_RUNTIME_DIR/sway-ipc.* | head -1']).stdout.trim();
const sway = (...args) => {
  const { status, stdout, stderr } = run('swaymsg', args, { env: { ...process.env, SWAYSOCK: swaySock() } });
  if (status !== 0) throw new Error(`swaymsg ${args.join(' ')}: ${stdout}${stderr}`);
  return stdout;
};
const change = async (...args) => { sway('--', ...args); await sleep(1500); };
const outputs = () => JSON.parse(sway('-t', 'get_outputs', '-r'));
const rect = (name) => outputs().find((o) => o.name === name).rect;

// The desktop: red, green / blue, white, as someone in front of the monitor sees it
const COLORS = { red: [255, 0, 0], green: [0, 255, 0], blue: [0, 0, 255], white: [255, 255, 255] };
const quadrants = (w, h) => {
  const data = Buffer.alloc(w * h * 3);
  for (let y = 0; y < h; y += 1) for (let x = 0; x < w; x += 1) data.set(COLORS[[['red', 'green'], ['blue', 'white']][+(y >= h / 2)][+(x >= w / 2)]], (y * w + x) * 3);
  return Buffer.concat([Buffer.from(`P6\n${w} ${h}\n255\n`), data]);
};
writeFileSync('/tmp/bg.ppm', quadrants(400, 400));
run('ffmpeg', ['-y', '-i', '/tmp/bg.ppm', '/tmp/bg.png']);
let bg;
const background = async () => {
  bg?.kill();
  bg = spawn('swaybg', ['-i', '/tmp/bg.png', '-m', 'stretch'], { stdio: 'ignore' });
  await sleep(1500);
};

const log = openSync('/tmp/driver.log', 'a');
const host = spawn(PROGRAM, ['--gtest_filter=TemporaryRotation.*'], { env: { ...process.env, LD_LIBRARY_PATH: process.env.TEST_LIBS, ROTATION_CAPTURE: CAPTURE }, stdio: ['pipe', log, log, 'pipe'] });
let output = '';
host.stdio[3].on('data', (part) => { output += part; });
let closed = null;
host.on('close', (...how) => { closed = how; });
const fail = (why) => {
  console.log('FAILED', why, 'ended with', closed);
  console.log(readFileSync('/tmp/driver.log', 'utf8').slice(-3000));
  if (existsSync('test_sunshine.log')) console.log(readFileSync('test_sunshine.log', 'utf8').split('\n').filter((l) => !/Verbose/.test(l)).slice(-120).join('\n'));
  host.kill('SIGKILL');
  process.exit(1);
};
const said = async (pattern) => {
  for (let i = 0; i < 600; i += 1) {
    const match = output.match(pattern);
    if (match) return match;
    if (closed) break;
    await sleep(50);
  }
  return fail(`waiting for ${pattern}`);
};
const send = async (line, answer = /done/) => { output = ''; host.stdin.write(`${line}\n`); const m = await said(answer); await sleep(100); return m; };
const frames = async () => Number((await send('frames', /frames (\d+)/))[1]);
const start = async (name = OUTPUT) => { await send(`start ${name} ${W} ${H} /tmp/stream.h264`); await sleep(4000); };

// Colors of the stream's four quarters
const picture = async () => {
  await send('record /tmp/stream.h264');
  sway('--', 'output', OUTPUT, 'dpms', 'on');
  await sleep(1500);
  rmSync('/tmp/frame.rgb', { force: true });
  const { stderr } = run('ffmpeg', ['-y', '-i', '/tmp/stream.h264', '-update', '1', '-pix_fmt', 'rgb24', '-f', 'rawvideo', '/tmp/frame.rgb']);
  if (!existsSync('/tmp/frame.rgb')) { console.log(stderr.slice(-800)); return ['?', '?', '?', '?']; }
  const all = readFileSync('/tmp/frame.rgb');
  const last = all.subarray(all.length - W * H * 3);
  const name = (x, y) => {
    const px = last.subarray((y * W + x) * 3, (y * W + x) * 3 + 3);
    return Object.entries(COLORS).find(([, c]) => c.every((v, i) => Math.abs(v - px[i]) < 60))?.[0] ?? `(${[...px]})`;
  };
  return [name(W / 4, H / 4), name(3 * W / 4, H / 4), name(W / 4, 3 * H / 4), name(3 * W / 4, 3 * H / 4)];
};
// Which way the picture is turned, and where a spot of it is on the monitor: found from the colors alone
const TURNS = {
  'red,green,blue,white': ['upright', (u, v) => [u, v]],
  'green,white,red,blue': ['turned 90 left', (u, v) => [1 - v, u]],
  'white,blue,green,red': ['turned 180', (u, v) => [1 - u, 1 - v]],
  'blue,red,white,green': ['turned 90 right', (u, v) => [v, 1 - u]],
};

let wev; let seen = '';
const listen = async (name = OUTPUT) => {
  wev?.kill('SIGKILL');
  sway('focus', 'output', name);
  wev = spawn('stdbuf', ['-oL', 'wev'], { stdio: ['ignore', 'pipe', 'ignore'] });
  wev.stdout.on('data', (part) => { seen += part; });
  await sleep(1500);
};
const quiet = () => { wev?.kill('SIGKILL'); wev = null; };
const clicks = async (turn, name = OUTPUT) => {
  const { width, height } = rect(name);
  let good = 0;
  const notes = [];
  const spots = [[0.1, 0.2], [0.8, 0.3], [0.5, 0.5], [0.3, 0.9], [0.95, 0.95]];
  for (const [u, v] of spots) {
    seen = '';
    await send(`move ${Math.round(u * W)} ${Math.round(v * H)}`);
    await send('press');
    await send('release');
    await sleep(150);
    const [eu, ev] = turn(u, v);
    const at = [...seen.matchAll(/x, y: (-?[\d.]+), (-?[\d.]+)/g)].at(-1);
    const hit = at && Math.abs(at[1] - eu * width) < 2.5 && Math.abs(at[2] - ev * height) < 2.5 && /button: .*pressed/.test(seen);
    good += Boolean(hit);
    notes.push(`(${u},${v}) want ${Math.round(eu * width)},${Math.round(ev * height)} got ${at ? `${at[1]},${at[2]}` : 'nothing'}`);
  }
  return `${good}/${spots.length}${good < spots.length ? `  ${notes.join('; ')}` : ''}`;
};
const report = async (step) => {
  quiet();
  await sleep(500);
  const colors = await picture();
  const [turned, map] = TURNS[colors.join()] ?? [`unknown: ${colors}`, (u, v) => [u, v]];
  await listen();
  const { width, height } = rect(OUTPUT);
  console.log(`${step}: monitor ${width}x${height}, picture ${turned}, clicks ${await clicks(map)}, frames ${await frames()}`);
};

await said(/ready/);
await background();
if (WHAT === 'rotate') {
  for (const scale of ['1', '1.5']) {
    for (const transform of ['normal', '90', '180', '270']) {
      await change('output', OUTPUT, 'transform', transform, 'scale', scale);
      await start();
      await report(`${CAPTURE} new stream, transform ${transform}, scale ${scale}`);
      await send('stop');
    }
  }
  await change('output', OUTPUT, 'transform', 'normal', 'scale', '1');
  await start();
  for (const transform of ['90', '180', '270', 'normal', '90']) {
    await change('output', OUTPUT, 'transform', transform);
    await report(`${CAPTURE} same stream, transform ${transform}`);
  }
  await send('stop');
} else {
  await start();
  await report('before the restart');
  const added = async (step) => {
    const known = outputs().map((o) => o.name);
    await change('create_output');
    const name = outputs().map((o) => o.name).find((n) => !known.includes(n));
    await change('output', name, 'mode', '--custom', '1920x1080@60Hz', 'position', '-1920', '0');
    await report(step);
    await change('output', name, 'unplug');
  };
  await added('a monitor added');
  if (WHAT === 'restart') {
    await send('stop');
    quiet(); bg.kill();
    run('sh', ['-c', process.env.RESTART], { stdio: 'inherit' });
    await sleep(4000);
    await background();
    await start();
    await report('new stream after the restart');
    await added('after the restart, a monitor added');
  }
  await send('stop');
}
quiet(); bg.kill();
host.stdin.end();
for (let i = 0; i < 200 && !closed; i += 1) await sleep(100);
console.log('host ended with', closed);
if (!closed) fail('end');
