// TEMPORARY proof in KDE: temporary-kde.mjs <test_sunshine> <kwin|kms> <session dir>
import { spawn, spawnSync } from 'node:child_process';
import { existsSync, readFileSync, readlinkSync, rmSync, writeFileSync, openSync } from 'node:fs';
import { basename } from 'node:path';
import { setTimeout as sleep } from 'node:timers/promises';

const [, , PROGRAM, CAPTURE, DIR] = process.argv;
let W = 1280, H = 720;
const T = `/tmp/${CAPTURE}`;
const run = (cmd, args, opts = {}) => spawnSync(cmd, args, { encoding: 'utf8', timeout: 60000, ...opts });
const inside = (...args) => run('docker', ['exec', '-u', process.env.TESTER, 'remote-ultra-kde', ...args]);
const OUTPUT = basename(readlinkSync(`${DIR}/connector`)).replace(/^card\d+-/, '');
const doctor = (...args) => { const r = inside('kscreen-doctor', ...args); if (r.status) console.log('kscreen-doctor', args, r.stderr.slice(-300)); return r.stdout; };
const state = () => JSON.parse(doctor('--json')).outputs.filter((o) => o.enabled);
const rect = () => { const o = state().find((m) => m.name === OUTPUT); return { x: o.pos.x, y: o.pos.y, w: o.size.width, h: o.size.height, all: state().map((m) => `${m.name} ${m.pos.x},${m.pos.y} size ${m.size.width}x${m.size.height} scale ${m.scale} rotation ${m.rotation}`) }; };

const COLORS = { red: [255, 0, 0], green: [0, 255, 0], blue: [0, 0, 255], white: [255, 255, 255] };
const ppm = Buffer.alloc(400 * 400 * 3);
for (let y = 0; y < 400; y += 1) for (let x = 0; x < 400; x += 1) ppm.set(COLORS[[['red', 'green'], ['blue', 'white']][+(y >= 200)][+(x >= 200)]], (y * 400 + x) * 3);
writeFileSync(`${DIR}/${CAPTURE}.ppm`, Buffer.concat([Buffer.from('P6\n400 400\n255\n'), ppm]));
run('ffmpeg', ['-y', '-i', `${DIR}/${CAPTURE}.ppm`, `${DIR}/bg.png`]);
run('chmod', ['a+r', `${DIR}/bg.png`]);
const background = async () => {
  run('docker', ['exec', 'remote-ultra-kde', 'pkill', 'swaybg']);
  run('docker', ['exec', 'remote-ultra-kde', 'pkill', 'mpv']);
  spawn('docker', ['exec', '-u', process.env.TESTER, 'remote-ultra-kde', 'mpv', '--no-config', '--fs', '--no-keepaspect', '--vo=wlshm', '--image-display-duration=inf', '--no-osc', '--no-input-default-bindings', '--really-quiet', '--msg-level=all=error', `${DIR}/bg.png`], { stdio: ['ignore', 'inherit', 'inherit'] }).unref();
  await sleep(4000);
};
const script = (path, method, ...args) => inside('gdbus', 'call', '--session', '-d', 'org.kde.KWin', '-o', path, '-m', method, ...args).stdout;
writeFileSync(`${DIR}/pointer.js`, 'workspace.cursorPosChanged.connect(() => console.log("pointer", workspace.cursorPos.x, workspace.cursorPos.y));\n');
run('chmod', ['a+r', `${DIR}/pointer.js`]);
const [id] = /\d+/.exec(script('/Scripting', 'org.kde.kwin.Scripting.loadScript', `${DIR}/pointer.js`, `pointer-${CAPTURE}`));
script(`/Scripting/Script${id}`, 'org.kde.kwin.Script.run');
const pointer = () => readFileSync(`${DIR}/kwin.log`, 'utf8').match(/pointer (-?[\d.]+) (-?[\d.]+)/g)?.at(-1)?.split(' ').slice(1).map(Number);

const log = openSync(`${T}.driver`, 'a');
const host = spawn(PROGRAM, ['--gtest_filter=TemporaryRotation.*'], { env: { ...process.env, LD_LIBRARY_PATH: process.env.TEST_LIBS, ROTATION_CAPTURE: CAPTURE }, stdio: ['pipe', log, log, 'pipe'] });
let output = '';
host.stdio[3].on('data', (part) => { output += part; });
let closed = null;
host.on('close', (...how) => { closed = how; });
const fail = (why) => {
  console.log('FAILED', why, 'ended with', closed, output);
  console.log(readFileSync(`${T}.driver`, 'utf8').slice(-3000));
  if (existsSync('test_sunshine.log')) console.log(readFileSync('test_sunshine.log', 'utf8').split('\n').filter((l) => !/Verbose/.test(l)).slice(-120).join('\n'));
  host.kill('SIGKILL');
  run('docker', ['exec', 'remote-ultra-kde', 'pkill', 'mpv']); process.exit(1);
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
const send = async (line, answer = /done/) => { output = ''; host.stdin.write(`${line}\n`); const m = await said(answer); if (/could/.test(output)) console.log(output); await sleep(100); return m; };
const frames = async () => Number((await send('frames', /frames (\d+)/))[1]);
const start = async (w, h) => { W = w; H = h; await send(`start ${OUTPUT} ${W} ${H} ${T}.h264`); await sleep(4000); };
const TURNS = {
  'red,green,blue,white': ['upright', (u, v) => [u, v]],
  'green,white,red,blue': ['turned 90 left', (u, v) => [1 - v, u]],
  'white,blue,green,red': ['turned 180', (u, v) => [1 - u, 1 - v]],
  'blue,red,white,green': ['turned 90 right', (u, v) => [v, 1 - u]],
};
const picture = async () => {
  await send(`record ${T}.h264`);
  await send(`move ${W / 2} ${H / 2 + 10}`);
  await send(`move ${W / 2} ${H / 2}`);
  await sleep(1500);
  rmSync(`${T}.rgb`, { force: true });
  const { stderr } = run('ffmpeg', ['-y', '-i', `${T}.h264`, '-update', '1', '-pix_fmt', 'rgb24', '-f', 'rawvideo', `${T}.rgb`]);
  if (!existsSync(`${T}.rgb`)) { console.log(stderr.slice(-600)); return ['?']; }
  const all = readFileSync(`${T}.rgb`);
  const last = all.subarray(all.length - W * H * 3);
  // Black bars are part of the stream when its shape is not the monitor's
  const at = (x, y) => last.subarray((y * W + x) * 3, (y * W + x) * 3 + 3);
  const lit = (x, y) => Math.max(...at(x, y)) > 60;
  let left = 0, top = 0;
  while (left < W / 2 - 1 && !lit(left, H >> 2)) left += 1;
  while (top < H / 2 - 1 && !lit(W >> 1, top) && !lit((W >> 1) - 9, top)) top += 1;
  const name = (u, v) => { const px = at(Math.round(left + u * (W - 2 * left)), Math.round(top + v * (H - 2 * top))); return Object.entries(COLORS).find(([, c]) => c.every((k, i) => Math.abs(k - px[i]) < 60))?.[0] ?? `(${[...px]})`; };
  return { colors: [name(0.25, 0.25), name(0.75, 0.25), name(0.25, 0.75), name(0.75, 0.75)], left, top };
};
const report = async (step) => {
  const { colors, left, top } = await picture();
  const [turned, map] = TURNS[colors?.join()] ?? [`unknown: ${colors}`, (u, v) => [u, v]];
  const { x, y, w, h, all } = rect();
  // kscreen gives pixels as shown or logical ones, depending on its version: the scale decides below
  const scale = state().find((m) => m.name === OUTPUT).scale;
  const mode = state().find((m) => m.name === OUTPUT);
  const native = mode.modes.find((m) => m.id === mode.currentModeId).size;
  const portrait = mode.rotation === 2 || mode.rotation === 8;
  const [lw, lh] = [(portrait ? native.height : native.width) / scale, (portrait ? native.width : native.height) / scale];
  let good = 0;
  const notes = [];
  const spots = [[0.1, 0.2], [0.8, 0.3], [0.5, 0.45], [0.3, 0.9], [0.95, 0.95]];
  for (const [u, v] of spots) {
    await send(`move ${Math.round(left + u * (W - 2 * left))} ${Math.round(top + v * (H - 2 * top))}`);
    await sleep(200);
    const [eu, ev] = map(u, v);
    const want = [x + eu * lw, y + ev * lh];
    const got = pointer();
    const hit = got && Math.abs(got[0] - want[0]) < 3 && Math.abs(got[1] - want[1]) < 3;
    good += Boolean(hit);
    if (!hit) notes.push(`want ${want.map(Math.round)} got ${got}`);
  }
  console.log(`${step}: logical ${lw}x${lh} at ${x},${y}, stream ${W}x${H}, bars ${left},${top}, picture ${turned}, clicks ${good}/${spots.length} ${notes.join('; ')}, frames ${await frames()}`);
  if (good < spots.length) console.log('   ', all.join(' | '));
};

await said(/ready/);
await background();
const set = async (rotation, scale) => { doctor(`output.${OUTPUT}.rotation.${rotation}`, `output.${OUTPUT}.scale.${scale}`); await sleep(2500); };
const mode = state().find((m) => m.name === OUTPUT);
const { width, height } = mode.modes.find((m) => m.id === mode.currentModeId).size;
console.log('monitor', OUTPUT, width, height);
for (const scale of ['1', '1.25']) {
  for (const rotation of ['none', 'left', 'inverted', 'right']) {
    await set(rotation, scale);
    const portrait = CAPTURE === 'kwin' && /left|right/.test(rotation);
    await (portrait ? start(height, width) : start(width, height));
    await report(`${CAPTURE} new stream, ${rotation}, scale ${scale}`);
    if (rotation === 'left') {
      await send('add');
      await sleep(4000);
      console.log('   ', JSON.parse(doctor('--json')).outputs.map((m) => `${m.name} enabled ${m.enabled} connected ${m.connected} ${m.pos.x},${m.pos.y} ${m.size.width}x${m.size.height} rotation ${m.rotation}`).join(' | '));
      await report(`${CAPTURE} the same, a monitor added`);
      await send('remove');
      await sleep(2000);
    }
    await send('stop');
  }
}
await set('none', '1');
await start(width, height);
for (const rotation of ['left', 'inverted', 'right', 'none']) {
  await set(rotation, '1.25');
  await report(`${CAPTURE} same stream, ${rotation}, scale 1.25`);
}
await send('stop');
// Which node does a stream of a virtual monitor get, beside KWin's own stream of it?
const nodes = () => JSON.parse(inside('pw-dump').stdout).filter((n) => /Node$/.test(n.type) && /Video/.test(n.info?.props?.['media.class'] ?? '')).map((n) => { const f = n.info.params?.Format?.[0]?.size ?? n.info.params?.EnumFormat?.[0]?.size; return `${n.id} serial ${n.info.props['object.serial']} ${n.info.props['node.name']} ${n.info.props['media.name']} ${n.info.state} target ${n.info.props['target.object']} ${f?.width}x${f?.height}`; }).join('\n    ');
await send('add');
await sleep(3000);
const virtual = JSON.parse(doctor('--json')).outputs.find((m) => m.name !== OUTPUT)?.name;
console.log('virtual', virtual);
doctor(`output.${virtual}.enable`);
for (const [rotation, scale] of [['none', 1], ['left', 1.25], ['left', 1.25], ['right', 1], ['none', 1.25]]) {
  doctor(`output.${virtual}.rotation.${rotation}`, `output.${virtual}.scale.${scale}`);
  await sleep(2500);
  console.log('before', virtual, rotation, scale, '\n   ', nodes());
  await send(`start ${virtual} 1920 1080 ${T}.h264`);
  await sleep(3000);
  console.log('streaming\n   ', nodes(), '\n', inside('pw-link', '-l').stdout);
  await send('stop');
  await sleep(500);
}
host.stdin.end();
for (let i = 0; i < 200 && !closed; i += 1) await sleep(100);
console.log('host ended with', closed);
run('docker', ['exec', 'remote-ultra-kde', 'pkill', 'mpv']);
console.log(readFileSync('test_sunshine.log', 'utf8').split('\n').filter((l) => /pipewire\] (Size|Using neg|Streaming)|turned|einitiali|orientation|Connect PW stream|stream created|wayland\] (Name|Logical size)/.test(l)).map((l) => l.slice(26)).join('\n'));

