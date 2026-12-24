// What e2e-windows.mjs checks on Linux, on one Mac that nobody uses: the client's windows, one per monitor of the host.
//   node tooling/e2e-windows-macos.mjs --host <sunshine> --client <moonlight>
// Opens both monitors with one click in the app, clicks and types in their windows, listens to which one plays, moves,
// closes and reopens them, uses the menu over the stream, and takes the second monitor away.
// Host and client share the desktop, whose second monitor is a virtual one of ours (macos-screens.m). What the host does with
// its mouse and keyboard is taken before any app gets it (keyboard/keyboard.swift): it would be more input for the client. So
// this shows where the host moves the pointer, that it then clicks once on that monitor and what it types, not that an app
// there reacts, nor that the click is where the pointer was: the host clicks where the Mac's only pointer is, and that is also
// the one that clicks in the client's window. Its keys go to no monitor in particular: which session sent them shows by the
// other client being stopped meanwhile.
// Needs one screen, the permissions for Screen Recording, Accessibility and sound, and an output for the sound.
import { spawn, spawnSync } from 'node:child_process';
import { readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { setTimeout as sleep } from 'node:timers/promises';
import { fileURLToPath } from 'node:url';
import { isDeepStrictEqual, parseArgs } from 'node:util';
import { buildSwift, events, openField, openKeyboard } from './e2e-keyboard.mjs';
import { buildSound, samples, toneReport } from './e2e-microphone.mjs';
import { pinnedSessions } from './e2e-sessions.mjs';
import { settingsFile, stream, until } from './e2e-stream.mjs';
import { near, openScreens } from './e2e-virtual-macos.mjs';
import { POINTS, inside, tile, withSettings } from './e2e-windows.mjs';

const brand = JSON.parse(readFileSync(new URL('../packaging/brand.json', import.meta.url), 'utf8'));
const COLORS = { 1: 'c06020', 2: '2060c0' };
const SECOND = { width: 1024, height: 768 }; // the runner's own screen has this size or 1920x1080
const PICTURE = { width: 800, height: 600 }; // small enough to be the size of the window on both
const MENU = 'ControlLeft+AltLeft+ShiftLeft+KeyO';
const APP = { x: 0, y: 40, width: 1000, height: 600 }; // the app, whose window starts with that height, but wider than the screen

const SETTINGS = {
  ...PICTURE, fps: 30, bitrate: 20000, hostaudio: true, videocfg: 1 /* H.264 */, videodec: 2 /* software */,
  windowmode: 2 /* windowed */, vsync: false, framepacing: false, confwarnings: false, contactinternet: false, checkforupdates: false,
  shareclipboard: false,
};

// The windows of streams among those of a Mac: [{ monitor, pid, x, y, width, height }], each in a process of its own.
export const streamWindows = (windows) => windows.flatMap(({ title, ...window }) => {
  const monitor = /^Monitor (\d+)\b.* - /.exec(title)?.[1];
  return monitor ? [{ monitor: Number(monitor), ...window }] : [];
});

// A point of a display, given as shares of its size, and where the window shows it: below a title bar of `bar` points, with
// black bars beside a picture of another shape.
export function target(window, bar, display, [right, down]) {
  const { width, height } = display;
  const scale = Math.min(window.width / width, (window.height - bar) / height);
  return {
    from: {
      x: Math.round(window.x + window.width / 2 + (right - 0.5) * width * scale),
      y: Math.round(window.y + (window.height + bar) / 2 + (down - 0.5) * height * scale),
    },
    to: { x: display.x + right * width, y: display.y + down * height },
  };
}

// Why what the host did is not to move to a point, one click on its display and one `a`, as messages. `mouse`: the events of
// openField().
export function inputProblems({ mouse, text, packets }, to, display) {
  const buttons = mouse.filter((event) => event.mouse !== 'move').map((event) => event.mouse).join(' ');
  const down = mouse.find((event) => event.mouse === 'down');
  const at = mouse.slice(0, mouse.indexOf(down)).findLast((event) => event.mouse === 'move');
  return [
    ...(packets === 2 ? [] : [`the client sent ${packets} mouse button events for one click`]),
    ...(buttons === 'down up' ? [] : [`the host's mouse did "${buttons}"`]),
    ...(Math.hypot(at?.x - to.x, at?.y - to.y) < 4 ? [] : [`the host's mouse was at ${at?.x},${at?.y}, not at ${to.x},${to.y}`]),
    ...(!down || inside({ ...down, width: 1, height: 1 }, display) ? [] : [`the host clicked on another monitor, at ${down.x},${down.y}`]),
    ...(text === 'a' ? [] : [`the host typed "${text}"`]),
  ];
}

const place = ({ x, y, width, height }) => ({ x, y, width, height });

async function useWindows({ dir, startClient, hostLog, hostPid, gone }, { ask, keep, drop }, sound) {
  const settings = join(dir, settingsFile(brand, process.platform));
  writeFileSync(settings, withSettings(readFileSync(settings, 'utf8'), SETTINGS));

  const displays = () => ask('state').displays.sort((a, b) => a.x - b.x).map((display) => {
    const [width, height] = display.points.split('x').map(Number);
    return { ...display, width, height };
  });
  const [own] = displays();
  const added = keep('display', SECOND.width, SECOND.height);
  const screens = await until('the second monitor', 15, () => displays().length === 2 && displays());
  console.log('monitors:', screens);
  if (screens[0].id !== own.id || screens.some(({ mirrored }) => mirrored)) throw new Error('the second monitor is not to the right of the first');

  const windows = () => streamWindows(ask('windows').windows);
  const windowOf = (pid) => {
    const window = windows().find((one) => one.pid === pid);
    if (!window) throw new Error('the window is gone');
    return window;
  };
  const opened = async (what, monitors) => {
    const found = await until(what, 60, () => {
      const all = windows();
      return isDeepStrictEqual(all.map(({ monitor }) => monitor).sort(), monitors) && all;
    });
    // The window shows its monitor: the picture, not only the title
    const paints = Object.entries(COLORS).map(([monitor, color]) => screens[monitor - 1] && keep('paint', screens[monitor - 1].id, color));
    try {
      for (const { monitor, pid } of found) {
        let color;
        await until('the picture', 30, () => {
          try {
            color = ask('color', 'window', pid);
          } catch (error) {
            color = error.message;
          }
          return Array.isArray(color) && near(color, COLORS[monitor]);
        }).catch((error) => { throw new Error(`${error.message} of monitor ${monitor}: its window shows ${color}`); });
      }
    } finally {
      paints.forEach((paint) => paint && drop(paint));
    }
    return Object.fromEntries(found.map(({ monitor, pid }) => [monitor, pid]));
  };
  const closed = (pid) => until('the window closes', 20, () => !windows().some((window) => window.pid === pid));

  const lists = () => hostLog().split('DESTINATION :: /applist').length;
  const listed = lists();
  const gui = startClient('gui', []);
  await until('the app opens', 30, () => ask('windows').windows.some(({ pid }) => pid === gui.pid));
  await until('the app finds the host online', 60, () => lists() > listed);
  await sleep(1000);
  const bar = ask('windows').windows.find(({ pid }) => pid === gui.pid).height - APP.height; // of a title
  if (!(bar > 0 && bar < 50)) throw new Error(`the title bar of the app has ${bar} points`);
  ask('place', gui.pid, APP.x, APP.y, APP.width, APP.height + bar);
  const keyboard = await openKeyboard(gui.pid, false);
  const field = await openField('us', hostPid);

  const menu = async (pid, ...keys) => {
    const { from } = target(windowOf(pid), bar, screens[0], [0.5, 0.8]);
    await keyboard.click(from.x, from.y); // so that it gets the keys
    for (const key of [MENU, ...keys]) {
      await sleep(500);
      await keyboard.send(events(key));
    }
  };
  const quit = async (pid) => {
    await menu(pid, 'ArrowUp', 'Enter'); // the last item
    await closed(pid);
  };

  // What the host does after a click into a window, which may be behind, and a key
  const use = async (monitor, open) => {
    const pid = open[monitor];
    const { from, to } = target(windowOf(pid), bar, screens[monitor - 1], [0.25, 0.7]);
    const packets = () => hostLog().split('--begin mouse button packet--').length;
    const before = { mouse: field.mouse().length, text: field.text().length, packets: packets() };
    // What is missing after 5 s is in the problems below
    const arrives = (what, check) => until(what, 5, check).catch((error) => console.log(error.message));
    await keyboard.click(from.x, from.y);
    await arrives('the click', () => field.mouse().slice(before.mouse).some((event) => event.mouse === 'up'));
    const { front } = ask('windows');
    const others = Object.values(open).filter((other) => other !== pid);
    others.forEach((other) => process.kill(other, 'SIGSTOP'));
    let alone;
    try {
      await keyboard.send(events('KeyA'));
      await arrives('the key', () => field.text().length > before.text);
      alone = field.text().slice(before.text);
    } finally {
      others.forEach((other) => process.kill(other, 'SIGCONT'));
    }
    await sleep(500); // for what must not follow
    const got = { mouse: field.mouse().slice(before.mouse), text: field.text().slice(before.text), packets: packets() - before.packets };
    console.log(`input in the window of monitor ${monitor}, at`, from, 'arrived as', JSON.stringify(got));
    const problems = [...inputProblems(got, to, screens[process.env.VARIANT === 'wrong-down' ? 2 - monitor : monitor - 1]), ...(front === pid ? [] : ['the click did not bring the window to the front']),
      ...(alone === 'a' ? [] : ['the key did not arrive while the other client was stopped'])];
    if (problems.length) throw new Error(`monitor ${monitor}: ${problems.join('; ')}`);
  };

  // How loud each program plays the tone
  const loudness = (pid) => toneReport(samples(spawnSync(sound, ['hear', String(pid), '2'], { maxBuffer: 2 ** 28, timeout: 60_000 }), 2, 2)[0]).amplitude;

  // For `until`: a program that has no sound yet can't be measured
  const once = (check) => () => {
    try {
      return check();
    } catch (error) {
      console.log(error.message);
      return false;
    }
  };

  const inApp = async (x, y) => {
    await keyboard.front();
    const window = ask('windows').windows.find(({ pid }) => pid === gui.pid);
    await keyboard.click(window.x + x, window.y + bar + y);
  };
  const reopen = async (monitor) => {
    const all = [...windows().map((window) => window.monitor), monitor].sort();
    await inApp(...tile(monitor, 380)); // below the prompts of macOS
    return (await opened(`a click opens monitor ${monitor}`, all))[monitor];
  };

  await inApp(...POINTS.host);
  await sleep(2000);
  await inApp(...POINTS.all);
  let open = await opened('one click opens both monitors', [1, 2]);
  const first = [1, 2].map((monitor) => windowOf(open[monitor]));
  console.log('opened with one click:', first);
  const middle = (window, index) => {
    const { width, height } = screens[index];
    return isDeepStrictEqual(place(window), {
      x: screens[index].x + (width - PICTURE.width) / 2, y: (height - PICTURE.height) / 2 - bar, width: PICTURE.width, height: PICTURE.height + bar,
    });
  };
  if (!first.every(middle)) throw new Error('the windows are not in the middle of the monitor of their number');
  const devices = new Set(pinnedSessions(hostLog()).map(({ device }) => device));
  if (devices.size !== 2) throw new Error(`the host pinned these monitors: ${[...devices]}`);

  if (process.env.VARIANT === 'sizes') {
    const plain = keep('plain');
    await sleep(2000);
    const at = (pid) => { const w = ask('windows').windows.find((one) => one.pid === pid); return w && `${w.x},${w.y} ${w.width}x${w.height}`; };
    const S1 = [60, 60], S2 = [screens[1].x + 112, 56];
    const settle = async (pid, where, size) => { for (let i = 0; i < 3; i++) { ask('place', pid, ...where, ...size); await sleep(700); } return at(pid); };
    for (const [name, pid] of Object.entries({ plain: plain.pid, app: gui.pid, stream2: open[2], stream1: open[1] })) {
      for (const [from, to] of [[S2, S1], [S1, S2], [S1, [200, 120]]]) {
        for (const way of ['place', 'place-late', 'size-first']) {
          const start = await settle(pid, from, [800, 628]);
          const log = ask(way, pid, ...to, 640, 508);
          await sleep(1000);
          console.log('DIAG', name, way, 'from', start, 'to', `${to}`, '->', at(pid), JSON.stringify(log));
        }
      }
    }
    throw new Error('DIAG done');
  }
  const tone = spawn(sound, ['play'], { stdio: 'inherit' });
  try {
    await sleep(1000);
    await until('the tone plays', 20, once(() => loudness(tone.pid) > 0.05));
    const loud = await until('a window plays it', 20, once(() => {
      const now = [1, 2].map((monitor) => loudness(open[monitor]));
      return Math.max(...now) > 0.05 && now;
    }));
    console.log('loudness of each window:', loud);
    if (Math.min(...loud) > 0.001) throw new Error('both windows play the sound');
    const player = loud[0] > loud[1] ? 1 : 2;
    await quit(open[player]);
    await until('the other window takes over the sound', 15, once(() => loudness(open[3 - player]) > 0.05));
    console.log('the sound moved to the window of monitor', 3 - player);
    open[player] = await reopen(player);
    ask('front', open[3 - player]); // the app may cover it now
  } finally {
    tone.kill();
  }

  // After the sound: once a program that has sound was stopped, macOS can give the host only silence until another one starts
  await use(1, open);
  await use(2, open);
  await use(1, open);
  await quit(open[1]);
  open = { 2: open[2] };

  // Both to places that no default would choose, on the monitor of the other
  const targets = { 1: [screens[1].x + 126, 120, 640, 480 + bar], 2: [60, 60, 640, 480 + bar] };
  for (const monitor of [2, 1]) {
    let pid = open[monitor] ?? await reopen(monitor);
    ask('place', pid, ...targets[monitor]);
    await sleep(1000);
    const left = place(windowOf(pid));
    if (!inside(left, screens[2 - monitor])) throw new Error(`could not move the window: ${JSON.stringify(left)}`);
    await quit(pid);
    pid = await reopen(monitor);
    const back = place(windowOf(pid));
    console.log(`monitor ${monitor}, closed at`, left, 'reopened at', back);
    if (!isDeepStrictEqual(back, left)) throw new Error(`the window of monitor ${monitor} came back elsewhere`);
    open = { [monitor]: pid };
    if (monitor === 2) await quit(pid);
  }

  await menu(open[1], 'Enter', 'ArrowDown', 'Enter');
  await closed(open[1]);
  open = await opened('the menu switches to monitor 2', [2]);
  const bitrates = () => [...hostLog().matchAll(/Client configured bitrate is (\d+)/g)].map(([, kbps]) => Number(kbps));
  const before = bitrates();
  await menu(open[2], 'ArrowDown', 'Enter', 'Enter'); // *Quality*, and its first item
  await closed(open[2]);
  await until('the menu changes the quality', 30, () => bitrates().length > before.length);
  open = await opened('the stream comes back', [2]);
  console.log('quality:', before.at(-1), 'to', bitrates().at(-1));
  if (!(bitrates().at(-1) < before.at(-1))) throw new Error('the quality is not lower');
  await use(2, open); // from the other monitor
  await quit(open[2]);

  drop(added);
  await until('the second monitor goes away', 15, () => displays().length === 1);
  // macOS may give the other one another size, which the tests after this one would keep
  await until('the first monitor has its size', 15, () => displays()[0].points === own.points || (ask('resize', own.id, own.width, own.height), false));
  screens.length = 1;
  const pid = await reopen(1);
  console.log('its monitor gone, reopened at', place(windowOf(pid)));
  if (!inside(windowOf(pid), screens[0])) throw new Error('the window opened where no monitor is');
  await quit(pid);
  await until('the host ends the last stream', 20, () => hostLog().split('CLIENT CONNECTED').length === hostLog().split('CLIENT DISCONNECTED').length);
  if (gone(gui)) throw new Error('the app closed');
  keyboard.close();
  field.close();
}

async function main() {
  const { values } = parseArgs({ options: { host: { type: 'string' }, client: { type: 'string' } } });
  buildSwift();
  const sound = buildSound();
  const screens = openScreens();
  try {
    await stream({
      ...values,
      encoder: 'software',
      hostSettings: { keyboard: 'enabled', mouse: 'enabled' },
      clientEnv: { SDL_AUDIODRIVER: 'coreaudio' },
      run: async (rig) => {
        try {
          await useWindows(rig, screens, sound);
        } catch (error) {
          try {
            spawnSync('screencapture', ['-x', ...[1, 2].map((screen) => join(process.env.RUNNER_TEMP ?? rig.dir, `screen-${screen}.png`))]);
            const { windows } = screens.ask('windows');
            console.log('windows:', windows);
            // The app started them, so nobody else stops them
            for (const { pid } of streamWindows(windows)) spawnSync('kill', [pid]);
          } catch (another) {
            console.log('after the failure:', another.message);
          }
          throw error;
        }
      },
    });
  } finally {
    screens.close();
  }
  console.log('PASS');
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  main().then(() => process.exit(), (error) => { // the helpers that press keys and take them would keep it running
    console.error(`FAIL: ${error.message}`);
    process.exit(1);
  });
}
