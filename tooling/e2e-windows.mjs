// What a person does with the client's windows, one per monitor of the host, unattended, on one Linux machine:
//   DISPLAY=:9 WAYLAND_DISPLAY=wayland-1 node tooling/e2e-windows.mjs --host /usr/bin/sunshine --client <AppImage>
// Opens both monitors with one click in the app, moves mouse and keyboard between their windows, clicks after a change of
// window that the mouse did not make, listens to which one plays, moves, closes and reopens them, unplugs the client's
// second monitor, and uses the menu over the stream. Then the host's second monitor is turned on its side while it streams:
// the picture must stay upright, and a click land on what it shows.
// The host's screen is a sway session with two 1280x720 monitors, each of its own color (MONITORS). The client's is an X
// server of its own, with openbox and two 1920x1080 monitors side by side, DUMMY0 and DUMMY1. PulseAudio plays a tone of
// 400 Hz into `speakers`, and has another sink as the default. .github/workflows/ci.yaml sets all that up.
// On Windows: a window comes back where it was on the last screen, which gets another scaling than the others, and on another
// one when that screen is gone. Then the mouse and the keyboard move between the windows of two monitors, and the menu. The host
// is on the same desktop there: it does move the mouse, to a window on each of its two monitors that tells its clicks, but only
// logs the keys, which would come back to the client that sent them. The default sound card, whose sound the host streams, plays
// a tone of 400 Hz, and each client writes what it plays into a file instead of to a card: the tone must be in one of them.
// It adds two screens to the only one of the machine, with our virtual display driver, which must be installed. It needs an
// administrator, a sound card (sunshine/tests/remote_ultra/sound-cards.ps1) and a machine that nobody is using.
import { execFileSync, spawn, spawnSync } from 'node:child_process';
import { readFileSync, statSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { createInterface } from 'node:readline';
import { setTimeout as sleep } from 'node:timers/promises';
import { fileURLToPath } from 'node:url';
import { isDeepStrictEqual, parseArgs } from 'node:util';
import { received as pointer } from './e2e-android-gestures.mjs';
import { received as keyboard } from './e2e-android-keyboard.mjs';
import { events, openKeyboard, sentKeys } from './e2e-keyboard.mjs';
import { HZ, RATE, press, record, toneReport } from './e2e-microphone.mjs';
import { count, monitors, pinnedSessions } from './e2e-sessions.mjs';
import { look, settingsFile, stream, until } from './e2e-stream.mjs';

const brand = JSON.parse(readFileSync(new URL('../packaging/brand.json', import.meta.url), 'utf8'));
const MONITORS = { 1: { left: 0, color: 'c06020' }, 2: { left: 1280, color: '2060c0' } }; // of the host
const SCREEN = { width: 1920, height: 1080 }; // of the client, twice
const PROBE = { width: 320, height: 180 }; // of the window in the middle of each monitor that shows what arrives there
const MENU = 'ctrl+alt+shift+o';
// Where to click in the app: main.qml, PcView.qml and AppView.qml fix these
export const POINTS = { host: [160, 240], all: [60, 104] };
export const tile = (monitor, y = 290) => [120 + 230 * monitor, y]; // after *Desktop*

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

// Where a window of 1280x720 shows a point of a host's 1280x720 monitor that is turned on its side: upright, in the middle.
export const onItsSide = ({ x, y, width, height }, [left, top]) => [
  Math.round(x + width / 2 + (left - 360) * (720 / 1280)),
  Math.round(y + height / 2 + (top - 640) * (720 / 1280)),
];

const isColor = (found, wanted) => found.every((value, i) => Math.abs(value - parseInt(wanted.slice(i * 2, i * 2 + 2), 16)) < 24);

// The bitrates that the clients asked for, in kbps
const bitrates = (log) => [...log.matchAll(/Client configured bitrate is (\d+)/g)].map(([, kbps]) => Number(kbps));

// Why a click in the middle of the window of monitor 1 or 2 and the key A did not go there and only there, as messages.
// `clicks`: what click-probe.ps1 told of each monitor; `buttons` and `keys`: what the host received.
export function inputProblems(monitor, { clicks, buttons, keys }) {
  const out = [];
  if (buttons !== 2) out.push(`the client sent ${buttons} mouse button events for one click`);
  if (keys !== '41/0 -41/0') out.push(`the client sent these keys for one A: ${keys || 'none'}`);
  const [first, second, ...more] = clicks[monitor];
  if (!first?.down || !second?.up || more.length || Math.hypot(first.down[0] - PROBE.width / 2, first.down[1] - PROBE.height / 2) >= 4) {
    out.push(`the click did not arrive in the middle of monitor ${monitor}`);
  }
  if (clicks[3 - monitor].length) out.push(`the click for monitor ${monitor} arrived on the other one`);
  return out;
}

// A second of the tone as a WAV file: mono, 16 bits, a fifth of full scale
export function toneFile() {
  const file = Buffer.alloc(44 + RATE * 2);
  file.write('RIFF');
  file.writeUInt32LE(file.length - 8, 4);
  file.write('WAVEfmt ', 8);
  file.writeUInt32LE(16, 16);
  file.writeUInt16LE(1, 20); // PCM
  file.writeUInt16LE(1, 22);
  file.writeUInt32LE(RATE, 24);
  file.writeUInt32LE(RATE * 2, 28);
  file.writeUInt16LE(2, 32);
  file.writeUInt16LE(16, 34);
  file.write('data', 36);
  file.writeUInt32LE(RATE * 2, 40);
  for (let i = 0; i < RATE; i++) file.writeInt16LE(Math.round(6553 * Math.sin((2 * Math.PI * HZ * i) / RATE)), 44 + i * 2);
  return file;
}

const tree = () => look('xwininfo', '-root', '-tree').toString();
const windows = () => streamWindows(tree());
const place = (id) => geometry(run('xwininfo', '-id', id));

// The mouse as slow as a hand: in one jump, the window that it leaves may report its edge after the other its position
const click = (x, y, seconds = '0.1') => run('xdotool', 'mousemove', x - 30, y, 'sleep', '0.1', 'mousemove', x, y, 'sleep', '0.1', 'mousedown', '1', 'sleep', seconds, 'mouseup', '1');
const middle = ({ x, y, width, height }) => [x + width / 2, y + height / 2];
const clickInMiddle = (window) => click(...middle(window), '0'); // shorter than the window manager's answer, which SDL3 makes two clicks of
const moveTo = (point) => run('xdotool', 'mousemove', ...point);
// Where the mouse already is, as after a change of window with the keyboard
const PRESS = ['mousedown', '1', 'mouseup', '1'];
const clickInPlace = () => run('xdotool', ...PRESS);

// A window in the middle of a monitor of the host, which tells the input that arrives there
async function startProbe(probes, monitor) {
  const probe = probes[monitor] = { log: '' };
  probe.child = spawn('stdbuf', ['-oL', 'wev'], { stdio: ['ignore', 'pipe', 'inherit'] });
  probe.child.on('error', (error) => { probe.log = `wev: ${error.message}`; });
  probe.child.stdout.on('data', (part) => { probe.log += part; });
  await until('wev runs', 20, () => probe.log.includes('xdg_toplevel'));
  // Sway knows the window a moment after wev does
  await until('sway places wev', 10, () => placeProbe(probe, MONITORS[monitor].left + (1280 - PROBE.width) / 2, (720 - PROBE.height) / 2));
}

const placeProbe = ({ child }, x, y) => spawnSync('swaymsg', [`[pid=${child.pid}] floating enable, border none, resize set ${PROBE.width} ${PROBE.height}, `
  + `move absolute position ${x} ${y}`]).status === 0;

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
        const { x, y, height } = geometry(at.stdout);
        // Low, as the pointer is still where it clicked in the app, and may be in the picture
        color = colorAt(look('xwd', '-silent', '-root'), x + 100, y + height - 100);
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
  const forget = () => { for (const probe of Object.values(probes)) probe.log = ''; };
  const use = async (monitor, id, clickIt = clickInMiddle) => {
    if (clickIt !== clickInPlace) forget(); // else choose() did, before the host heard of this place
    const packets = () => hostLog().split('--begin mouse button packet--').length;
    const before = packets();
    clickIt(place(id));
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

  // The host sees the mouse in a corner of the window, not that it then moves to a point while the menu is open
  const choose = async (id, point, ...keys) => {
    const { x, y } = place(id);
    moveTo([x + 100, y + 100]);
    await press(id, MENU);
    await sleep(500); // the host still gets the Ctrl, Alt and Shift of it
    forget();
    moveTo(point);
    await press(id, ...keys);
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

  // One window over the other, and the mouse stays in the middle of both
  for (const id of [open[1], open[2]]) run('xdotool', 'windowmove', '--sync', id, 200, 100);
  await sleep(500);
  const shared = place(open[1]);
  if (!isDeepStrictEqual(place(open[2]), shared)) throw new Error('the windows are not over each other');
  moveTo(middle(shared));
  for (const monitor of [2, 1, 2, 1]) {
    await use(monitor, open[monitor], () => run('xdotool', 'windowactivate', '--sync', open[monitor], 'sleep', '0.5', ...PRESS));
  }
  await choose(open[1], middle(shared), 'Escape');
  await use(1, open[1], clickInPlace);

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
  const last = {};
  let id = open[other];
  for (const monitor of [other, player]) {
    id ??= await reopen(monitor);
    const left = last[monitor] = await moveAndQuit(id, ...targets[monitor]);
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

  await choose(id, middle(last[2]), 'Return', 'Down', 'Return'); // where the next window opens
  open = await opened('the menu switches to monitor 2', [2]);
  await use(2, open[2], clickInPlace);
  const before = bitrates(hostLog());
  await choose(open[2], middle(last[2]), 'Down', 'Return', 'Return'); // *Quality*, and its first item
  await closed(open[2]);
  await until('the menu changes the quality', 30, () => bitrates(hostLog()).length > before.length);
  open = await opened('the stream comes back', [2]);
  console.log('quality:', before.at(-1), 'to', bitrates(hostLog()).at(-1));
  if (!(bitrates(hostLog()).at(-1) < before.at(-1))) throw new Error('the quality is not lower');
  await use(2, open[2], clickInPlace);

  run('xdotool', 'windowsize', '--sync', open[2], 1280, 720);
  await sleep(500);
  for (const transform of ['90', '270']) {
    run('swaymsg', 'output', 'HEADLESS-2', 'transform', transform);
    const probe = [200, 190]; // the middle of its window, now in the upper left of 720x1280
    const window = place(open[2]);
    let colors;
    await until(`the picture of the monitor turned by ${transform} degrees`, 30, () => {
      placeProbe(probes[2], MONITORS[2].left + probe[0] - PROBE.width / 2, probe[1] - PROBE.height / 2);
      const screen = look('xwd', '-silent', '-root');
      // The window, then where it would be if the picture was upside down or mirrored, then beside the upright picture
      colors = [probe, [720 - probe[0], 1280 - probe[1]], [720 - probe[0], probe[1]], [probe[0], 1280 - probe[1]], [-300, 640]]
        .map((point) => colorAt(screen, ...onItsSide(window, point)));
      return !isColor(colors[0], MONITORS[2].color) && !isColor(colors[0], '000000')
        && colors.slice(1, 4).every((color) => isColor(color, MONITORS[2].color)) && isColor(colors[4], '000000');
    }).catch((error) => { throw new Error(`${error.message}: ${JSON.stringify(colors)}`); });
    await use(2, open[2], () => click(...onItsSide(window, probe), '0'));
  }
  await quit(open[2]);
  await until('the host ends the last stream', 20, () => hostLog().split('CLIENT CONNECTED').length === hostLog().split('CLIENT DISCONNECTED').length);
  if (gone(gui)) throw new Error('the app closed');
}

export const inside = (window, { x, y, width, height }) => window.x >= x && window.y >= y && window.x + window.width <= x + width && window.y + window.height <= y + height;

const powershell = (name, ...args) => ['powershell', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', fileURLToPath(new URL(name, import.meta.url)), ...args.map(String)]];
const script = (...args) => execFileSync(...powershell(...args), { encoding: 'utf8' });
const lookOnWindows = (...args) => JSON.parse(script('window-hidden.ps1', ...args));

// The screens of this computer once our driver adds so many. With a host that runs: it removes them when it starts
async function setScreens(added) {
  lookOnWindows('-Virtual', added);
  return until('Windows has the screens', 30, () => {
    const { screens } = lookOnWindows();
    return screens.length === added + 1 && screens;
  });
}

async function listMonitors({ dir, address, startClient, gone }) {
  const listing = startClient('list', ['list', address, '--csv']);
  await until('the client lists the apps', 60, () => gone(listing));
  return monitors(readFileSync(join(dir, 'list.out'), 'utf8'));
}

const STREAM = ['stream', '--resolution', '1280x720', '--fps', '30', '--display-mode', 'windowed', '--video-codec', 'H.264', '--video-decoder', 'software', '--audio-on-host'];

async function useWindowsScreens(rig) {
  const { address, startClient, gone } = rig;
  await setScreens(2);
  const { screens } = lookOnWindows('-Scale');
  console.log('screens:', screens);
  const last = screens.at(-1);
  if (last.scale === screens[0].scale) throw new Error('the last screen has no scaling of its own');

  const [monitor] = await listMonitors(rig);
  const open = async () => {
    const launcher = startClient('window', [...STREAM, '--', address, monitor.id]);
    const window = await until('the window', 60, () => {
      if (gone(launcher)) throw new Error('the client stopped');
      return lookOnWindows('-Program', launcher.pid).window;
    });
    await sleep(3000);
    return { launcher, window: lookOnWindows('-Program', launcher.pid).window ?? window };
  };
  const close = async (launcher) => {
    script('close-hidden.ps1', String(launcher.pid));
    await until('the client ends', 30, () => gone(launcher));
  };

  const first = await open();
  console.log('first opened at', first.window);
  if (!inside(first.window, screens[0])) throw new Error('the window of the first monitor is not on the first screen');
  const left = lookOnWindows('-Program', first.launcher.pid, '-X', last.x + 90, '-Y', last.y + 70, '-Width', 1000, '-Height', 540).window;
  await sleep(2000);
  const settled = lookOnWindows('-Program', first.launcher.pid).window;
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

async function useWindowsInput(rig, clients) {
  const { address, dir, hostLog, startIn } = rig;
  const screens = await setScreens(2);
  console.log('screens:', screens);
  const last = screens.at(-1); // shows in no stream, and has the clients' windows, away from the host's clicks
  const found = await listMonitors(rig);

  const clicks = { 1: [], 2: [] };
  let ready = false;
  const probe = clients.probe = spawn(...powershell('click-probe.ps1', ...screens.slice(0, 2).map(({ x, y, width, height }) => [
    x + (width - PROBE.width) / 2, y + (height - PROBE.height) / 2, PROBE.width, PROBE.height,
  ].join())), { stdio: ['ignore', 'pipe', 'inherit'] });
  createInterface({ input: probe.stdout }).on('line', (line) => {
    const { window, ...event } = JSON.parse(line);
    if (event.ready) ready = true;
    else clicks[window + 1].push(event);
  });
  await until('the windows that tell the clicks', 30, () => ready);

  const tone = join(dir, 'tone.wav');
  writeFileSync(tone, toneFile());
  clients.tone = spawn('powershell', ['-NoProfile', '-Command', `$player = [Media.SoundPlayer]::new('${tone}'); $player.PlayLooping(); Start-Sleep 600`], { stdio: 'inherit' });
  const sound = (monitor) => join(dir, `sound${monitor}.raw`);
  // Those of the windows that play the tone now: two channels of 32-bit floats in each file
  const playing = async (monitors) => {
    const before = monitors.map((monitor) => Math.floor(statSync(sound(monitor)).size / 8) * 8);
    await sleep(2000);
    const amplitudes = monitors.map((monitor, i) => {
      const added = readFileSync(sound(monitor)).subarray(before[i]);
      if (added.length < RATE * 8) throw new Error(`the client of monitor ${monitor} wrote only ${added.length} bytes of sound`);
      return toneReport(Array.from({ length: Math.floor(added.length / 8) }, (_, at) => added.readFloatLE(at * 8) * 32768)).amplitude;
    });
    console.log('tone in the window of each monitor:', Object.fromEntries(monitors.map((monitor, i) => [monitor, amplitudes[i]])));
    return monitors.filter((_, i) => amplitudes[i] > 0.05);
  };

  const { keyboards, pids } = clients;
  const window = (monitor, ...args) => lookOnWindows('-Title', found[monitor - 1].name, ...args);
  const opened = async (what, monitor, open) => {
    const connections = () => count(hostLog(), 'CLIENT CONNECTED');
    const before = connections();
    await open();
    await until(what, 60, () => connections() > before && window(monitor).window);
    await sleep(2000); // SDL replaces the window when the renderer starts
    const width = Math.floor(last.width / 2);
    const placed = window(monitor, '-X', last.x + width * (monitor - 1), '-Y', last.y, '-Width', width, '-Height', Math.floor(last.height / 2));
    if (!placed.window) throw new Error(`${what}: its window is gone`);
    console.log(`${what}:`, placed.window);
    pids.push(placed.process);
    keyboards[monitor]?.close();
    keyboards[monitor] = await openKeyboard(placed.process, false);
    return placed.process;
  };
  const ended = (pid) => until('the client ends', 30, () => !isRunning(pid));
  const use = async (monitor) => {
    for (const list of Object.values(clicks)) list.length = 0;
    const start = hostLog().length;
    await keyboards[monitor].front(); // a click
    await keyboards[monitor].send(events('KeyA'));
    await sleep(1000);
    const received = hostLog().slice(start);
    const got = { clicks, buttons: count(received, '--begin mouse button packet--'), keys: sentKeys(received) };
    console.log(`input in the window of monitor ${monitor}:`, JSON.stringify(got));
    const problems = inputProblems(monitor, got);
    if (problems.length) throw new Error(problems.join('; '));
  };
  const menu = async (monitor, keys) => {
    await keyboards[monitor].front();
    await keyboards[monitor].send(events(`ControlLeft+AltLeft+ShiftLeft+KeyO ${keys}`));
  };
  const quit = async (monitor, pid) => {
    await menu(monitor, 'ArrowUp Enter'); // the last item
    await ended(pid);
  };

  const start = (monitor) => opened(`monitor ${monitor}`, monitor, () => {
    startIn(dir, `monitor${monitor}`, [...STREAM, '--absolute-mouse', '--bitrate', '20000', '--', address, found[monitor - 1].id], undefined, { SDL_AUDIO_DISK_OUTPUT_FILE: sound(monitor) });
  });
  const processes = { 1: await start(1), 2: await start(2) };
  await use(1);
  await use(2);
  await use(1);

  const [player, ...others] = await playing([1, 2]);
  if (!player || others.length) throw new Error('the sound does not play exactly once');
  const other = 3 - player;
  await quit(player, processes[player]);
  await until('the other window takes over the sound', 10, async () => (await playing([other])).length);
  await use(other);

  const switched = await opened(`the menu switches to monitor ${player}`, player, () => menu(other, `Enter Arrow${player > other ? 'Down' : 'Up'} Enter`));
  await ended(processes[other]);
  await use(player);
  const before = bitrates(hostLog()).at(-1);
  const lowered = await opened('the menu changes the quality', player, () => menu(player, 'ArrowDown Enter Enter')); // *Quality*, and its first item
  await ended(switched);
  const after = bitrates(hostLog()).at(-1);
  console.log('quality:', before, 'to', after);
  if (!(after < before)) throw new Error('the quality is not lower');
  await use(player);
  await quit(player, lowered);
  await until('the host ends the last stream', 20, () => count(hostLog(), 'CLIENT CONNECTED') === count(hostLog(), 'CLIENT DISCONNECTED'));
  await setScreens(0);
}

function isRunning(pid) {
  try {
    return process.kill(pid, 0);
  } catch {
    return false;
  }
}

async function main() {
  const { values } = parseArgs({ options: { host: { type: 'string' }, client: { type: 'string' } } });
  if (process.platform === 'win32') {
    await stream({ ...values, encoder: 'software', run: useWindowsScreens });
    await stream({
      ...values,
      encoder: 'software',
      hostSettings: { mouse: 'enabled' },
      clientEnv: { SDL_AUDIODRIVER: 'disk' },
      showClient: true,
      run: async (rig) => {
        const clients = { keyboards: {}, pids: [] };
        try {
          await useWindowsInput(rig, clients);
        } finally {
          clients.probe?.kill();
          clients.tone?.kill();
          for (const keyboard of Object.values(clients.keyboards)) keyboard.close();
          for (const pid of clients.pids) if (isRunning(pid)) process.kill(pid); // the menu starts clients that `stream` doesn't know
        }
      },
    });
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
