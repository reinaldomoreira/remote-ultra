// Virtual monitors, privacy mode and the clipboard of a KDE Plasma host, streamed for real and unattended, on top of
// e2e-stream.mjs. Only on a machine for tests: it adds a monitor to the kernel (vkms), and reads and moves real pointers.
//   tooling/kde-session.sh <dir>
//   DISPLAY=<X server for the client, larger than 1280x720> node tooling/e2e-kde.mjs --session <dir> --host <sunshine> --client <AppRun>
// .github/workflows/ci.yaml prepares the rest. Needs xdotool, xwininfo, xwd and xclip. The monitor of the machine is the one of
// vkms, whose state the kernel tells, so a dark one is really off. The host is the installed one, without a capture setting:
// it captures that monitor through KMS and its own through KWin. Not tested: a GPU, HDR, real monitors.
import { spawn, spawnSync } from 'node:child_process';
import { readFileSync, realpathSync, writeFileSync } from 'node:fs';
import { basename, dirname, join, resolve } from 'node:path';
import { setTimeout as sleep } from 'node:timers/promises';
import { fileURLToPath } from 'node:url';
import { parseArgs } from 'node:util';
import { count, sentFrames } from './e2e-sessions.mjs';
import { stream, until } from './e2e-stream.mjs';

// Unlike the machine's monitor (1024x768 at 60 Hz) and KWin's start value (60 Hz)
const MODE = { width: 1280, height: 720, hz: 75 };
// The backgrounds that kde-session.sh gives the machine's monitor and every other
const MACHINE_COLOR = 'c06020';
const OUR_COLOR = '2060c0';
const POINTS = [[0.25, 0.25], [0.9, 0.2], [0.5, 0.75]];
const { name: CLIENT_NAME } = JSON.parse(readFileSync(new URL('../packaging/brand.json', import.meta.url), 'utf8'));

// The monitors that are on, from what KWin tells about itself: { [name]: { x, y, width, height, hz } }.
// Not from kscreen-doctor: the host relies on that one.
export function monitorsOn(support) {
  return Object.fromEntries(support.replaceAll('\\n', '\n').split(/^Screen \d+:$/m).slice(1).flatMap((text) => {
    const field = (label) => new RegExp(`^${label}: (.*)$`, 'm').exec(text)?.[1];
    if (field('Enabled') !== '1') return [];
    const [x, y, width, height] = field('Geometry').split(/[,x]/).map(Number);
    return [[field('Name'), { x, y, width, height, hz: Number(field('Refresh Rate')) / 1000 }]];
  }));
}

const isOurs = (name) => name.startsWith('Virtual-remote-ultra-');

// The color of a pixel in what `xwd` writes, as hex
export function pixel(xwd, x, y) {
  const field = (index) => xwd.readUInt32BE(index * 4);
  if (field(7) !== 0) throw new Error('expected pixels with the low byte first');
  return xwd.readUIntLE(field(0) + field(19) * 12 + y * field(12) + (x * field(11)) / 8, 3).toString(16).padStart(6, '0');
}

// Whether two colors look the same: the video changes them a little
export const alike = (a, b) => [0, 2, 4].every((i) => Math.abs(parseInt(a.slice(i, i + 2), 16) - parseInt(b.slice(i, i + 2), 16)) <= 24);

function run(program, args, options) {
  const { status, stdout, stderr, error } = spawnSync(program, args, { encoding: 'utf8', timeout: 30_000, maxBuffer: 2 ** 26, ...options });
  if (status !== 0) throw new Error(`${program} ${args.join(' ')}: ${error ?? (stderr || stdout)}`);
  return stdout;
}

// The Plasma session: `tool` runs a command inside it
function plasma(dir) {
  const tool = (name, args, options) => run(join(dir, 'bin', name), args, options);
  const connector = realpathSync(join(dir, 'connector'));
  const script = (path, method, ...args) => tool('gdbus', ['call', '--session', '-d', 'org.kde.KWin', '-o', path, '-m', method, ...args]);
  // KWin tells its log where the pointer is
  writeFileSync(join(dir, 'pointer.js'), 'workspace.cursorPosChanged.connect(() => console.log("pointer", workspace.cursorPos.x, workspace.cursorPos.y));\n');
  const [id] = /\d+/.exec(script('/Scripting', 'org.kde.kwin.Scripting.loadScript', join(dir, 'pointer.js'), 'pointer'));
  script(`/Scripting/Script${id}`, 'org.kde.kwin.Script.run');
  return {
    dir,
    tool,
    physical: basename(connector).replace(/^card\d+-/, ''),
    on: () => monitorsOn(script('/KWin', 'org.kde.KWin.supportInformation')),
    lit: () => readFileSync(join(connector, 'enabled'), 'utf8').trim() === 'enabled',
    plug: (status) => {
      run('sudo', ['tee', join(connector, 'status')], { input: status });
      run('sudo', ['udevadm', 'trigger', '--action=change', dirname(connector)]); // the kernel tells nobody by itself
    },
    pointer: () => [...readFileSync(join(dir, 'kwin.log'), 'utf8').matchAll(/pointer (-?\d+) (-?\d+)/g)].at(-1)?.slice(1).map(Number),
    locked: () => script('/org/freedesktop/ScreenSaver', 'org.freedesktop.ScreenSaver.GetActive').includes('true'),
  };
}

// What the tests share. `checks` collects what is wrong.
function tools(rig, session, checks) {
  const { dir, address, startClient, gone, hostLog } = rig;
  const output = (name) => readFileSync(join(dir, `${name}.out`), 'utf8');
  const ours = () => Object.entries(session.on()).find(([name]) => isOurs(name))?.[1];
  const check = (ok, problem) => {
    console.log(ok ? 'ok:' : 'WRONG:', problem);
    if (!ok) checks.push(problem);
  };
  const window = () => {
    // Ends in WxH, the place in its parent and the one on the screen
    const line = new RegExp(` (0x[0-9a-f]+) "[^"]* - ${CLIENT_NAME}".* (\\d+)x(\\d+)\\S+ +\\+(-?\\d+)\\+(-?\\d+)$`, 'm').exec(run('xwininfo', ['-root', '-tree']));
    if (!line) return null;
    const [width, height, x, y] = line.slice(2).map(Number);
    return { id: line[1], x, y, width, height };
  };
  return {
    ours,
    check,
    async open(name, app) {
      const launcher = startClient(name, [
        'stream', '--resolution', `${MODE.width}x${MODE.height}`, '--fps', String(MODE.hz), '--display-mode', 'windowed', '--video-codec', 'H.264',
        '--video-decoder', 'software', '--audio-on-host', '--no-vsync', '--no-frame-pacing', '--absolute-mouse', '--', address, app,
      ]);
      await until(`the first frame of ${name}`, 60, () => {
        if (gone(launcher)) throw new Error(`${name} stopped before the first frame`);
        return output(name).includes('Received first video packet') && window();
      });
      return launcher;
    },
    // The app that opens a virtual monitor
    async virtualApp() {
      const listing = startClient('list', ['list', address, '--csv']);
      await until('the client lists the apps', 60, () => gone(listing));
      const app = /^"Virtual monitor",(\d+)/m.exec(output('list'))?.[1];
      if (!app) throw new Error(`no virtual monitor to open: ${output('list')}`);
      return app;
    },
    // As a user does: the client's shortcut that ends a stream
    async close(launcher) {
      run('xdotool', ['windowfocus', window().id]);
      run('xdotool', ['key', 'ctrl+alt+shift+q']);
      await until('the client ends', 40, () => gone(launcher));
    },
    monitorGone: (why) => until(`the virtual monitor goes after ${why}`, 40, () => !ours()),
    // The window on top shows the background of our monitor, or of the machine's
    async picture(when, wanted = OUR_COLOR) {
      let color = '000000';
      await until('the picture', 15, () => {
        const shown = window();
        if (!shown) return false; // the client opens it anew while it starts
        const { x, y, width, height } = shown;
        color = pixel(run('xwd', ['-root', '-silent'], { encoding: 'buffer' }), x + (width >> 1), y + (height >> 3));
        return alike(color, wanted);
      }).catch(({ message }) => console.log(message));
      check(alike(color, wanted), `${when}: the stream shows ${wanted === OUR_COLOR ? 'the virtual' : "the machine's"} monitor (${color})`);
    },
    // The client's pointer lands on the same spot of our monitor
    async pointer(when) {
      const { id, x, y, width, height } = window();
      run('xdotool', ['windowfocus', id]);
      const at = ours();
      for (const [across, down] of POINTS) {
        const wanted = [at.x + across * at.width, at.y + down * at.height];
        run('xdotool', ['mousemove', String(Math.round(x + across * width)), String(Math.round(y + down * height))]);
        let found;
        await until('the pointer', 5, () => {
          found = session.pointer();
          return found?.every((value, axis) => Math.abs(value - wanted[axis]) <= 2);
        }).catch(() => {});
        check(found?.every((value, axis) => Math.abs(value - wanted[axis]) <= 2), `${when}: the pointer is at ${found}, wanted ${wanted}`);
      }
    },
    // New pictures per second, with something moving on the monitor
    async motion(when) {
      spawn(join(session.dir, 'bin/eglgears_wayland'), [], { stdio: 'ignore' });
      await sleep(3000);
      const before = hostLog().length;
      await sleep(5000);
      const frames = new Set(sentFrames(hostLog().slice(before)).filter(({ repeated }) => !repeated).map(({ seq }) => seq)).size / 5;
      run('sudo', ['pkill', '-x', 'eglgears_waylan']); // the kernel keeps 15 letters
      check(frames >= 30, `${when}: ${frames} new pictures per second reach the stream, of ${MODE.hz}`);
    },
  };
}

// The machine's monitor keeps its own way of capture, also beside a virtual one
async function bothTest(rig, session, checks) {
  const { hostLog } = rig;
  const { ours, check, virtualApp, open, close, monitorGone, picture, motion } = tools(rig, session, checks);
  const throughKms = (log) => log.includes(`Found monitor for DRM screencasting: ${session.physical}`);
  const throughKwin = (log) => log.includes('Screencasting with KWin ScreenCast');

  const start = hostLog().length;
  const desktop = await open('desktop', 'Desktop');
  check(!ours(), "the stream of the machine's monitor needs no other");
  check(throughKms(hostLog().slice(start)) && !throughKwin(hostLog()), "the machine's monitor is captured through KMS");
  await picture('alone', MACHINE_COLOR);
  await motion('alone');

  const before = hostLog().length;
  const virtual = await open('beside', await virtualApp());
  check(throughKwin(hostLog().slice(before)), 'the virtual monitor is captured through KWin');
  await picture('beside the other stream');
  await close(virtual);
  await monitorGone('the second stream');
  await picture('after the second stream', MACHINE_COLOR);
  await motion('after the second stream');
  await close(desktop);
}

async function virtualTest(rig, session, checks) {
  const { hostLog } = rig;
  const { ours, check, virtualApp, open, close, monitorGone, picture, pointer, motion } = tools(rig, session, checks);
  const before = session.on();
  check(before[session.physical] && Object.keys(before).length === 1, `only the machine's monitor at the start: ${JSON.stringify(before)}`);

  const app = await virtualApp();

  const first = await open('virtual', app);
  const during = session.on();
  const monitor = ours();
  console.log('monitors:', during);
  check(monitor?.width === MODE.width && monitor.height === MODE.height && Math.abs(monitor.hz - MODE.hz) < 0.5, `the virtual monitor has the mode asked for: ${JSON.stringify(monitor)}`);
  check(session.lit() && JSON.stringify({ ...during[session.physical], x: 0 }) === JSON.stringify({ ...before[session.physical], x: 0 }), `the machine's monitor stays as it was: ${JSON.stringify(during[session.physical])}`);
  await picture('beside a monitor');
  await pointer('beside a monitor');

  const clip = (text) => run('xclip', ['-selection', 'clipboard'], { input: text, stdio: ['pipe', 'ignore', 'ignore'] });
  clip('do cliente: ação');
  let text;
  await until('the clipboard', 15, () => {
    text = spawnSync(join(session.dir, 'bin/wl-paste'), ['-n'], { encoding: 'utf8', timeout: 5000 }).stdout;
    return text === 'do cliente: ação';
  }).catch(() => {});
  check(text === 'do cliente: ação', `the client's text reaches the host: ${text}`);
  session.tool('wl-copy', ['do host: coração'], { stdio: 'ignore' });
  await until('the clipboard', 15, () => {
    text = spawnSync('xclip', ['-selection', 'clipboard', '-o'], { encoding: 'utf8', timeout: 5000 }).stdout;
    return text === 'do host: coração';
  }).catch(() => {});
  check(text === 'do host: coração', `the host's text reaches the client: ${text}`);

  session.plug('off');
  await until('the unplugged monitor goes', 15, () => !session.on()[session.physical]).catch(({ message }) => check(false, message));
  await sleep(1000);
  console.log('monitors, one unplugged:', session.on());
  await pointer('after unplugging the other monitor');
  await picture('after unplugging the other monitor');
  await motion('after unplugging the other monitor'); // a stream that froze would still show the right picture
  session.plug('detect');
  await until('the monitor returns', 15, () => session.on()[session.physical]).catch(({ message }) => check(false, message));
  await sleep(1000);
  console.log('monitors, plugged in again:', session.on());
  await pointer('after plugging the other monitor in again');
  await picture('after plugging the other monitor in again');
  await motion('after plugging the other monitor in again');

  await close(first);
  await monitorGone('the stream ends');
  check(session.lit(), "the machine's monitor is on after the stream");

  const second = await open('killed', app);
  check(ours(), 'the virtual monitor is back');
  second.kill('SIGKILL');
  await monitorGone('the client dies');
  check(count(hostLog(), 'Created virtual monitor') === 2, 'the host created two monitors');
}

async function privacyTest(rig, session, checks) {
  const { host } = rig;
  const { ours, check, open, close, monitorGone, picture, pointer, motion } = tools(rig, session, checks);
  const before = session.on();

  const first = await open('private', 'Desktop');
  console.log('monitors, privacy mode:', session.on());
  check(ours()?.hz > 70, 'the stream has a virtual monitor');
  await picture('in privacy mode');
  await pointer('in privacy mode');
  await motion('in privacy mode');
  check(!session.lit(), "the machine's monitor is dark");
  await close(first);
  await monitorGone('the private stream');
  await until('the light', 10, () => session.lit()).catch(() => {});
  check(session.lit() && JSON.stringify(session.on()) === JSON.stringify(before), `the machine's monitor is back as it was: ${JSON.stringify(session.on())}`);

  await open('crash', 'Desktop');
  check(!session.lit(), "the machine's monitor is dark again");
  host.kill('SIGKILL');
  await monitorGone('the host dies');
  await until('the light', 10, () => session.lit()).catch(() => {});
  check(session.lit() && JSON.stringify(session.on()) === JSON.stringify(before), `the machine's monitor is back after the host died: ${JSON.stringify(session.on())}`);
}

async function headlessTest(rig, session, checks) {
  const { check, ours, open, close, monitorGone, picture, pointer } = tools(rig, session, checks);
  // Only now, so that the host has already chosen how to capture it
  session.plug('off');
  await until('the monitor is unplugged', 15, () => !Object.keys(session.on()).length);
  const only = await open('headless', 'Desktop');
  const monitor = ours();
  check(monitor?.width === MODE.width && monitor.height === MODE.height && Math.abs(monitor.hz - MODE.hz) < 0.5, `without any monitor the stream gets one: ${JSON.stringify(monitor)}`);
  await picture('without any monitor');
  await pointer('without any monitor');
  check(!session.locked(), 'the session is open during the stream');
  await close(only);
  await monitorGone('the only stream');
  check(session.locked(), 'the session is locked after the stream');
}

async function main() {
  const { values: opt } = parseArgs({ options: { session: { type: 'string' }, host: { type: 'string' }, client: { type: 'string' } } });
  const dir = resolve(opt.session);
  Object.assign(process.env, {
    XDG_RUNTIME_DIR: dir, WAYLAND_DISPLAY: 'wayland-test', XDG_SESSION_TYPE: 'wayland',
    DBUS_SESSION_BUS_ADDRESS: `unix:path=${dir}/bus`, PATH: `${join(dir, 'bin')}:${process.env.PATH}`,
  });
  const session = plasma(dir);
  const checks = [];
  const test = async (name, hostSettings, run) => {
    console.log(`== ${name}`);
    await stream({
      host: opt.host,
      client: opt.client,
      encoder: 'software',
      hostSettings: { mouse: 'enabled', keyboard: 'enabled', ...hostSettings },
      clientEnv: { WAYLAND_DISPLAY: undefined, XDG_SESSION_TYPE: undefined, DBUS_SESSION_BUS_ADDRESS: undefined },
      // Thrown inside, so that a failure keeps the logs
      run: async (rig) => {
        const before = checks.length;
        await run(rig, session, checks);
        if (checks.length > before) throw new Error(checks.slice(before).join('; '));
      },
    }).catch((error) => {
      console.error(`FAIL: ${name}: ${error.message}`);
      process.exitCode = 1;
    });
  };
  // In this order: a host that crashed locks the session when it starts again, if it is asked to lock
  await test('privacy mode', { privacy_mode: 'enabled' }, privacyTest);
  await test('virtual monitor', {}, virtualTest);
  await test('both monitors', {}, bothTest);
  await test('no monitor', { lock_on_disconnect: 'enabled' }, headlessTest);
  if (!process.exitCode) console.log('PASS');
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  main().catch((error) => {
    console.error(`FAIL: ${error.message}`);
    process.exitCode = 1;
  });
}
