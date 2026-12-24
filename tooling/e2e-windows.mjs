// What a person does with the client's windows, one per monitor of the host, unattended, on one Linux machine:
//   DISPLAY=:9 WAYLAND_DISPLAY=wayland-1 node tooling/e2e-windows.mjs --host /usr/bin/sunshine --client <AppImage>
// Opens both monitors with one click in the app, moves mouse and keyboard between their windows, listens to which one
// plays, moves, closes and reopens them, unplugs the client's second monitor, and uses the menu over the stream.
// The host's screen is a sway session with two 1280x720 monitors, each of its own color (MONITORS). The client's is an X
// server of its own, with openbox and two 1920x1080 monitors side by side, DUMMY0 and DUMMY1. PulseAudio plays a tone of
// 400 Hz into `speakers`, and has another sink as the default. .github/workflows/ci.yaml sets all that up.
// On Windows, only what differs there: a window comes back where it was on the last screen, which gets another scaling than
// the others, and on another one when that screen is gone. It adds two screens to the only one of the machine, with our virtual
// display driver, which must be installed. It needs an administrator, and a machine that nobody is using.
import { execFileSync, spawn, spawnSync } from 'node:child_process';
import { readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { setTimeout as sleep } from 'node:timers/promises';
import { fileURLToPath } from 'node:url';
import { isDeepStrictEqual, parseArgs } from 'node:util';
import { received as pointer } from './e2e-android-gestures.mjs';
import { received as keyboard } from './e2e-android-keyboard.mjs';
import { press, record, toneReport } from './e2e-microphone.mjs';
import { monitors, pinnedSessions } from './e2e-sessions.mjs';
import { settingsFile, stream, until } from './e2e-stream.mjs';

const brand = JSON.parse(readFileSync(new URL('../packaging/brand.json', import.meta.url), 'utf8'));
const MONITORS = { 1: { left: 0, color: 'c06020' }, 2: { left: 1280, color: '2060c0' } }; // of the host
const SCREEN = { width: 1920, height: 1080 }; // of the client, twice
const PROBE = { width: 320, height: 180 }; // of the window in the middle of each monitor that shows what arrives there
const MENU = 'ctrl+alt+shift+o';

const SETTINGS = {
  width: 1280, height: 720, fps: 30, bitrate: 20000, hostaudio: true, videocfg: 1 /* H.264 */, videodec: 2 /* software */,
  windowmode: 2 /* windowed */, confwarnings: false, contactinternet: false, checkforupdates: false,
};

const run = (command, ...args) => execFileSync(command, args, { encoding: 'utf8' });

// The client's settings with others, in the text of its file.
export function withSettings(ini, settings) {
  const rest = ini.split('\n').filter((line) => !Object.keys(settings).includes(line.split('=')[0]));
  rest.splice(rest.indexOf('[General]') + 1, 0, ...Object.entries(settings).map(([key, value]) => `${key}=${value}`));
  return rest.join('\n');
}

// The windows of streams in what `xwininfo -root -tree` prints: [{ id, monitor }].
export const streamWindows = (tree) => [...tree.matchAll(new RegExp(`(0x[0-9a-f]+) "Monitor (\\d+)\\b[^"]* - ${brand.name}`, 'g'))]
  .map(([, id, monitor]) => ({ id, monitor: Number(monitor) }));

// The place of a window's content on the screen, from what `xwininfo -id` prints.
export function geometry(info) {
  const number = (label) => Number(new RegExp(`${label}: +(-?\\d+)`).exec(info)?.[1]);
  return { x: number('Absolute upper-left X'), y: number('Absolute upper-left Y'), width: number('Width'), height: number('Height') };
}

// Which of the client's monitors shows the whole window, or null
export function screenOf({ x, y, width, height }) {
  const screen = Math.floor(x / SCREEN.width);
  return x >= 0 && y >= 0 && y + height <= SCREEN.height && x + width <= (screen + 1) * SCREEN.width ? screen : null;
}

// The color of a point in a picture that `xwd` took, as red, green and blue.
export function colorAt(xwd, x, y) {
  const field = (index) => xwd.readUInt32BE(index * 4);
  const [headerSize, bitsPerPixel, bytesPerLine, colors] = [0, 11, 12, 19].map(field);
  const start = headerSize + colors * 12 + y * bytesPerLine + (x * bitsPerPixel) / 8;
  return [...xwd.subarray(start, start + 3)].reverse();
}

const isColor = (found, wanted) => found.every((value, i) => Math.abs(value - parseInt(wanted.slice(i * 2, i * 2 + 2), 16)) < 24);

// A look at the whole screen fails when a window closes meanwhile
function look(command, ...args) {
  for (let tries = 0; tries < 20; tries++) {
    const { status, stdout } = spawnSync(command, args, { maxBuffer: 2 ** 26 });
    if (status === 0) return stdout;
  }
  throw new Error(`${command} fails`);
}
const tree = () => look('xwininfo', '-root', '-tree').toString();
const windows = () => streamWindows(tree());
const place = (id) => geometry(run('xwininfo', '-id', id));

// The mouse as slow as a hand: in one jump, the window that it leaves may report its edge after the other its position
const click = (x, y, seconds = '0.1') => run('xdotool', 'mousemove', x - 30, y, 'sleep', '0.1', 'mousemove', x, y, 'sleep', '0.1', 'mousedown', '1', 'sleep', seconds, 'mouseup', '1');

// A window in the middle of a monitor of the host, which tells the input that arrives there
async function startProbe(probes, monitor) {
  const probe = probes[monitor] = { log: '' };
  probe.child = spawn('stdbuf', ['-oL', 'wev'], { stdio: ['ignore', 'pipe', 'inherit'] });
  probe.child.on('error', (error) => { probe.log = `wev: ${error.message}`; });
  probe.child.stdout.on('data', (part) => { probe.log += part; });
  await until('wev runs', 20, () => probe.log.includes('xdg_toplevel'));
  const { left } = MONITORS[monitor];
  // Sway knows the window a moment after wev does
  await until('sway places wev', 10, () => spawnSync('swaymsg', [`[pid=${probe.child.pid}] floating enable, border none, resize set ${PROBE.width} ${PROBE.height}, `
    + `move absolute position ${left + (1280 - PROBE.width) / 2} ${(720 - PROBE.height) / 2}`]).status === 0);
}

async function useWindows({ dir, startClient, hostLog, gone }, probes) {
  const settings = join(dir, settingsFile(brand, process.platform));
  writeFileSync(settings, withSettings(readFileSync(settings, 'utf8'), SETTINGS));
  for (const monitor of [1, 2]) await startProbe(probes, monitor);

  const opened = async (what, monitors) => {
    const found = await until(what, 40, () => {
      const all = windows();
      return isDeepStrictEqual(all.map(({ monitor }) => monitor).sort(), monitors) && all;
    });
    // The window shows its monitor: the picture, not only the title
    return Object.fromEntries(await Promise.all(found.map(async ({ monitor }) => {
      let color, id;
      await until('the picture', 20, () => {
        // SDL replaces the window when the renderer starts
        id = windows().find((window) => window.monitor === monitor)?.id;
        const at = id && spawnSync('xwininfo', ['-id', id], { encoding: 'utf8' });
        if (at?.status !== 0) return false;
        const { x, y } = geometry(at.stdout);
        color = colorAt(look('xwd', '-silent', '-root'), x + 100, y + 100);
        return isColor(color, MONITORS[monitor].color) && windows().some((window) => window.id === id);
      }).catch((error) => { throw new Error(`${error.message} of monitor ${monitor}: its window shows ${color}`); });
      return [monitor, id];
    })));
  };
  const closed = (id) => until('the window closes', 20, () => !windows().some((window) => window.id === id));
  const quit = async (id) => {
    await press(id, MENU, 'Up', 'Return'); // the last item
    await closed(id);
  };

  // What arrives on each monitor of the host after a click in the middle of a window and a key
  const use = async (monitor, id) => {
    for (const probe of Object.values(probes)) probe.log = '';
    const { x, y, width, height } = place(id);
    const packets = () => hostLog().split('--begin mouse button packet--').length;
    const before = packets();
    click(x + width / 2, y + height / 2, '0'); // shorter than the window manager's answer, which SDL3 makes two clicks of
    await sleep(500);
    run('xdotool', 'key', 'a');
    await sleep(1000);
    const got = Object.fromEntries(Object.entries(probes).map(([name, { log }]) => [name, { ...pointer(log), keys: keyboard(log).pressed }]));
    console.log(`input in the window of monitor ${monitor}:`, JSON.stringify(got));
    // Not what wev shows: the host's desktop makes one click of two that follow each other this fast
    const sent = packets() - before;
    if (sent !== 2) throw new Error(`the client sent ${sent} mouse button events for one click`);
    const { at, buttons, keys } = got[monitor];
    const other = got[3 - monitor];
    // wev repeats an event for each virtual mouse of the host; a second click would come after the releases
    if (!(Math.hypot(at?.x - PROBE.width / 2, at?.y - PROBE.height / 2) < 4) || !/^(\+272 )+(-272 ?)+$/.test(buttons) || !keys.includes('a')) {
      throw new Error(`the click or the key did not arrive on monitor ${monitor}`);
    }
    if (other.buttons || other.keys) throw new Error(`input for monitor ${monitor} arrived on the other one`);
  };

  // The windows that play the host's sound
  const playing = (open) => {
    const streams = JSON.parse(run('pactl', '--format=json', 'list', 'sink-inputs'));
    return Object.entries(open).filter(([, id]) => {
      const pid = run('xdotool', 'getwindowpid', id).trim();
      const own = streams.filter(({ properties }) => properties['application.process.id'] === pid);
      if (own.length !== 1) throw new Error(`a window has ${own.length} audio streams`);
      return toneReport(record(`--monitor-stream=${own[0].index}`, 2)[0]).amplitude > 0.05;
    }).map(([monitor]) => Number(monitor));
  };

  const lists = () => hostLog().split('DESTINATION :: /applist').length;
  const listed = lists();
  const gui = startClient('gui', []);
  const app = await until('the app opens', 30, () => new RegExp(`(0x[0-9a-f]+) "${brand.name}".* 1280x600`).exec(tree())?.[1]);
  const inApp = (x, y) => {
    run('xdotool', 'windowactivate', '--sync', app);
    const origin = place(app);
    click(origin.x + x, origin.y + y);
  };
  const POINTS = { host: [160, 240], all: [60, 104] }; // main.qml, PcView.qml and AppView.qml fix these
  const tile = (monitor) => [120 + 230 * monitor, 290]; // after *Desktop*

  await until('the app finds the host online', 60, () => lists() > listed);
  await sleep(1000);
  inApp(...POINTS.host);
  await sleep(2000);
  inApp(...POINTS.all);
  let open = await opened('one click opens both monitors', [1, 2]);
  const first = { 1: place(open[1]), 2: place(open[2]) };
  console.log('opened with one click:', first);
  const centered = { y: (SCREEN.height - 720) / 2, width: 1280, height: 720 };
  if (!isDeepStrictEqual(first, { 1: { x: 320, ...centered }, 2: { x: SCREEN.width + 320, ...centered } })) {
    throw new Error('the windows are not in the middle of the monitor of their number');
  }
  const devices = new Set(pinnedSessions(hostLog()).map(({ device }) => device));
  if (devices.size !== 2) throw new Error(`the host pinned these monitors: ${[...devices]}`);

  await use(1, open[1]);
  await use(2, open[2]);
  await use(1, open[1]);

  const [player, ...others] = playing(open);
  console.log('plays the sound:', player, others);
  if (!player || others.length) throw new Error('the sound does not play exactly once');
  const other = 3 - player;
  await quit(open[player]);
  await until('the other window takes over the sound', 10, () => playing({ [other]: open[other] }).length);
  console.log('the sound moved to the window of monitor', other);

  // Both to places that no default would choose, on the monitor of the other
  const moveAndQuit = async (id, x, y, width, height) => {
    run('xdotool', 'windowsize', '--sync', id, width, height);
    run('xdotool', 'windowmove', '--sync', id, x, y);
    await sleep(1000);
    const left = place(id);
    await quit(id);
    return left;
  };
  const reopen = async (monitor) => {
    inApp(...tile(monitor));
    return (await opened(`a click opens monitor ${monitor}`, [monitor]))[monitor];
  };
  const targets = { 1: [2300, 200, 960, 540], 2: [150, 120, 1100, 620] };
  let id = open[other];
  for (const monitor of [other, player]) {
    id ??= await reopen(monitor);
    const left = await moveAndQuit(id, ...targets[monitor]);
    if (screenOf(left) !== 2 - monitor) throw new Error(`could not move the window: ${JSON.stringify(left)}`);
    id = await reopen(monitor);
    const back = place(id);
    console.log(`monitor ${monitor}, closed at`, left, 'reopened at', back);
    if (!isDeepStrictEqual(back, left)) throw new Error(`the window of monitor ${monitor} came back elsewhere`);
    await quit(id);
    id = null;
  }

  run('xrandr', '--output', 'DUMMY1', '--off');
  id = await reopen(1);
  console.log('its monitor gone, reopened at', place(id));
  if (screenOf(place(id)) !== 0) throw new Error('the window opened where no monitor is');
  run('xrandr', '--output', 'DUMMY1', '--mode', '1920x1080', '--right-of', 'DUMMY0');

  await press(id, MENU, 'Return', 'Down', 'Return');
  open = await opened('the menu switches to monitor 2', [2]);
  const bitrates = () => [...hostLog().matchAll(/Client configured bitrate is (\d+)/g)].map(([, kbps]) => Number(kbps));
  const before = bitrates();
  await press(open[2], MENU, 'Down', 'Return', 'Return'); // *Quality*, and its first item
  await closed(open[2]);
  await until('the menu changes the quality', 30, () => bitrates().length > before.length);
  open = await opened('the stream comes back', [2]);
  console.log('quality:', before.at(-1), 'to', bitrates().at(-1));
  if (!(bitrates().at(-1) < before.at(-1))) throw new Error('the quality is not lower');
  await use(2, open[2]);
  await quit(open[2]);
  await until('the host ends the last stream', 20, () => hostLog().split('CLIENT CONNECTED').length === hostLog().split('CLIENT DISCONNECTED').length);
  if (gone(gui)) throw new Error('the app closed');
}

const inside = (window, { x, y, width, height }) => window.x >= x && window.y >= y && window.x + window.width <= x + width && window.y + window.height <= y + height;

async function useWindowsScreens({ dir, address, startClient, gone }) {
  const script = (name, ...args) => execFileSync('powershell', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', fileURLToPath(new URL(name, import.meta.url)), ...args], { encoding: 'utf8' });
  const look = (...args) => JSON.parse(script('window-hidden.ps1', ...args.map(String)));
  // Now, because the host removes virtual screens when it starts
  const setScreens = async (count) => {
    look('-Virtual', count);
    return until('Windows has the screens', 30, () => {
      const { screens } = look();
      return screens.length === count + 1 && screens;
    });
  };
  await setScreens(2);
  const { screens } = look('-Scale');
  console.log('screens:', screens);
  const last = screens.at(-1);
  if (last.scale === screens[0].scale) throw new Error('the last screen has no scaling of its own');

  const listing = startClient('list', ['list', address, '--csv']);
  await until('the client lists the apps', 60, () => gone(listing));
  const [monitor] = monitors(readFileSync(join(dir, 'list.out'), 'utf8'));
  const open = async () => {
    const launcher = startClient('window', [
      'stream', '--resolution', '1280x720', '--fps', '30', '--display-mode', 'windowed', '--video-codec', 'H.264', '--video-decoder', 'software', '--audio-on-host', '--', address, monitor.id,
    ]);
    const window = await until('the window', 60, () => {
      if (gone(launcher)) throw new Error('the client stopped');
      return look('-Program', launcher.pid).window;
    });
    await sleep(3000);
    return { launcher, window: look('-Program', launcher.pid).window ?? window };
  };
  const close = async (launcher) => {
    script('close-hidden.ps1', String(launcher.pid));
    await until('the client ends', 30, () => gone(launcher));
  };

  const first = await open();
  console.log('first opened at', first.window);
  if (!inside(first.window, screens[0])) throw new Error('the window of the first monitor is not on the first screen');
  const left = look('-Program', first.launcher.pid, '-X', last.x + 90, '-Y', last.y + 70, '-Width', 1000, '-Height', 540).window;
  await sleep(2000);
  const settled = look('-Program', first.launcher.pid).window;
  await close(first.launcher);
  const second = await open();
  console.log('moved to', left, 'settled at', settled, 'reopened at', second.window);
  await close(second.launcher);
  if (!inside(settled, last)) throw new Error('could not move the window to the last screen');
  if (!isDeepStrictEqual(second.window, settled)) throw new Error('the window came back elsewhere');

  const rest = await setScreens(1);
  const third = await open();
  console.log('its screen gone, reopened at', third.window, 'of', rest);
  await close(third.launcher);
  if (!rest.some((screen) => inside(third.window, screen))) throw new Error('the window opened where no screen is');
  await setScreens(0);
}

async function main() {
  const { values } = parseArgs({ options: { host: { type: 'string' }, client: { type: 'string' } } });
  if (process.platform === 'win32') {
    await stream({ ...values, encoder: 'software', run: useWindowsScreens });
    console.log('PASS');
    return;
  }
  await stream({
    ...values,
    encoder: 'software',
    hostSettings: { keyboard: 'enabled', mouse: 'enabled', audio_sink: 'speakers' },
    clientEnv: { SDL_AUDIODRIVER: 'pulseaudio', WAYLAND_DISPLAY: undefined, XDG_SESSION_TYPE: undefined },
    run: async (rig) => {
      const probes = {};
      try {
        await useWindows(rig, probes);
      } catch (error) {
        spawnSync('xwd', ['-silent', '-root', '-out', join(rig.dir, 'screen.xwd')]);
        throw error;
      } finally {
        for (const { child } of Object.values(probes)) child.kill();
      }
    },
  });
  console.log('PASS');
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  main().catch((error) => {
    console.error(`FAIL: ${error.message}`);
    process.exitCode = 1;
  });
}
