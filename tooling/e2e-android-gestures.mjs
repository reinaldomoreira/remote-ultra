// Finger gestures on the emulated phone against what a program on the host receives; part of e2e-android.mjs (--test-app).
// `wev` prints that input. It must be a small window in the middle of the monitor streamed, on one plain color.
import { spawn } from 'node:child_process';
import { mkdtempSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { setTimeout as sleep } from 'node:timers/promises';
import { until } from './e2e-stream.mjs';

const WINDOW = { width: 320, height: 180 }; // of wev, set in the host's window rules
const [LEFT, RIGHT] = [272, 273];

// The touchscreen of the first display, from `getevent -p`: its path and the greatest value of each axis.
export function touchscreen(text) {
  const screens = text.split(/^add device /m).filter((device) => /\b0035 {2}:/.test(device)).map((device) => ({
    path: /\/dev\/input\/event\d+/.exec(device)[0],
    name: /name: +"(.*)"/.exec(device)[1],
    max: Object.fromEntries([...device.matchAll(/\b(00[0-9a-f]{2}) {2}: value -?\d+, min -?\d+, max (\d+)/g)].map(([, axis, max]) => [parseInt(axis, 16), Number(max)])),
  }));
  return screens.find(({ name }) => /multi_touch_1$/.test(name)) ?? screens[0];
}

// The kernel's events for a gesture: `frames` are lists of finger positions on the screen as it is turned, null for a
// finger that is up. One buffer per frame.
export function events(frames, { max }, { width, height, rotation }) {
  let before = [];
  let touches = 0;
  return frames.map((frame) => {
    const list = [];
    const add = (type, code, value) => {
      const event = Buffer.alloc(24); // the time stays 0, the kernel sets its own
      event.writeUInt16LE(type, 16);
      event.writeUInt16LE(code, 18);
      event.writeInt32LE(value, 20);
      list.push(event);
    };
    frame.forEach((finger, slot) => {
      if (!finger && !before[slot]) return;
      add(3, 0x2f, slot);
      if (!finger) return add(3, 0x39, -1);
      if (!before[slot]) {
        add(3, 0x39, 100 + touches++);
        for (const axis of [0x30, 0x3a]) if (max[axis]) add(3, axis, max[axis] >> 1); // size and pressure: without it a finger only hovers
      }
      const [x, y] = [finger[0] / width, finger[1] / height];
      const [panelX, panelY] = { 0: [x, y], 1: [1 - y, x], 2: [1 - x, 1 - y], 3: [y, 1 - x] }[rotation];
      add(3, 0x35, Math.round(panelX * max[0x35]));
      add(3, 0x36, Math.round(panelY * max[0x36]));
    });
    const [was, is] = [before.some(Boolean), frame.some(Boolean)];
    if (was !== is) add(1, 0x14a, Number(is));
    add(0, 0, 0);
    before = frame;
    return Buffer.concat(list);
  });
}

// Where the window is on a `screencap` without -p, by the columns and rows that differ from the color in its corner.
export function windowBox(raw) {
  const [width, height] = [raw.readUInt32LE(0), raw.readUInt32LE(4)];
  const start = raw.length - 4 * width * height;
  const differs = (x, y) => [0, 1, 2].some((i) => Math.abs(raw[start + 4 * (width * y + x) + i] - raw[start + 4 * (width * 8 + 8) + i]) > 60);
  const columns = [];
  const rows = [];
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      if (differs(x, y)) {
        columns[x] = (columns[x] ?? 0) + 1;
        rows[y] = (rows[y] ?? 0) + 1;
      }
    }
  }
  const range = (counts, least) => {
    const wide = Object.keys(counts).map(Number).filter((i) => counts[i] >= least); // not the mouse pointer or the menu's handle
    return [wide[0], wide.at(-1) + 1];
  };
  const [left, right] = range(columns, height / 5);
  const [top, bottom] = range(rows, width / 5);
  return { left, top, width: right - left, height: bottom - top };
}

// What wev printed: button presses and releases, the last pointer position in its window, and scrolling per axis.
export function received(log) {
  const at = [...log.matchAll(/wl_pointer\].*x, y: (-?[\d.]+), (-?[\d.]+)/g)].pop();
  const scrolled = (axis) => [...log.matchAll(new RegExp(`wl_pointer\\] axis: .*axis: ${axis} .*value: (-?[\\d.]+)`, 'g'))]
    .reduce((sum, [, value]) => sum + Number(value), 0);
  return {
    buttons: [...log.matchAll(/wl_pointer\] button: .*button: (\d+).*state: (\d)/g)].map(([, button, state]) => (state === '1' ? '+' : '-') + button).join(' '),
    at: at && { x: Number(at[1]), y: Number(at[2]) },
    vertical: scrolled(0),
    horizontal: scrolled(1),
  };
}

const click = (button) => `+${button} -${button}`;
const line = (from, to, steps) => Array.from({ length: steps + 1 }, (_, i) => from.map((value, axis) => value + ((to[axis] - value) * i) / steps));

// Runs `act` while the notifications cover the app, which has lost the focus then.
export async function underNotifications(shell, act) {
  const open = () => /mCurrentFocus=.*NotificationShade/.test(shell('dumpsys window'));
  shell('cmd statusbar expand-notifications');
  await until('the notifications open', 20, open);
  try {
    return await act();
  } finally {
    // Again until it works: Android may drop one that comes while they still open
    await until('the notifications close', 20, () => {
      shell('cmd statusbar collapse');
      return !open();
    });
  }
}

// `reopen(settings)` closes the app and streams again with other settings, `resetZoom()` uses the stream's menu.
export async function checkGestures({ adb, shell, hostLog, reopen, resetZoom }) {
  const screen = touchscreen(shell('getevent -p'));
  if (!screen) throw new Error('the phone has no touchscreen');
  const dir = mkdtempSync(join(tmpdir(), 'gestures-'));
  let log = '';
  let wev;
  // A new one per stream: each mouse the host creates makes wev print everything once more
  const startWev = async () => {
    wev?.kill();
    log = '';
    wev = spawn('stdbuf', ['-oL', 'wev'], { stdio: ['ignore', 'pipe', 'inherit'] });
    wev.on('error', (error) => { log = `wev: ${error.message}`; });
    wev.stdout.on('data', (part) => { log += part; });
    await until('wev runs', 20, () => log.includes('xdg_toplevel'));
    await sleep(2000); // its window reaches the phone
  };

  const box = () => windowBox(adb('exec-out', 'screencap'));
  // Every 16 ms one frame; a number is a pause
  const play = (steps) => {
    const capture = adb('exec-out', 'screencap').subarray(0, 8);
    const size = {
      width: capture.readUInt32LE(0), height: capture.readUInt32LE(4),
      rotation: Number(/mOverrideDisplayInfo=.*?\brotation (\d)/.exec(shell('dumpsys display'))[1]),
    };
    const buffers = events(steps.filter(Array.isArray), screen, size);
    let next = 0;
    const script = steps.map((step) => {
      if (!Array.isArray(step)) return `sleep ${step / 1000}`;
      writeFileSync(join(dir, String(next)), buffers[next]);
      return `cat ${next++} > ${screen.path}; sleep 0.016`;
    });
    writeFileSync(join(dir, 'play.sh'), script.join('\n'));
    shell('rm -rf /data/local/tmp/gesture');
    adb('push', dir, '/data/local/tmp/gesture');
    shell('cd /data/local/tmp/gesture && sh play.sh');
  };
  const problems = [];
  let hostBefore = 0;
  const check = (what, ok, details) => {
    console.log(`gestures: ${ok ? 'ok' : 'WRONG'}: ${what}`, details ?? '');
    if (ok) return;
    problems.push(what);
    // Did the phone not send it, or did the host not pass it on?
    console.log(hostLog().slice(hostBefore).split('\n').filter((text) => /mouse|mice|uinput|^(delta|x |y |button|action)/i.test(text)).slice(-40).join('\n'));
  };
  // What arrives because of a gesture
  const gesture = async (...steps) => {
    log = '';
    hostBefore = hostLog().length;
    play(steps);
    await sleep(1000);
    return received(log);
  };
  const near = (value, wanted, limit = 5) => Math.abs(value - wanted) <= limit;
  const isAt = (at, x, y) => Boolean(at) && near(at.x, x) && near(at.y, y);
  // A place in the window, from 0 to 1, on the phone's screen now
  const inWindow = ({ left, top, width, height }, x, y) => [left + width * x, top + height * y];
  const tap = (...fingers) => [fingers, 40, fingers.map(() => null)];
  const pinch = ([x, y], from, to) => [...line([from], [to], 10).map(([d]) => [[x - d, y], [x + d, y]]), [null, null]];

  try {
    await startWev();

    // Trackpad, how the app starts
    const plain = box();
    const middle = inWindow(plain, 0.5, 0.5);
    let got = await gesture(...pinch(middle, 40, 110));
    let zoomed = box();
    const scale = zoomed.width / plain.width;
    check('trackpad: pinch zooms the picture', scale > 1.7 && near(zoomed.height / plain.height, scale, 0.1) && !got.buttons, { plain, zoomed });
    // The pinch also put the pointer where the app thinks it is, in the middle. Not checked before a move: the first
    // position of a stream makes the host create its mouse anew, and the desktop may miss it
    got = await gesture(...line([300, 500], [380, 500], 40).map((finger) => [finger]), 50, [null]);
    const moved = got.at?.x - WINDOW.width / 2;
    check('trackpad: a zoomed move goes right from the middle, as far as the picture is large', moved > 10 && moved < 80 && near(got.at.y, WINDOW.height / 2), got);
    got = await gesture(...tap([300, 500]));
    check('trackpad: tap clicks', got.buttons === click(LEFT), got);
    got = await gesture(...tap([300, 500], [400, 500]));
    check('trackpad: tap with two fingers right-clicks', got.buttons === click(RIGHT), got);
    got = await gesture(...tap([300, 500]), ...line([300, 500], [260, 520], 30).map((finger) => [finger]), 400, [null]);
    check('trackpad: double tap and hold drags', got.buttons === click(LEFT) && got.at?.x < WINDOW.width / 2 + moved - 5, got);
    got = await gesture(...line([300, 300], [300, 400], 20).map(([x, y]) => [[x, y], [x + 100, y]]), [null, null]);
    check('trackpad: two fingers down scroll up', got.vertical < 0 && !got.horizontal && !got.buttons, got);
    got = await gesture(...line([300, 300], [400, 300], 20).map(([x, y]) => [[x, y], [x + 100, y]]), [null, null]);
    check('trackpad: two fingers to the right scroll left', got.horizontal < 0 && !got.vertical && !got.buttons, got);

    shell('settings put secure show_ime_with_hard_keyboard 1');
    const keyboard = () => /mInputShown=true/.test(shell('dumpsys input_method'));
    got = await gesture(...tap([300, 400], [400, 400], [500, 400]));
    check('tap with three fingers opens the keyboard', await until('the keyboard opens', 10, keyboard).catch(() => false) && !got.buttons, got);
    shell('input keyevent BACK');
    await until('the keyboard closes', 10, () => !keyboard()).catch(() => {});

    // The button must come up while the finger stays down
    const lift = () => {
      writeFileSync(join(dir, 'up'), events([[[1, 1]], [null]], screen, { width: 2, height: 2, rotation: 0 })[1]);
      adb('push', join(dir, 'up'), '/data/local/tmp/gesture/up');
      shell(`cat /data/local/tmp/gesture/up > ${screen.path}`);
    };
    let held;
    // A slow machine may play the second tap too late for a drag: then it was a click and a move
    for (let tries = 0; tries < 3 && held !== `+${LEFT}`; tries++) {
      if (tries) lift();
      log = '';
      play([...tap([300, 500]), ...line([300, 500], [330, 500], 20).map((finger) => [finger])]);
      await sleep(500);
      held = received(log).buttons;
    }
    const released = await underNotifications(shell, () => until('the button comes up', 10, () => received(log).buttons === click(LEFT)).catch(() => false));
    check('a drag ends when the app loses the focus', held === `+${LEFT}` && released, { held, after: received(log).buttons });
    lift();

    // Direct touch
    await reopen('<boolean name="checkbox_touchscreen_trackpad" value="false"/>');
    await gesture(...tap([100, 100])); // beside the window: the first position, as above
    await startWev();
    const direct = box();
    const [x, y] = [0.25, 0.25];
    const [hostX, hostY] = [WINDOW.width * x, WINDOW.height * y];
    got = await gesture(...tap(inWindow(direct, x, y)));
    check('direct: tap clicks what is under the finger', got.buttons === click(LEFT) && isAt(got.at, hostX, hostY), got);
    got = await gesture([inWindow(direct, 0.75, 0.75)], 900, [null]);
    check('direct: long press right-clicks there', got.buttons === click(RIGHT) && isAt(got.at, WINDOW.width * 0.75, WINDOW.height * 0.75), got);
    got = await gesture(...line(inWindow(direct, x, y), inWindow(direct, 0.75, 0.75), 20).map((finger) => [finger]), 50, [null]);
    check('direct: a moving finger drags', got.buttons === click(LEFT) && isAt(got.at, WINDOW.width * 0.75, WINDOW.height * 0.75), got);
    const [middleX, middleY] = inWindow(direct, 0.5, 0.5);
    got = await gesture(...line([middleX, middleY], [middleX, middleY + 100], 20).map(([fx, fy]) => [[fx - 40, fy], [fx + 40, fy]]), [null, null]);
    check('direct: two fingers scroll', got.vertical < 0 && !got.buttons, got);
    got = await gesture(...pinch([middleX, middleY], 40, 110));
    zoomed = box();
    check('direct: pinch zooms and sends nothing', zoomed.width / direct.width > 1.7 && !got.buttons && !got.vertical, { zoomed, got });
    got = await gesture(...tap(inWindow(zoomed, x, y)));
    check('direct: a zoomed tap clicks what is under the finger', got.buttons === click(LEFT) && isAt(got.at, hostX, hostY), got);
    got = await gesture(...line([500, 300], [600, 340], 20).map(([fx, fy]) => [[fx, fy], [fx + 100, fy]]), [null, null]);
    const panned = box();
    check('direct: two fingers pan the zoomed picture', near(panned.left - zoomed.left, 95, 15) && !got.vertical && !got.buttons, { panned, got });
    got = await gesture(...tap(inWindow(panned, x, y)));
    check('direct: a tap after panning clicks what is under the finger', got.buttons === click(LEFT) && isAt(got.at, hostX, hostY), got);
    await resetZoom();
    await sleep(2000);
    const whole = box();
    check('the menu shows the whole picture again', near(whole.left, direct.left) && near(whole.width, direct.width), { direct, whole });

    // As a tablet held upright, with bars above and below the picture. Only the density: touches still fit the display
    const free = shell('settings get system accelerometer_rotation').trim();
    try {
      shell('settings put system accelerometer_rotation 0; settings put system user_rotation 0; wm density 180');
      const size = () => { const capture = adb('exec-out', 'screencap'); return [capture.readUInt32LE(0), capture.readUInt32LE(4)]; };
      await until('the stream stands upright', 20, () => size()[0] < size()[1]);
      await sleep(3000);
      const [width, height] = size();
      // The window is a quarter of the monitor's width and height, in its middle
      const upright = { left: width * 3 / 8, top: height / 2 - width * 9 / 128, width: width / 4, height: width * 9 / 64 };
      got = await gesture(...tap(inWindow(upright, x, y)));
      check('direct: upright, a tap clicks what is under the finger', got.buttons === click(LEFT) && isAt(got.at, hostX, hostY), got);
    } finally {
      shell(`wm density reset; settings put system accelerometer_rotation ${free}`);
    }
    await until('the stream lies again', 20, () => { const { width, left } = box(); return near(width, direct.width) && near(left, direct.left); });
  } finally {
    wev?.kill();
  }
  if (problems.length) throw new Error(problems.join('; '));
}
