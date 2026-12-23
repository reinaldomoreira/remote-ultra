// Moonlight for Android in an emulator against a host on this machine: pairs, checks the app list, streams, counts the
// frames Android showed and compares the colour of the picture. For CI (Linux with KVM); starts neither emulator nor screen.
//   node tooling/e2e-android.mjs --apk <file> --host <sunshine> --color 2060c0 [--package com.limelight] [--entries a,b] [--entry Desktop] [--seconds 20]
// The emulator's image must allow `adb root`. The screen streamed must be of that one colour. `--entries` must all be in
// the app list, `--entry` is streamed; the start of a name is enough. `--package` is the installed name; the activities stay com.limelight.*.
import { execFileSync } from 'node:child_process';
import { mkdtempSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { setTimeout as sleep } from 'node:timers/promises';
import { fileURLToPath } from 'node:url';
import { parseArgs } from 'node:util';
import { hostReport, stream, until } from './e2e-stream.mjs';

const HOST_NAME = 'e2e-host';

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
// Off the middle, where the host's mouse pointer is.
export function pixel(raw) {
  const [width, height] = [raw.readUInt32LE(0), raw.readUInt32LE(4)];
  const start = 16 + 4 * (width * (height >> 2) + (width >> 2));
  return [0, 1, 2].map((i) => raw[start + i]); // undefined, never a match, in a picture cut short
}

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
  shell('logcat -G 16M; settings put secure immersive_mode_confirmations confirmed'); // no hint over the picture
  // What a CI machine can encode, decode and draw at once; warnings would cover the picture
  shell(`d=/data/data/${opt.package}; mkdir -p $d/shared_prefs
    echo '<map><string name="video_format">neverh265</string><string name="list_resolution">640x360</string><string name="list_fps">30</string><boolean name="checkbox_disable_warnings" value="true"/></map>' > $d/shared_prefs/${opt.package}_preferences.xml
    chown -R $(stat -c %u:%g $d) $d/shared_prefs; restorecon -R $d`);

  // `uiautomator` fails while the screen changes
  const screen = () => {
    try {
      return nodes(adb('exec-out', 'uiautomator', 'dump', '/dev/tty').toString());
    } catch {
      return [];
    }
  };
  const find = (what, seconds, match) => until(`the phone shows ${what}`, seconds, () => screen().find(match));
  const tap = async (...args) => {
    const { x, y } = await find(...args);
    shell(`input tap ${x} ${y}`);
  };

  const seconds = Number(opt.seconds);
  const keepingEvidence = (run) => (...args) => run(...args).catch((error) => {
    saveEvidence();
    throw error;
  });
  const result = await stream({
    host: opt.host, encoder: 'software', hostSettings: { sunshine_name: HOST_NAME },
    run: keepingEvidence(async ({ address, api, hostLog }) => {
      shell(`am start -W -n ${opt.package}/com.limelight.preferences.AddComputerManually`);
      await tap('the address field', 60, ({ id }) => id.endsWith('/hostTextView'));
      shell(`input text 10.0.2.2:${address.split(':')[1]}`); // this machine, seen from the emulator
      shell('input keyevent ENTER');
      // Leaving this screen earlier would drop the new host
      await until('the phone adds the host', 60, () => !/ResumedActivity.*AddComputerManually/.test(shell('dumpsys activity activities')));
      shell(`am start -W -n ${opt.package}/com.limelight.PcView`);
      // In stock's app that screen closes all dialogs when it goes away, up to 10 s later: the PIN too
      if (opt.package === 'com.limelight') await until('the old screen is gone', 30, () => !/Hist .*AddComputerManually/.test(shell('dumpsys activity activities')));
      // Its lock (or its offline sign): until the app has checked the host, a tap opens a menu instead
      const lock = ({ id }) => id.endsWith('/grid_overlay');
      const online = await find('the host, checked', 60, lock);
      // TEMPORARY: a tap that meets the next result of the app's check of the host
      if (process.env.AIM) shell(`logcat -T 1 -s com.limelight.LimeLog | while read l; do case "$l" in *'Starting parallel'*) sleep ${process.env.AIM}; input tap ${online.x} ${online.y}; break;; esac; done`);
      else shell(`input tap ${online.x} ${online.y}`);
      // Stock's app redraws its list at each check of the host, every 2 s, and Android drops a tap that this
      // meets (AbsListView.onTouchUp); ours must not. At the second look, as the PIN may be on its way, and
      // only while no pairing waits at the host: a PIN that vanished must fail
      let looks = 0;
      const { text } = await until('the phone shows the PIN', 60, async () => {
        const shown = screen();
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
      if (process.env.PAIR_ONLY) return 'paired'; // TEMPORARY

      for (const entry of opt.entries.split(',')) await find(`the entry ${entry}`, 60, ({ text }) => text.startsWith(entry));
      console.log('phone: lists', opt.entries);
      const sentBefore = hostReport(hostLog()).sent;
      await tap(`the entry ${opt.entry}`, 20, ({ text }) => text.startsWith(opt.entry));
      await until('the host sends video', 60, () => hostReport(hostLog()).sent > sentBefore + 60);
      await sleep(5000); // the app's window opens
      shell('dumpsys SurfaceFlinger --timestats -clear -enable');
      const start = { at: Date.now(), sent: hostReport(hostLog()).sent };
      await sleep(seconds * 1000);
      const shown = framesShown(shell('dumpsys SurfaceFlinger --timestats -dump'));
      const elapsed = (Date.now() - start.at) / 1000;
      const report = hostReport(hostLog());
      const measured = { encoder: report.encoder, sentFps: (report.sent - start.sent) / elapsed, shownFps: shown / elapsed, color: pixel(adb('exec-out', 'screencap')) };
      console.log('phone:', measured);
      const wanted = [...Buffer.from(opt.color, 'hex')];
      const problems = [];
      if (!(measured.shownFps >= 10)) problems.push(`too few frames shown per second: ${measured.shownFps}`);
      // Android and the video each shift colours a little
      if (!measured.color.every((value, i) => Math.abs(value - wanted[i]) <= 40)) problems.push(`the picture is ${measured.color}, not ${wanted}`);
      if (problems.length) throw new Error(problems.join('; '));
      return measured;
    }),
  });
  console.log('PASS', result);
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  main().catch((error) => {
    console.error(`FAIL: ${error.message}`);
    process.exitCode = 1;
  });
}
