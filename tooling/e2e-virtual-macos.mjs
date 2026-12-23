// Virtual monitors and privacy mode of our macOS host, in real streams on one machine, on top of e2e-stream.mjs:
//   node tooling/e2e-virtual-macos.mjs [--host <sunshine>] [--client <moonlight>] [modes] [headless] [privacy] [lock]
// modes: the virtual monitor has the client's size and rate, is what the client shows, and goes away when the stream
//   ends, the client dies or the host is killed. headless: a Mac without a screen gets one. privacy: the screen is black
//   during the stream and comes back, also when the host is killed. lock: the Mac locks before its screen comes back.
// It covers the screens with colors, disconnects them and locks the Mac: only on a machine nobody uses. `lock` comes last,
// because nothing unlocks it. Needs the Screen Recording permission. Encodes and decodes in software.
import { spawn, spawnSync } from 'node:child_process';
import { mkdtempSync, readFileSync, readdirSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { setTimeout as sleep } from 'node:timers/promises';
import { fileURLToPath } from 'node:url';
import { parseArgs } from 'node:util';
import { count } from './e2e-sessions.mjs';
import { stream, until } from './e2e-stream.mjs';

const PHYSICAL = 'c02020';
const VIRTUAL = '20c040';
const ENTRY = 'Virtual monitor';

// Whether a color, [r, g, b], is `hex` after a trip through the video encoder.
export const near = (color, hex) => color?.every((value, i) => Math.abs(value - parseInt(hex.slice(2 * i, 2 * i + 2), 16)) <= 40) ?? false;

// Why a display isn't what the client asked for, as messages. Points and pixels differ on a HiDPI mode, whose text would be
// twice as large as the client expects.
export function modeProblems(display, { size, fps }) {
  return [
    ...(display.pixels === size && display.points === size ? [] : [`asked for ${size}, got ${display.points} points in ${display.pixels} pixels`]),
    ...(Math.abs(display.hz - fps) < 0.1 ? [] : [`asked for ${fps} Hz, got ${display.hz}`]),
    ...(display.mirrored ? ['it mirrors another display'] : []),
  ];
}

async function main() {
  const { values: opt, positionals } = parseArgs({ allowPositionals: true, options: { host: { type: 'string' }, client: { type: 'string' } } });
  const dir = mkdtempSync(join(tmpdir(), 'remote-ultra-screens-'));
  const tool = join(dir, 'screens');
  const built = spawnSync('clang', ['-fobjc-arc', '-Wno-deprecated-declarations', '-framework', 'AppKit', '-framework', 'ScreenCaptureKit',
    fileURLToPath(new URL('macos-screens.m', import.meta.url)), '-o', tool], { encoding: 'utf8' });
  if (built.status !== 0) throw new Error(built.stderr);

  const helpers = new Set();
  const ask = (...args) => {
    const { status, stdout, stderr } = spawnSync(tool, args.map(String), { encoding: 'utf8', timeout: 30_000 });
    if (status !== 0) throw new Error(`${args.join(' ')}: ${stderr || 'no answer'}`);
    return JSON.parse(stdout);
  };
  const keep = (...args) => {
    const child = spawn(tool, args.map(String), { stdio: ['ignore', 'pipe', 'inherit'] });
    helpers.add(child);
    return child;
  };
  const drop = (child) => { child.kill(); helpers.delete(child); };
  const state = () => ask('state');
  const color = (what, id) => { try { return ask('color', what, id); } catch (error) { return console.log(error.message), null; } };

  const problems = [];
  const physical = state().displays[0];
  console.log('before:', state());
  const only = (now) => now.displays.length === 1 && now.displays[0].id === physical.id;

  const rig = (hostSettings, run) => stream({
    host: opt.host, client: opt.client, codec: 'H.264', encoder: 'software',
    // Nobody answers the prompt for the sound of a Mac, and a session waits for that before it ends
    hostSettings: { stream_audio: 'disabled', ...hostSettings },
    run: (rigged) => run(rigged).finally(() => console.log(rigged.hostLog().split('\n').filter((line) => /irtual (display|monitor) |Terminate|Fatal|physical|lock the host|DISCONN/.test(line)).join('\n'))),
  });
  const runs = (rigged) => {
    let streams = 0;
    const { address, api, startClient, hostLog, gone, dir: logs } = rigged;
    return {
      ...rigged,
      hostPid: () => Number(spawnSync('pgrep', ['-f', join(logs, 'sunshine.conf')], { encoding: 'utf8' }).stdout.trim().split('\n')[0]),
      async open(app, size, fps) {
        const name = `stream${++streams}`;
        // Our client moves its log to a file of its own
        const logged = () => readdirSync(logs).filter((file) => /-\d+\.log$/.test(file))
          .reduce((sum, file) => sum + count(readFileSync(join(logs, file), 'utf8'), 'Received first video packet'), 0);
        const before = logged();
        const client = startClient(name, ['stream', '--resolution', size, '--fps', String(fps), '--display-mode', 'windowed', '--video-codec', 'H.264',
          '--video-decoder', 'software', '--audio-on-host', '--no-vsync', '--no-frame-pacing', '--', address, app]);
        await until(`the first frame of ${size}`, 60, () => {
          if (gone(client)) throw new Error('the client stopped before the first frame');
          return logged() > before;
        });
        const id = Number(/.*Created virtual monitor \[(\d+)\]/s.exec(hostLog())?.[1]);
        const display = state().displays.find((found) => found.id === id);
        if (!display) throw new Error(`the host's monitor ${id} is not among the displays: ${JSON.stringify(state())}`);
        const paint = keep('paint', id, VIRTUAL);
        const shown = await until('the client shows the virtual monitor', 20, async () => {
          const found = color('window', client.pid);
          return near(found, VIRTUAL) && found;
        }).catch(() => null);
        console.log(`${name}:`, { asked: `${size}@${fps}`, ...display, shown });
        problems.push(...modeProblems(display, { size, fps }).map((problem) => `${name}: ${problem}`));
        if (!shown) problems.push(`${name}: the client does not show the virtual monitor`);
        if (!display.main) problems.push(`${name}: the virtual monitor is not the main one`);
        return { client, id, end: () => drop(paint) };
      },
      closeApp: () => api('POST', 'apps/close', {}),
    };
  };
  const goes = async (what, seconds = 30) => {
    const start = Date.now();
    const now = await until(`${what}: the virtual monitor goes away`, seconds, () => only(state()))
      .catch((error) => { problems.push(error.message); return null; });
    console.log(`${what}:`, now ? `gone after ${(Date.now() - start) / 1000} s` : 'still there', state());
  };

  const tests = {
    modes: () => rig({}, async (rigged) => {
      const { open, hostPid } = runs(rigged);
      let session = await open(ENTRY, '1600x900', 60);
      const { id } = session;
      session.end();
      session = await open(ENTRY, '1600x900', 60);
      if (session.id !== id || state().displays.length !== 2) problems.push('opening the virtual monitor again made another one');
      session.client.kill(); // it closes the stream first
      await goes('the client left');
      session.end();
      session = await open(ENTRY, '2560x1440', 120);
      session.client.kill('SIGKILL');
      await goes('the client died');
      session.end();
      session = await open(ENTRY, '3024x1964', 60);
      process.kill(hostPid(), 'SIGKILL');
      await goes('the host was killed');
      session.end();
    }),
    sizes: async () => { // TEMPORARY
      for (const [size, fps] of [['1600x900', 30], ['3840x2160', 60], ['3200x1800', 60], ['3440x1440', 60], ['3840x2160', 30]]) {
        await rig({}, async (rigged) => {
          const { open, hostPid } = runs(rigged);
          const start = Date.now();
          const session = await Promise.race([open(ENTRY, size, fps), sleep(25_000)]).catch((error) => console.log(error.message));
          console.log(`SIZE ${size}@${fps}: ${session ? 'works' : 'fails'} after ${(Date.now() - start) / 1000} s`);
          const pid = hostPid();
          process.kill(pid, 'SIGTERM');
          await sleep(4500);
          if (hostPid()) {
            const text = spawnSync('sample', [String(pid), '1'], { encoding: 'utf8', maxBuffer: 1e8 }).stdout;
            const threads = text.split(/\n(?= +\d+ Thread_)/).filter((thread) => /main-thread|MacVirtual|virtual_display|http/.test(thread));
            console.log(threads.map((thread) => thread.split('\n').slice(0, 26).map((line) => line.replace(/ +[+!:| ]*\d+ /, ' ').slice(0, 130)).join('\n')).join('\n'));
          }
        }).catch((error) => console.log(error.message));
      }
    },
    quit: () => rig({}, async (rigged) => {
      const { open, hostPid } = runs(rigged);
      const session = await open(ENTRY, '1600x900', 60);
      const pid = hostPid();
      const start = Date.now();
      process.kill(pid, 'SIGTERM');
      await until('the host quits', 20, () => spawnSync('kill', ['-0', pid]).status !== 0).catch((error) => problems.push(error.message));
      console.log(`quit after ${(Date.now() - start) / 1000} s`);
      if (Date.now() - start > 8000 || rigged.hostLog().includes('Fatal')) problems.push('the host did not quit by itself');
      await goes('the host quit');
      session.end();
    }),
    headless: () => rig({}, async (rigged) => {
      const { open, closeApp } = runs(rigged);
      const off = keep('disable', physical.id);
      await sleep(3000);
      console.log('disconnected:', state());
      const session = await open('Desktop', '1920x1200', 60);
      console.log('streaming:', state());
      await closeApp();
      await sleep(8000);
      console.log('after:', state());
      session.end();
      drop(off);
      await sleep(3000);
      console.log('connected again:', state());
    }),
    privacy: () => rig({ privacy_mode: 'enabled' }, async (rigged) => {
      const { open, closeApp, hostPid } = runs(rigged);
      const red = keep('paint', physical.id, PHYSICAL);
      await sleep(2000);
      console.log('screen before:', color('display', physical.id));
      for (const [what, stop] of [['the stream ended', closeApp], ['the host was killed', () => process.kill(hostPid(), 'SIGKILL')]]) {
        const session = await open('Desktop', '1600x900', 60);
        const dark = state().displays.find(({ id }) => id === physical.id);
        const black = color('display', physical.id);
        console.log('privacy:', { dark, black });
        if (!dark?.captured || !near(black, '000000')) problems.push(`privacy: the screen is on: ${JSON.stringify({ dark, black })}`);
        await stop();
        await goes(what);
        session.end();
        await until(`${what}: the screen comes back`, 15, async () => !state().displays[0].captured && near(color('display', physical.id), PHYSICAL))
          .catch((error) => problems.push(error.message));
        console.log('screen after:', state(), color('display', physical.id));
      }
      drop(red);
    }),
    lock: () => rig({ privacy_mode: 'enabled', lock_on_disconnect: 'enabled' }, async (rigged) => {
      const { open, closeApp, hostPid } = runs(rigged);
      const red = keep('paint', physical.id, PHYSICAL);
      const session = await open('Desktop', '1600x900', 60);
      await closeApp();
      const order = [];
      await until('the Mac locks and its screen comes back', 30, async () => {
        const { locked, displays } = state();
        const seen = near(color('display', physical.id), PHYSICAL) ? 'desktop shown' : 'desktop hidden';
        order.push(`${locked ? 'locked' : 'open'}, ${displays.find(({ id }) => id === physical.id)?.captured ? 'dark' : 'lit'}, ${seen}`);
        return order.at(-1).startsWith('locked, lit');
      }).catch((error) => problems.push(error.message));
      console.log('lock:', order.filter((step, i) => step !== order[i - 1]));
      if (order.some((step) => step.endsWith('shown'))) problems.push('the desktop was visible before the Mac locked');
      console.log('locked screen:', color('display', physical.id));
      session.end();
      await sleep(5000);
      console.log('locked, later:', state());
      process.kill(hostPid(), 'SIGKILL');
      await sleep(5000);
      console.log('locked, host gone:', state());
      drop(red);
    }),
  };

  try {
    for (const name of positionals.length ? positionals : Object.keys(tests)) {
      console.log(`== ${name}`);
      await tests[name]().catch((error) => problems.push(`${name}: ${error.message}`));
      for (const child of helpers) drop(child);
    }
  } finally {
    for (const child of helpers) drop(child);
    rmSync(dir, { recursive: true, force: true });
  }
  if (problems.length) throw new Error(`\n${problems.join('\n')}`);
  console.log('PASS');
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  main().catch((error) => {
    console.error(`FAIL: ${error.message}`);
    process.exitCode = 1;
  });
}
