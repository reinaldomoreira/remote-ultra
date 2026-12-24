// Virtual monitors and privacy mode of our macOS host, in real streams on one machine, on top of e2e-stream.mjs:
//   node tooling/e2e-virtual-macos.mjs [--host <sunshine>] [--client <moonlight>] [modes] [headless] [privacy] [lock]
// modes: the virtual monitor has the client's size and rate, is what the client shows, is the same one when a client that
//   lost its stream opens it again, and goes away when the client leaves or dies and when the host is killed.
// headless: a Mac without a screen gets one, which goes away when the host quits. privacy: the screen is black during the
//   stream and comes back, also when the host is killed. lock: the Mac locks before its screen comes back.
// It covers the screens with colors, disconnects them and locks the Mac: only on a machine nobody uses. `lock` comes last,
// because nothing unlocks it. Needs the Screen Recording permission. Encodes and decodes in software.
import { spawn, spawnSync } from 'node:child_process';
import { once } from 'node:events';
import { mkdtempSync, readFileSync, readdirSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { createInterface } from 'node:readline';
import { fileURLToPath } from 'node:url';
import { parseArgs } from 'node:util';
import { count } from './e2e-sessions.mjs';
import { exitReason, stream, until } from './e2e-stream.mjs';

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

// Whether the desktop, in the color PHYSICAL, showed at any moment: [{ captured, shown, locked }]. The lock screen fades in,
// a second or more after the lock, so a mixture with that color counts too.
export function lockProblems(seen) {
  const bare = seen.filter(({ shown: [red, green, blue], locked }) => red - Math.max(green, blue) > 30 || (!locked && !near([red, green, blue], '000000')));
  return [
    ...(seen.some(({ captured, locked }) => !captured && locked) ? [] : ['lock: no picture of the screen after it was turned on, so this proves nothing']),
    ...(bare.length ? [`lock: the desktop was visible in ${bare.length} pictures, first ${JSON.stringify(bare[0])}`] : []),
  ];
}

// macos-screens.m, compiled: `ask` runs one of its commands, `keep` one that goes on until `drop` or `close` ends it.
export function openScreens() {
  const dir = mkdtempSync(join(tmpdir(), 'remote-ultra-screens-'));
  const tool = join(dir, 'screens');
  const built = spawnSync('clang', ['-fobjc-arc', '-Wno-deprecated-declarations', ...['AppKit', 'ApplicationServices', 'ScreenCaptureKit'].flatMap((name) => ['-framework', name]),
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
  const dropAll = () => { for (const child of helpers) drop(child); };
  const close = () => { dropAll(); rmSync(dir, { recursive: true, force: true }); };
  return { ask, keep, drop, dropAll, close };
}

async function main() {
  const { values: opt, positionals } = parseArgs({ allowPositionals: true, options: { host: { type: 'string' }, client: { type: 'string' } } });
  const { ask, keep, drop, dropAll, close } = openScreens();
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
    run,
  });
  const runs = (rigged) => {
    let streams = 0;
    const { address, api, startClient, hostLog, gone, dir: logs } = rigged;
    return {
      ...rigged,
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
    console.log(`${what}:`, now ? `gone after ${(Date.now() - start) / 1000} s` : state());
  };

  const paintPhysical = async () => {
    const red = keep('paint', physical.id, PHYSICAL);
    await until('the screen shows its color', 15, () => near(color('display', physical.id), PHYSICAL));
    return red;
  };

  // What a display shows from now on: [{ captured, shown, locked }]
  const watch = async (id) => {
    const child = keep('watch', id);
    const seen = [];
    const lines = createInterface({ input: child.stdout }).on('line', (line) => seen.push(JSON.parse(line)));
    const read = once(lines, 'close');
    await until('the first picture of the screen', 15, () => seen.length);
    return { seen, stop: async () => {
      drop(child);
      await read; // what it printed while this program was waiting for another
    } };
  };

  const tests = {
    modes: () => rig({}, async (rigged) => {
      const { open, killHost } = runs(rigged);
      let session = await open(ENTRY, '1600x900', 60);
      const { id } = session;
      session.client.kill('SIGKILL');
      session.end();
      session = await open(ENTRY, '1600x900', 60); // before the host noticed
      if (session.id !== id || state().displays.length !== 2) problems.push('opening the virtual monitor again made another one');
      session.client.kill(); // it closes the stream first
      await goes('the client left');
      session.end();
      session = await open(ENTRY, '2560x1440', 120);
      session.client.kill('SIGKILL');
      await goes('the client died');
      session.end();
      session = await open(ENTRY, '3024x1964', 60);
      killHost();
      await goes('the host was killed');
      session.end();
    }),
    headless: () => rig({}, async (rigged) => {
      const { open, killHost, hostLog } = runs(rigged);
      const off = keep('disable', physical.id);
      await until('the screen is disconnected', 10, () => state().displays.every(({ id }) => id !== physical.id));
      const session = await open('Desktop', '1920x1200', 60);
      const start = Date.now();
      const host = killHost('SIGTERM');
      await until('the host quits', 20, () => rigged.gone(host)).catch((error) => problems.push(error.message));
      if (host.exitCode !== 0) problems.push(`headless: the host did not quit by itself: ${exitReason(host.exitCode, host.signalCode)}`);
      console.log(`the host quit after ${(Date.now() - start) / 1000} s`);
      if (!hostLog().includes(`Virtual display ${session.id} removed.`)) problems.push('headless: the host did not remove its virtual monitor before it quit');
      session.end();
      drop(off);
      await until('the screen is connected again', 10, () => only(state()));
    }),
    privacy: () => rig({ privacy_mode: 'enabled' }, async (rigged) => {
      const { open, closeApp, killHost } = runs(rigged);
      const red = await paintPhysical();
      for (const [what, stop] of [['the stream ended', closeApp], ['the host was killed', killHost]]) {
        const session = await open('Desktop', '1600x900', 60);
        const dark = state().displays.find(({ id }) => id === physical.id);
        const black = color('display', physical.id);
        if (!dark?.captured || !near(black, '000000')) problems.push(`privacy: the screen is on: ${JSON.stringify({ dark, black })}`);
        await stop();
        await goes(what);
        session.end();
        // Not 10 s later, which is how long macOS can hold up a host that gives the screen back
        await until(`${what}: the screen comes back`, 7, () => !state().displays[0].captured && near(color('display', physical.id), PHYSICAL))
          .catch((error) => problems.push(error.message));
      }
      drop(red);
    }),
    lock: () => rig({ privacy_mode: 'enabled', lock_on_disconnect: 'enabled' }, async (rigged) => {
      const { open, closeApp, killHost, hostLog } = runs(rigged);
      const red = await paintPhysical();
      const session = await open('Desktop', '1600x900', 60);
      const watched = await watch(physical.id);
      await closeApp();
      await until('the Mac locks and its screen comes back', 30, () => {
        const { locked, displays } = state();
        return locked && !displays.find(({ id }) => id === physical.id)?.captured;
      }).catch((error) => problems.push(error.message));
      session.end();
      // Removing a monitor from a locked Mac isn't safe, so it stays until somebody unlocks it or the host is gone
      await until('the host keeps the virtual monitor of a locked Mac', 15, () => hostLog().includes(`Keeping virtual display ${session.id} `));
      if (!state().displays.some(({ id }) => id === session.id)) problems.push('lock: the virtual monitor was removed while the Mac was locked');
      const { seen, stop } = watched;
      const kept = seen.length; // The host uncovers the screen about now
      await until('more pictures of the locked Mac', 15, () => seen.length > kept + 20);
      await stop();
      console.log(`lock: ${seen.length} pictures of the screen, ${seen.filter(({ captured }) => !captured).length} of them after it was turned on`);
      problems.push(...lockProblems(seen));
      killHost();
      await goes('the host of a locked Mac was killed');
      drop(red);
    }),
  };

  try {
    for (const name of positionals.length ? positionals : Object.keys(tests)) {
      console.log(`== ${name}`);
      await tests[name]().catch((error) => problems.push(`${name}: ${error.message}`));
      dropAll();
    }
  } finally {
    close();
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
