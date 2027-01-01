// Moonlight for Android in an emulator against a host on this machine: pairs, checks the app list, streams, counts the
// frames Android showed and compares the colour of the picture. For CI (Linux with KVM); starts neither emulator nor screen.
//   node tooling/e2e-android.mjs --apk <file> --host <sunshine> --color 2060c0 [--package com.limelight] [--entries a,b] [--entry Desktop] [--seconds 20] [--switch-to <entry> --switch-color c06020] [--test-app <file>] [--reopen] [--target37] [--tunnel]
// The emulator's image must allow `adb root`. The screen streamed must be of that one colour. `--entries` must all be in
// the app list, `--entry` is streamed; the start of a name is enough. `--package` is the installed name; the activities stay com.limelight.*.
// With our own app it also changes the display's density and size during the stream, which must go on, turns the displays of
// two unfolded phones, where the whole picture must stay in its proportions, and opens the privacy policy from the settings.
// Last, it gives the host many apps and turns their scrolled list.
// `--target37`, for our own app built with `-Ptarget37`, on Android 17: first refuses the access to the local network,
// allows it when the address of the host does not answer, and at the end takes it away for good, which leaves only the
// settings. Without this option our app must search there without a question.
// `--tunnel`, for a debug build of our own app: after pairing, both join one account, the phone can't reach any port of the host
// and must stream through a tunnel; see tunnel-rig.mjs. It leaves firewall rules in the emulator, so it comes last there.
// `--switch-to`, for our own app: `--entry` and it are monitors. Opens the first beside a running Desktop, changes to the
// other from the stream menu and tries the rest of the menu.
// `--test-app`, for our own app, with the app of the androidTest folder: also turns a tablet with the gamepad on its
// screen, and tries the clipboard, gestures and keyboards;
// see e2e-android-clipboard.mjs, e2e-android-gestures.mjs and e2e-android-keyboard.mjs.
// `--reopen`, for our own app, then checks that Desktop, and with `--switch-to` a monitor changed to, comes back after an
// outage and on return to the app, and stays closed once its user or the host ended it. Last, it ends the phone's access
// and checks that the app shows the host's reason, and that it goes away once the access is renewed.
// `--shots <folder>`, for our own app on Android 13 or later: no test, but the screenshots for its store page, in both languages.
// It leaves the emulator with other settings.
import { execFile, execFileSync } from 'node:child_process';
import { mkdirSync, mkdtempSync, readFileSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { setTimeout as sleep } from 'node:timers/promises';
import { fileURLToPath } from 'node:url';
import { parseArgs } from 'node:util';
import { hostPorts, LISTEN } from './bad-network.mjs';
import { checkClipboard } from './e2e-android-clipboard.mjs';
import { checkGestures } from './e2e-android-gestures.mjs';
import { checkKeyboard } from './e2e-android-keyboard.mjs';
import { hostReport, stream, until } from './e2e-stream.mjs';
import { certificateIn, readyAccount, startRig, tunnelProblems } from './tunnel-rig.mjs';

const HOST_NAME = process.argv.some((arg) => arg.startsWith('--shots')) ? 'Studio' : 'e2e-host';

// The texts and centers of a `uiautomator dump`.
export function nodes(xml) {
  return [...xml.matchAll(/<node [^>]*>/g)].map(([node]) => {
    const [, left, top, right, bottom] = /bounds="\[(\d+),(\d+)\]\[(\d+),(\d+)\]"/.exec(node).map(Number);
    return {
      text: /\btext="([^"]*)"/.exec(node)[1],
      id: /resource-id="([^"]*)"/.exec(node)?.[1] ?? '',
      x: (left + right) >> 1,
      y: (top + bottom) >> 1,
    };
  });
}

// Frames that reached the screen for the busiest layer of the app, from `dumpsys SurfaceFlinger --timestats -dump`.
export function framesShown(timestats) {
  const layers = [...timestats.matchAll(/layerName = (.*)\n[\s\S]*?totalFrames = (\d+)/g)];
  return Math.max(0, ...layers.filter(([, name]) => name.includes('com.limelight.Game')).map(([, , frames]) => Number(frames)));
}

// `screencap` without -p: width, height, format and color space (4 bytes each), then RGBA.
// Without a place, off the middle, where the host's mouse pointer is.
export function pixel(raw, x, y) {
  const [width, height] = [raw.readUInt32LE(0), raw.readUInt32LE(4)];
  const start = 16 + 4 * (width * (y ?? height >> 2) + (x ?? width >> 2));
  return [0, 1, 2].map((i) => raw[start + i]); // undefined, never a match, in a picture cut short
}

// Android and the video each shift colours a little
export function isColor(measured, hex) {
  return [...Buffer.from(hex, 'hex')].every((value, i) => Math.abs(measured[i] - value) <= 40);
}

// Where the picture is, from `dumpsys activity top`; its window covers the screen.
export function pictureBox(activity) {
  const box = /\b(\d+),(\d+)-(\d+),(\d+) #\S+ app:id\/surfaceView\b/.exec(activity);
  if (!box) return undefined;
  const [left, top, right, bottom] = box.slice(1).map(Number);
  return { left, top, width: right - left, height: bottom - top };
}

// The round buttons of the gamepad on the screen, from the same: left, top, right and bottom, A first.
export function gamepadButtons(activity) {
  return [...activity.matchAll(/\.DigitalButton\{[^}]*? (-?\d+),(-?\d+)-(-?\d+),(-?\d+)/g)].map((box) => box.slice(1).map(Number));
}

// Whether the last state of a gamepad that reached the host has a button down.
export function buttonHeld(log) {
  return /[1-9a-f]/i.test([...log.matchAll(/--begin controller packet--[\s\S]*?buttonFlags \[(\w+)\]/g)].pop()?.[1] ?? '');
}

const sessions = (log) => log.split('New streaming session started').length - 1;

const adb = (...args) => execFileSync('adb', args, { timeout: 60_000, maxBuffer: 64 << 20 });
const shell = (command) => adb('shell', command).toString();

// What the phone showed when a step failed; the host is still running then, so nothing has changed since
function saveEvidence() {
  const dir = mkdtempSync(join(tmpdir(), 'remote-ultra-phone-'));
  const commands = {
    'screen.png': ['exec-out', 'screencap', '-p'],
    'screen.xml': ['exec-out', 'uiautomator', 'dump', '--windows', '/dev/tty'],
    'windows.txt': ['shell', 'dumpsys window windows; dumpsys activity activities; dumpsys input'],
    'logcat.txt': ['logcat', '-b', 'all', '-d'], // `events` has the life of each screen
  };
  for (const [file, command] of Object.entries(commands)) {
    try {
      writeFileSync(join(dir, file), adb(...command));
    } catch (error) {
      writeFileSync(join(dir, `${file}.failed`), String(error));
    }
  }
  console.error(`phone's state kept in ${dir}`);
}

async function main() {
  const { values: opt } = parseArgs({
    options: {
      apk: { type: 'string' },
      host: { type: 'string' },
      package: { type: 'string', default: 'com.limelight' },
      color: { type: 'string' },
      entries: { type: 'string', default: 'Desktop' },
      entry: { type: 'string', default: 'Desktop' },
      seconds: { type: 'string', default: '20' },
      'switch-to': { type: 'string' },
      'switch-color': { type: 'string' },
      'test-app': { type: 'string' },
      reopen: { type: 'boolean', default: false },
      target37: { type: 'boolean', default: false },
      tunnel: { type: 'boolean', default: false },
      shots: { type: 'string' },
    },
  });
  // Restarts adb's side in the emulator; right after the boot the connection may break once more
  await until('adb runs as root', 60, () => {
    try {
      adb('root');
      adb('wait-for-device');
      return shell('id -u').trim() === '0';
    } catch {
      return false;
    }
  });
  adb('install', '-r', opt.apk);
  if (opt['test-app']) adb('install', '-r', opt['test-app']);
  shell('logcat -c; logcat -G 16M; settings put secure immersive_mode_confirmations confirmed'); // no hint over the picture
  shell('settings put secure show_ime_with_hard_keyboard 1'); // the emulator has one
  // What a CI machine can encode, decode and draw at once; warnings would cover the picture
  const settings = (more = '') => shell(`d=/data/data/${opt.package}; mkdir -p $d/shared_prefs
    echo '<map><string name="video_format">neverh265</string><string name="list_resolution">640x360</string><string name="list_fps">30</string><boolean name="checkbox_disable_warnings" value="true"/>${more}</map>' > $d/shared_prefs/${opt.package}_preferences.xml
    chown -R $(stat -c %u:%g $d) $d/shared_prefs; restorecon -R $d`);
  const PIP = '<boolean name="checkbox_enable_pip" value="true"/>';
  settings(opt['switch-to'] && PIP);

  // The screen, once something on it matches; `uiautomator` fails while the screen changes
  const dump = () => {
    try {
      return nodes(adb('exec-out', 'uiautomator', 'dump', '/dev/tty').toString());
    } catch {
      return [];
    }
  };
  const screen = async (what, seconds, match) => {
    let all = [];
    try {
      return await until(`the phone shows ${what}`, seconds, () => {
        all = dump();
        return all.some(match) && all;
      });
    } catch (error) {
      const seen = all.map(({ text }) => text).filter(Boolean).join(' | ');
      throw new Error(`${error.message}; last seen: ${seen}\n${shell('dumpsys window | grep -E "mCurrentFocus|mFocusedApp"')}`);
    }
  };
  const find = async (what, seconds, match) => (await screen(what, seconds, match)).find(match);
  // Android drops input while a screen opens or closes, so each act repeats until the screen shows its effect
  const repeat = (what, seconds, act, done) => until(what, seconds, async () => {
    await act();
    await sleep(2000);
    const all = dump();
    return all.length > 0 && done(all) && all;
  });
  // Something that goes away when tapped
  const tap = async (what, seconds, match, command = 'input tap') => {
    let { x, y } = await find(what, seconds, match);
    await repeat(`a tap on ${what} works`, 30, () => shell(`${command} ${x} ${y}`), (all) => {
      const still = all.find(match);
      if (still) ({ x, y } = still);
      return !still;
    });
  };
  const starts = (name) => ({ text }) => text.startsWith(name);
  const is = (name) => ({ text }) => text === name;
  const color = () => pixel(adb('exec-out', 'screencap'));
  const streaming = () => /ResumedActivity.*com\.limelight\.Game/.test(shell('dumpsys activity activities'));

  const isHost = ({ text, id }) => text === HOST_NAME && id.endsWith('/grid_text'); // not the title of its app list
  const lock = ({ id }) => id.endsWith('/grid_overlay'); // over a host that is not paired, or offline
  const isHandle = ({ id }) => id.endsWith('/remoteUltraMenuHandle');
  // Back closes an open menu, so only while there is none
  const openMenu = () => repeat('Back opens the menu', 30, () => dump().some(is('Disconnect')) || shell('input keyevent BACK'), (all) => all.some(is('Disconnect')));

  // The app list, then Desktop left running on the host, and the entry opened beside it
  const openBesideDesktop = async (hostLog) => {
    const list = await screen('the monitors', 60, starts(opt.entry));
    const y = (match) => list.find(match)?.y;
    const rows = [is('Monitors'), starts(opt.entry), is('Apps'), is('Desktop')].map(y);
    if (!rows.every((value, i) => i === 0 ? value > 0 : value > rows[i - 1])) throw new Error(`the sections are at ${rows}`);
    if (y(starts(opt['switch-to'])) !== rows[1]) throw new Error('the monitors are not side by side');
    console.log('phone: monitors in their own section');

    shell('input keyevent DPAD_UP ENTER'); // on a heading, where nothing may happen
    await sleep(3000);
    await screen('the monitors', 20, is('Monitors'));
    if (streaming()) throw new Error('a heading opened a stream');
    const sentBefore = hostReport(hostLog()).sent;
    await tap('Desktop', 20, is('Desktop'));
    await until('the host sends the desktop', 60, () => hostReport(hostLog()).sent > sentBefore + 60);
    await openMenu();
    await tap('Disconnect', 30, is('Disconnect'));
    const hold = async (match) => {
      const { x, y } = await find('the app list', 30, match);
      return repeat('a long press opens the menu', 30, () => shell(`input swipe ${x} ${y} ${x} ${y} 1500`), (all) => all.some(is('View Details')));
    };
    // Only once the app knows that Desktop still runs is there something to end
    await until('Desktop offers to resume', 60, async () => {
      const menu = await hold(is('Desktop'));
      shell('input keyevent BACK');
      return menu.some(is('Resume Session'));
    });
    const menu = await hold(starts(opt.entry));
    if (menu.some(({ text }) => /quit/i.test(text))) throw new Error('opening a monitor offers to quit');
    await tap('Open Monitor', 20, is('Open Monitor'));
    console.log('phone: opens a monitor beside the running desktop');
  };

  const tryMenu = async (hostLog, checkClipboardAgain) => {
    const clicks = () => hostLog().split('--begin mouse button packet--').length;

    await tap('the handle', 30, isHandle);
    await find('the current monitor', 30, ({ text }) => text.startsWith(opt.entry) && text.endsWith(', on screen'));
    await tap(opt['switch-to'], 20, starts(opt['switch-to']));
    await until(`the picture of ${opt['switch-to']}`, 60, () => isColor(color(), opt['switch-color']));
    console.log('phone: changes to', opt['switch-to'], 'inside the stream');
    await checkClipboardAgain?.();
    await sleep(5000);

    let before = clicks();
    shell('input tap 640 360');
    await until('a tap beside the closed menu reaches the host', 20, () => clicks() > before);
    await sleep(2000);
    before = clicks();
    await openMenu();
    await tap('Show quality', 30, is('Show quality'));
    const { text } = await find('the quality', 60, ({ text }) => /^360p, [1-9]\d* fps, (Good|Reduced by the network)$/.test(text));
    console.log('phone:', text);
    if (Number(shell('getprop ro.build.version.sdk')) >= 33) {
      shell('input keycombination CTRL_LEFT ALT_LEFT SHIFT_LEFT O');
      await find('the menu from the keyboard', 30, is('Disconnect'));
    } else {
      await openMenu();
    }
    await tap('Hide quality', 30, is('Hide quality'), 'input mouse tap');
    await sleep(3000);
    if (clicks() !== before) throw new Error('the open menu let a click through to the host');
    console.log('phone: the menu works by touch, keys and mouse and keeps them from the host');

    await openMenu();
    await tap('Show keyboard', 30, is('Show keyboard'));
    await until('the keyboard shows', 30, () => /mInputShown=true/.test(shell('dumpsys input_method')));
    shell('input keyevent BACK');
    await until('the keyboard goes', 30, () => !/mInputShown=true/.test(shell('dumpsys input_method')));
    if (!streaming()) throw new Error('hiding the keyboard ended the stream');
    console.log('phone: shows the keyboard');

    await openMenu();
    shell('input keyevent DPAD_DOWN MOVE_END ENTER');
    await find('the app list', 60, is('Desktop'));
    console.log('phone: disconnects with the keyboard');

    // As a shortcut does, still beside the running Desktop
    const { text: name } = await find(opt.entry, 20, starts(opt.entry));
    shell(`am start -n ${opt.package}/com.limelight.ShortcutTrampoline --es Name ${HOST_NAME} --es AppName '${name}'`);
    await until(`the picture of ${opt.entry} from a shortcut`, 60, () => isColor(color(), opt.color));
    console.log('phone: opens a monitor from a shortcut');
    await sleep(5000);
    const layer = () => /\{\S+ (\S)\S* .*remoteUltraLayer/.exec(shell('dumpsys activity top'))?.[1];
    if (layer() !== 'V') throw new Error(`the handle is not shown: ${layer()}`);
    shell('input keyevent HOME');
    await until('the handle hides in picture-in-picture', 30, () => layer() === 'G');
    console.log('phone: nothing over the picture in picture-in-picture');

    shell(`monkey -p ${opt.package} -c android.intent.category.LAUNCHER 1`);
    const inFront = await find('a list', 30, (node) => isHost(node) || starts(opt['switch-to'])(node));
    if (isHost(inFront)) await tap('the host', 30, isHost);
    await tap(opt['switch-to'], 30, starts(opt['switch-to']));
    await until(`the picture of ${opt['switch-to']} after picture-in-picture`, 60, () => isColor(color(), opt['switch-color']));
    console.log('phone: opens the other monitor while one is in picture-in-picture');
  };

  // As on the way to an external monitor
  const changeDisplay = async (hostLog) => {
    const before = sessions(hostLog());
    try {
      for (const change of ['density 320', 'size 800x1200', 'size reset; wm density reset']) {
        shell(`wm ${change}`);
        await sleep(3000); // Android tells the app
        const { sent } = hostReport(hostLog());
        await until(`the stream runs after wm ${change}`, 30, () => hostReport(hostLog()).sent > sent + 60);
        await until(`the picture after wm ${change}`, 30, () => isColor(color(), opt.color));
      }
    } finally {
      shell('wm size reset; wm density reset');
    }
    await turnLargeScreens();
    if (sessions(hostLog()) !== before) throw new Error('a change of the display ended the stream');
    console.log('phone: the stream goes on when the display changes');
  };

  const screenSize = (capture) => [capture.readUInt32LE(0), capture.readUInt32LE(4)];
  const wholePicture = async (width, height, rotation) => {
    const wanted = String(rotation ? [height, width] : [width, height]);
    let seen;
    await until(`the whole picture on ${width}x${height} turned to ${rotation}`, 30, () => {
      const capture = adb('exec-out', 'screencap');
      const turned = Number(/mOverrideDisplayInfo=.*?\brotation (\d)/.exec(shell('dumpsys display'))?.[1]);
      const box = pictureBox(shell('dumpsys activity top'));
      seen = { screen: String(screenSize(capture)), turned, box };
      if (seen.screen !== wanted || turned !== rotation || !box) return false;
      const at = (x, y) => pixel(capture, Math.round(box.left + box.width * x), box.top + y);
      return box.width === screenSize(capture)[0] && Math.abs(box.width * 9 / 16 - box.height) <= 1
        && isColor(at(0.1, 10), opt.color) && isColor(at(0.9, 10), opt.color) && isColor(at(0.1, -10), '000000');
    }).catch((error) => { throw new Error(`${error.message}: ${JSON.stringify(seen)}`); });
  };
  const turnLargeScreens = async () => {
    const free = shell('settings get system accelerometer_rotation').trim();
    try {
      shell('settings put system accelerometer_rotation 0');
      for (const [width, height] of [[802, 802], [1024, 768]]) { // at 160 dpi a pixel is a dp
        shell(`wm size ${width}x${height}; wm density 160`);
        for (const rotation of [0, 1, 0]) {
          shell(`settings put system user_rotation ${rotation}`);
          await wholePicture(width, height, rotation);
        }
      }
    } finally {
      shell(`wm size reset; wm density reset; settings put system user_rotation 0; settings put system accelerometer_rotation ${free}`);
    }
    await until('the phone streams in landscape again', 30, () => {
      const [width, height] = screenSize(adb('exec-out', 'screencap'));
      return width > height && isColor(color(), opt.color);
    });
    console.log('phone: large screens turn freely and show the whole picture');
  };

  // While A is held, a tablet with the gamepad on its screen turns upright and back
  const turnGamepad = async (hostLog) => {
    const [width, height] = [800, 1280];
    const held = () => buttonHeld(hostLog());
    const buttons = (rotation) => until(`the gamepad turned to ${rotation}`, 30, () => {
      const [right, bottom] = rotation ? [height, width] : [width, height];
      const all = gamepadButtons(shell('dumpsys activity top'));
      // Upright all are in the lower half; lying, A is in the upper one. New ones have no size at first
      return all.length > 0 && all.every((box) => box[2] > box[0] && box[0] >= 0 && box[1] >= (rotation ? 0 : bottom / 2) && box[2] <= right && box[3] <= bottom)
        && (!rotation || all[0][1] < bottom / 2) && all;
    });
    const free = shell('settings get system accelerometer_rotation').trim();
    try {
      shell(`settings put system accelerometer_rotation 0; settings put system user_rotation 1; wm size ${width}x${height}; wm density 160`);
      for (const [from, to] of [[1, 0], [0, 1]]) {
        const [[left, top, right, bottom]] = await buttons(from);
        await sleep(3000); // Android gives touches to the turned window
        const a = `${(left + right) >> 1} ${(top + bottom) >> 1}`;
        let down = true;
        const finger = new Promise((resolve) => {
          execFile('adb', ['shell', `input swipe ${a} ${a} 25000`], { timeout: 60_000 }, () => { down = false; resolve(); });
        });
        await until(`the host gets A, turned to ${from}`, 10, held);
        shell(`settings put system user_rotation ${to}`);
        await until(`the host gets A released when turned to ${to}`, 12, () => !held());
        if (!down) throw new Error('the finger was up before the screen turned');
        if (to === 0) await wholePicture(width, height, to);
        await finger;
        if (held()) throw new Error('A stays held after the screen turned');
      }

      // A moved while editing, and the screen turned before the end of it: each window keeps its own places
      const turn = async (rotation) => {
        shell(`settings put system user_rotation ${rotation}`);
        const [a] = await buttons(rotation);
        await sleep(3000);
        return a;
      };
      const [lying, upright] = [await turn(1), await turn(0)];
      const edit = () => shell('input tap 50 50'); // the cogwheel: move, resize, done
      edit();
      const [x, y] = [(upright[0] + upright[2]) >> 1, (upright[1] + upright[3]) >> 1];
      shell(`input swipe ${x} ${y} ${x - 100} ${y} 1000`);
      const lyingAfter = await turn(1);
      const moved = await turn(0);
      if (String(lyingAfter) !== String(lying)) throw new Error(`an edit in portrait moved A in landscape: ${lying} to ${lyingAfter}`);
      if (!(upright[0] - moved[0] > 50)) throw new Error(`the edit was lost when the screen turned: A from ${upright} to ${moved}`);
      edit();
      edit();
      shell('wm size 768x1024');
      await until('A is at its first place in a smaller window', 20, () => gamepadButtons(shell('dumpsys activity top'))[0]?.[0] === 592);
    } finally {
      shell(`wm size reset; wm density reset; settings put system user_rotation 0; settings put system accelerometer_rotation ${free}`);
    }
    console.log('phone: the gamepad turns with a large screen and lets go of its buttons');
  };

  const openPrivacyPolicy = async () => {
    shell(`am start -W -n ${opt.package}/com.limelight.preferences.StreamSettings`);
    const policy = is('Privacy policy');
    await repeat('the settings show the privacy policy', 30, () => shell('input keyevent MOVE_END'), (all) => all.some(policy));
    try {
      shell('wm density 200'); // makes the screen anew, as unfolding may
      await sleep(3000);
      await find('the settings where they were', 20, policy);
    } finally {
      shell('wm density reset');
    }
    await sleep(3000);
    await repeat('the settings show the privacy policy again', 30, () => shell('input keyevent MOVE_END'), (all) => all.some(policy));
    const { x, y } = await find('the privacy policy', 10, policy);
    shell(`input tap ${x} ${y}`);
    // The app's own page, on a phone without a browser
    await until('the privacy policy opens', 20, () => /VIEW dat=https:\/\/github\.com|ResumedActivity.*HelpActivity/.test(shell('dumpsys activity activities')));
    console.log('phone: opens the privacy policy');
  };

  const turnAppList = async (api) => {
    const names = Array.from({ length: 60 }, (_, i) => `Filler ${String(i + 1).padStart(2, '0')}`);
    for (const name of names) await api('POST', 'apps', { name, index: -1 });
    shell(`am force-stop ${opt.package}`); // or a stream left for the settings would come back
    shell(`am start -W --activity-clear-task -n ${opt.package}/com.limelight.PcView`); // the browser with the policy may be in the same task
    await tap('the host', 60, isHost);
    const first = () => dump().map(({ text }) => text).filter((text) => names.includes(text)).sort()[0];
    const free = shell('settings get system accelerometer_rotation').trim();
    try {
      shell('settings put system accelerometer_rotation 0; settings put system user_rotation 0');
      // By touch, as a list then restores its place in another way. Far enough that no turned list shows it at its top
      let top;
      await until('the list of apps is scrolled', 90, async () => {
        shell('input swipe 360 900 360 500 500');
        await sleep(2000);
        top = first();
        return top >= names[24];
      });
      for (const rotation of [1, 0]) {
        shell(`settings put system user_rotation ${rotation}`);
        await until(`the list turns to ${rotation}`, 20, () => {
          const [width, height] = screenSize(adb('exec-out', 'screencap'));
          return (width > height) === Boolean(rotation);
        });
        await sleep(3000);
        await find(`${top} in the list turned to ${rotation}`, 20, is(top));
      }
    } finally {
      shell(`settings put system user_rotation 0; settings put system accelerometer_rotation ${free}`);
    }
    console.log('phone: the list of apps stays where it was when turned');
  };

  // As a tap on the app's icon does: the first time opens the list of hosts, later whatever was in front
  const launcher = () => shell(`monkey -p ${opt.package} -c android.intent.category.LAUNCHER 1`);

  // Only a tunnel leads to the host from here on. The app finds an account in its folder and the mailbox on its own phone
  const useTunnel = async ({ introducer, clientUrl }, { address, api, dir, crashHost }) => {
    const data = `/data/data/${opt.package}`;
    const account = readyAccount({
      hostCertificate: certificateIn(readFileSync(join(dir, 'cert.pem'), 'utf8')),
      clientCertificate: certificateIn(shell(`cat ${data}/files/client.crt`)),
    });
    shell(`am force-stop ${opt.package}`);
    await crashHost(() => writeFileSync(join(dir, 'account.json'), JSON.stringify(account.host)));
    await until('the host reaches the mailbox', 60, async () => (await api('GET', 'account')).connected);
    introducer.hostKey = Buffer.from(account.host.private_key, 'hex');

    const file = join(dir, 'phone-account.json');
    writeFileSync(file, JSON.stringify(account.client));
    shell(`mkdir -p ${data}/no_backup`);
    adb('push', file, `${data}/no_backup/remote_ultra_account.json`);
    shell(`chown -R $(stat -c %u:%g ${data}) ${data}/no_backup; restorecon -R ${data}/no_backup`);
    const { port: mailbox } = new URL(clientUrl);
    adb('reverse', `tcp:${mailbox}`, `tcp:${mailbox}`);
    shell(`setprop debug.remote_ultra.mailbox http://127.0.0.1:${mailbox}`);

    for (const [protocol, ports] of Object.entries(hostPorts(Number(address.split(':')[1])))) {
      for (const port of ports) shell(`iptables -w -A OUTPUT -d 10.0.2.2 -p ${protocol} --dport ${port} -j REJECT`);
    }
    // The other end of the tunnel is on this machine, and with a test's mailbox the app takes only loopback addresses for it
    shell('echo 1 > /proc/sys/net/ipv4/conf/all/route_localnet');
    shell(`iptables -w -t nat -A OUTPUT -d ${LISTEN} -p udp -j DNAT --to-destination 10.0.2.2`);
    shell('iptables -w -t nat -A POSTROUTING -d 10.0.2.2 -p udp -j MASQUERADE');

    launcher();
    await until('the phone reaches the host through the tunnel', 90, () => {
      const all = dump();
      return introducer.tunnels.length && all.some(isHost) && !all.some(lock);
    });
    console.log('phone: reaches the host through the tunnel');
    await tap('the host', 30, isHost);
  };

  const localNetwork = {
    why: is('Access to your local network'),
    blocked: starts('The app has no access to your local network'),
    button: is('Allow access to your local network'),
    async answer(button) {
      await tap('Continue', 60, ({ text }) => /^continue$/i.test(text));
      await tap(`Android's ${button}`, 30, ({ id }) => id.endsWith(`:id/${button}`));
    },
    searches: () => shell('logcat -d -s com.limelight.LimeLog').split('NSD: Service discovery started').length - 1,
    async refuse() {
      launcher();
      await this.answer('permission_deny_button');
      await find('that there is no access', 30, this.blocked);
      shell(`am force-stop ${opt.package}`);
      launcher();
      await find('the same when opened again', 30, this.blocked);
      await sleep(5000);
      const all = await screen('the button', 10, this.button);
      if (all.some(this.why)) throw new Error('the app asks again by itself');
      if (/NSD: Service discovery start/.test(shell('logcat -d -s com.limelight.LimeLog'))) throw new Error('the app searches without access');
      console.log('phone: refused, the app does not search and does not ask again');
    },
    neverAsked() {
      if (!this.searches()) throw new Error('the app does not search');
      if (/remote_ultra_local_network/.test(shell(`cat /data/data/${opt.package}/shared_prefs/*.xml`))) throw new Error('the app asked for the local network');
      console.log('phone: searches without asking for the local network');
    },
    async openSettings() {
      if (!this.searches()) throw new Error('the app does not search although it has access');
      const permission = `${opt.package} android.permission.ACCESS_LOCAL_NETWORK`;
      shell(`pm revoke ${permission}; pm set-permission-flags ${permission} user-set user-fixed`); // this ends the app
      shell(`am start -W --activity-clear-task -n ${opt.package}/com.limelight.PcView`); // not the settings, which were in front
      await tap('the button', 60, this.button);
      await tap('Open settings', 30, ({ text }) => /^open settings$/i.test(text));
      await until("the app's settings open", 20, () => /ResumedActivity.*com\.android\.settings/.test(shell('dumpsys activity activities')));
      shell(`pm grant ${permission}`);
      const before = this.searches();
      shell('input keyevent BACK');
      await until('the app searches again', 30, () => this.searches() > before);
      const all = await screen('the host', 30, isHost);
      if (all.some(this.button)) throw new Error('the button stays although there is access');
      console.log('phone: allowed in the settings, the app searches again');
    },
  };

  // Our app, from its list of hosts
  const reopening = async (hostLog, api, port, checkClipboardAgain) => {
    const started = () => sessions(hostLog());
    const sends = (what, seconds) => {
      const before = hostReport(hostLog()).sent;
      return until(what, seconds, () => hostReport(hostLog()).sent > before + 60);
    };
    const silent = (what) => until(what, 30, async () => {
      const before = hostReport(hostLog()).sent;
      await sleep(2000);
      return hostReport(hostLog()).sent === before;
    });
    // Back in the app, the list of hosts may be in front of the list of entries
    const desktop = async () => {
      const node = await find('a list', 30, ({ text }) => text === 'Desktop' || text === HOST_NAME);
      if (node.text === HOST_NAME) shell(`input tap ${node.x} ${node.y}`);
      return find('the entry Desktop', 30, ({ text }) => text === 'Desktop');
    };
    // With Desktop still running on the host, its entry opens a menu
    const entry = async (running) => {
      const node = await desktop();
      if (!running) return node;
      shell(`input tap ${node.x} ${node.y}`);
      return find('the menu of Desktop', 30, ({ text }) => text === 'Resume Session');
    };
    const open = async (running) => {
      const before = started();
      const { x, y } = await entry(running);
      shell(`input tap ${x} ${y}`);
      return until('the Desktop stream starts', 60, () => started() > before);
    };
    const comesBack = async (what, act) => {
      const before = started();
      await act();
      await until(`the stream comes back ${what}`, 90, () => started() > before);
      await sends(`the stream runs ${what}`, 30);
      await until(`the phone shows the stream ${what}`, 30, async () => {
        shell('dumpsys SurfaceFlinger --timestats -clear -enable');
        await sleep(3000);
        return framesShown(shell('dumpsys SurfaceFlinger --timestats -dump')) >= 30;
      });
      console.log('phone: came back', what);
    };
    const staysClosed = async (what, act) => {
      const before = started();
      await act();
      await silent(`the stream ends ${what}`);
      await sleep(20_000); // longer than the 10 s between two attempts
      if (started() !== before) throw new Error(`the stream came back ${what}`);
      console.log('phone: stayed closed', what);
    };
    const home = () => shell('input keyevent HOME');
    const back = async () => {
      await openMenu();
      await tap('Disconnect', 30, is('Disconnect'));
    };
    // Without `silent`, the phone also refuses to send, which the app notices at once instead of after 10 s
    const network = (flag, { silent: quiet = false } = {}) => {
      const rules = ['INPUT -s 10.0.2.2 -p udp', ...[port - 5, port, port + 21].map((p) => `OUTPUT -d 10.0.2.2 -p tcp --dport ${p}`)];
      if (!quiet) rules.push('OUTPUT -d 10.0.2.2 -p udp');
      for (const rule of rules) shell(`iptables -w ${flag} ${rule} -j DROP`);
    };
    const search = () => find('the search for the host', 40, ({ text }) => text === `Looking for ${HOST_NAME}…`);

    const outage = async (kind) => {
      network('-A', kind);
      await search();
      network('-D', kind);
    };

    if (opt['switch-to']) {
      await tap('the host', 60, isHost);
      await tap(`the entry ${opt.entry}`, 60, starts(opt.entry));
      await until(`the picture of ${opt.entry}`, 60, () => isColor(color(), opt.color));
      await openMenu();
      await tap(opt['switch-to'], 20, starts(opt['switch-to']));
      await until(`the picture of ${opt['switch-to']}`, 60, () => isColor(color(), opt['switch-color']));
      await sends(`${opt['switch-to']} streams`, 30);
      await comesBack('on the monitor changed to', outage);
      await until(`the picture of ${opt['switch-to']} again`, 30, () => isColor(color(), opt['switch-color']));
      await checkClipboardAgain?.();
      await back();
      await silent('the monitor stream ends');
    }
    await open(Boolean(opt['switch-to'])); // left running by the menu's test
    await sends('Desktop streams', 30);
    for (const [what, kind] of [['after the phone could not send', {}], ['after the host fell silent', { silent: true }]]) {
      await comesBack(what, () => outage(kind));
    }
    await comesBack('on return to the app', async () => {
      home();
      await silent('the stream ends in the background');
      launcher();
    });
    await staysClosed('after its user closed it', async () => {
      await back();
      await silent('the stream ends');
      home();
      await sleep(2000);
      launcher();
    });
    await open(true);
    await sends('Desktop streams', 30);
    await staysClosed('after its user cancelled the search', async () => {
      network('-A');
      await search();
      await tap('Cancel', 10, ({ text }) => /^cancel$/i.test(text));
      network('-D');
    });
    await comesBack('after its user left early', async () => {
      const { x, y } = await entry(true);
      const { sent } = hostReport(hostLog());
      shell(`input tap ${x} ${y}; sleep 0.3; input keyevent HOME`);
      console.log('phone: left', hostReport(hostLog()).sent === sent ? 'while it connected' : 'after the first picture');
      await silent('nothing streams in the background');
      launcher();
    });
    await staysClosed('after the host ended it', () => api('POST', 'apps/close', {}));
    await desktop();
    home();
    await until('Android ends the app in the background', 20, () => shell(`am kill ${opt.package}; pidof ${opt.package} || true`).trim() === '');
    launcher();
    await find('the entry Desktop after that', 30, is('Desktop'));
    console.log('phone: the list came back after Android ended the app');
  };

  // Our app, in the list of entries
  const guestEnds = async (api) => {
    const [{ uuid }] = (await api('GET', 'clients/list')).named_certs;
    const access = async (expiresIn) => {
      if (!(await api('POST', 'clients/update', { uuid, expires_in: expiresIn })).status) throw new Error('the host kept the access as it was');
    };
    await access(1);
    await until('the list of entries closes and the host is locked', 60, () => {
      const all = dump();
      return all.some(isHost) && all.some(lock);
    });
    await tap('the host', 30, isHost);
    await find("the host's reason", 30, is('Your access to this computer has ended. Ask its owner to renew it.'));
    await tap('OK', 30, is('OK'));
    await access(0);
    await until('the host is unlocked', 60, () => {
      const all = dump();
      return all.some(isHost) && !all.some(lock);
    });
    await tap('the host', 30, isHost);
    await find('the entry Desktop once renewed', 30, is('Desktop'));
    console.log('phone: says why its access ended, and works again once renewed');
  };

  // The shapes that Google Play asks for: a phone, and a foldable open (square or 4:3) and closed
  const takeShots = async (hostLog) => {
    const demo = (command) => shell(`am broadcast -a com.android.systemui.demo -e command ${command}`);
    shell('settings put global sysui_demo_allowed 1');
    for (const [language, leave, keys] of [['en-US', 'Disconnect', 'Show extra keys'], ['pt-BR', 'Desconectar', 'Mostrar teclas extras']]) {
      const dir = join(opt.shots, language);
      mkdirSync(dir, { recursive: true });
      for (const [shape, size, density] of [['phone', '1080x1920', 420], ['fold-square', '1840x1840', 360], ['fold-wide', '2208x1656', 360], ['fold-cover', '1080x1728', 420]]) {
        const shot = (name) => writeFileSync(join(dir, `${shape}-${name}.png`), adb('exec-out', 'screencap', '-p'));
        shell(`am force-stop ${opt.package}; wm size ${size}; wm density ${density}; cmd locale set-app-locales ${opt.package} --locales ${language}`);
        settings();
        shell(`sed -i 's/640x360/1920x1080/' /data/data/${opt.package}/shared_prefs/${opt.package}_preferences.xml`);
        for (const command of ['exit', 'enter', 'clock -e hhmm 1000', 'battery -e level 100 -e plugged false', 'network -e wifi show -e level 4 -e fully true', 'notifications -e visible false']) demo(command);
        shell('wm user-rotation lock 0'); // the last stream turned it
        await sleep(5000); // the host notices that the app went away
        shell(`am start -W -n ${opt.package}/com.limelight.PcView`);
        await tap('the host', 60, isHost);
        await find('the entry Desktop', 60, is('Desktop'));
        await sleep(5000); // the pictures of the entries
        shot('list');
        const { sent } = hostReport(hostLog());
        await tap(opt.entry, 60, starts(opt.entry));
        await until('the host sends video', 60, () => hostReport(hostLog()).sent > sent + 60);
        await sleep(8000);
        shot('stream');
        await repeat('Back opens the menu', 30, () => dump().some(is(leave)) || shell('input keyevent BACK'), (all) => all.some(is(leave)));
        shot('menu');
        await tap('the extra keys', 30, is(keys));
        await sleep(3000);
        shot('keys');
        console.log('phone: pictures of', language, shape);
      }
    }
    shell('wm size reset; wm density reset');
  };

  const seconds = Number(opt.seconds);
  const keepingEvidence = (run) => (...args) => run(...args).catch((error) => {
    saveEvidence();
    throw error;
  });
  const tunnelRig = opt.tunnel && await startRig({ listen: '127.0.0.1' }); // where the emulator's 10.0.2.2 leads
  if (tunnelRig) process.env.REMOTE_ULTRA_MAILBOX = tunnelRig.hostUrl; // the host inherits it
  const result = await stream({
    host: opt.host, encoder: 'software', hostSettings: {
      sunshine_name: HOST_NAME,
      ...(opt['test-app'] && { keyboard: 'enabled', mouse: 'enabled' }), // no clipboard for clients that may not type
    },
    run: keepingEvidence(async (rig) => {
      const { address, api, hostLog } = rig;
      if (opt.target37) await localNetwork.refuse();
      shell(`am start -W -n ${opt.package}/com.limelight.preferences.AddComputerManually`);
      const hostAddress = `10.0.2.2:${address.split(':')[1]}`; // this machine, seen from the emulator
      const { x, y } = await find('the address field', 60, ({ id }) => id.endsWith('/hostTextView'));
      await until('the address is typed', 30, async () => {
        if (dump().some(({ id, text }) => id.endsWith('/hostTextView') && text === hostAddress)) return true;
        shell(`input tap ${x} ${y}; input keyevent MOVE_END ${'DEL '.repeat(30)}; input text ${hostAddress}`);
        await sleep(1000);
        return false;
      });
      shell('input keyevent ENTER');
      if (opt.target37) {
        await localNetwork.answer('permission_allow_button');
        await tap('the button that adds the host', 30, ({ id }) => id.endsWith('/addPcButton'));
        console.log('phone: allowed, the app reaches the host');
      }
      // Leaving this screen earlier would drop the new host
      await until('the phone adds the host', 60, () => !/ResumedActivity.*AddComputerManually/.test(shell('dumpsys activity activities')));
      launcher();
      // In stock's app that screen closes all dialogs when it goes away, up to 10 s later: the PIN too
      if (opt.package === 'com.limelight') await until('the old screen is gone', 30, () => !/Hist .*AddComputerManually/.test(shell('dumpsys activity activities')));
      // Its lock (or its offline sign): until the app has checked the host, a tap opens a menu instead
      const { x: hostX, y: hostY } = await find('the host, checked', 60, lock);
      shell(`input tap ${hostX} ${hostY}`); // once: `tap` would repeat a lost one in our app too
      // Stock's app redraws its list at each check of the host, every 2 s, and Android drops a tap that this
      // meets (AbsListView.onTouchUp); ours must not. At the second look, as the PIN may be on its way, and
      // only while no pairing waits at the host: a PIN that vanished must fail
      let looks = 0;
      const { text } = await until('the phone shows the PIN', 60, async () => {
        const shown = dump();
        const pin = shown.find((node) => /PIN on the target PC: \d{4}/.test(node.text));
        const host = shown.find(lock);
        if (opt.package === 'com.limelight' && !pin && host && ++looks % 2 === 0 && !(await api('GET', 'pin')).pairings.length) {
          console.log('phone: the tap was lost, tapping again');
          shell(`input tap ${host.x} ${host.y}`);
        }
        return pin;
      });
      const pending = await until('the phone asks to pair', 20, async () => (await api('GET', 'pin')).pairings[0]);
      const answer = await api('POST', 'pin', { pairing_id: pending.id, pin: /: (\d{4})/.exec(text)[1], name: 'phone' });
      if (!answer.status) throw new Error('the phone and the host disagree on the PIN');
      console.log('phone: paired');

      for (const entry of opt.entries.split(',')) await find(`the entry ${entry}`, 60, ({ text }) => text.startsWith(entry));
      console.log('phone: lists', opt.entries);
      if (opt.shots) return takeShots(hostLog);
      if (tunnelRig) await useTunnel(tunnelRig, rig);
      const opened = async (sentBefore) => {
        await until('the host sends video', 60, () => hostReport(hostLog()).sent > sentBefore + 60);
        await sleep(5000); // the app's window opens
      };
      const open = async () => {
        const sentBefore = hostReport(hostLog()).sent;
        await tap(`the entry ${opt.entry}`, 60, starts(opt.entry));
        await opened(sentBefore);
      };
      if (opt['switch-to']) {
        await openBesideDesktop(hostLog);
        await opened(hostReport(hostLog()).sent);
      } else {
        await open();
      }
      shell('dumpsys SurfaceFlinger --timestats -clear -enable');
      const start = { at: Date.now(), sent: hostReport(hostLog()).sent };
      await sleep(seconds * 1000);
      const shown = framesShown(shell('dumpsys SurfaceFlinger --timestats -dump'));
      const elapsed = (Date.now() - start.at) / 1000;
      const report = hostReport(hostLog());
      const measured = { encoder: report.encoder, sentFps: (report.sent - start.sent) / elapsed, shownFps: shown / elapsed, color: color() };
      console.log('phone:', measured);
      const problems = [];
      if (!(measured.shownFps >= 10)) problems.push(`too few frames shown per second: ${measured.shownFps}`);
      if (!isColor(measured.color, opt.color)) problems.push(`the picture is ${measured.color}, not ${opt.color}`);
      if (tunnelRig) {
        const { introducer } = tunnelRig;
        const { connections } = await api('GET', 'connections');
        problems.push(...tunnelProblems({ connections, encrypted: report.encrypted, introducer }));
        if (introducer.proxy.udpFromHost.length < report.sent) problems.push('the stream went around the tunnel');
      }
      if (problems.length) throw new Error(problems.join('; '));
      const ours = opt.package !== 'com.limelight';
      if (ours) await changeDisplay(hostLog);
      const reopen = async (more) => {
        shell(`am force-stop ${opt.package}`);
        settings(more + PIP);
        await sleep(3000); // the host notices, or its frames would count as the next stream's
        shell(`am start -W -n ${opt.package}/com.limelight.PcView`);
        await tap('the host', 60, isHost);
        await open();
      };
      let checkAgain;
      if (opt['test-app']) {
        await checkGestures({
          adb, shell, hostLog,
          reopen,
          resetZoom: async () => {
            await openMenu();
            await tap('Reset zoom', 20, is('Reset zoom'));
          },
        });
        await checkKeyboard({ shell, dump, tap, find, openMenu, isHandle, hostLog, packageName: opt.package });
        // Last: Android shows what is copied over the picture for a while
        checkAgain = await checkClipboard({ shell, packageName: opt.package });
      }
      if (opt['switch-to']) await tryMenu(hostLog, checkAgain);
      if (opt.reopen) {
        shell(`am force-stop ${opt.package}`);
        settings(); // without picture-in-picture, which would go on in the background
        await sleep(3000);
        launcher();
        await reopening(hostLog, api, Number(address.split(':')[1]), checkAgain);
        await guestEnds(api);
      }
      if (opt['test-app']) {
        await reopen('<boolean name="checkbox_show_onscreen_controls" value="true"/>');
        await turnGamepad(hostLog);
      }
      if (ours) {
        await openPrivacyPolicy();
        if (!opt.tunnel) await turnAppList(api); // it ends the app, and with it the tunnel
      }
      if (opt.target37) await localNetwork.openSettings();
      else if (ours && Number(shell('getprop ro.build.version.sdk')) >= 37) localNetwork.neverAsked();
      // Android shows the screen below a crashed one, which looks like a stream that ended
      const crashes = shell('logcat -d -b crash');
      if (crashes.includes(`Process: ${opt.package},`) || crashes.includes(`>>> ${opt.package} <<<`)) throw new Error(`the app crashed:\n${crashes}`);
      return measured;
    }),
  }).finally(() => tunnelRig && tunnelRig.close());
  console.log('PASS', result);
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  main().catch((error) => {
    console.error(`FAIL: ${error.message}`);
    process.exitCode = 1;
  });
}
