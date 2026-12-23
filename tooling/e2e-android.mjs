// Stock Moonlight for Android in an emulator against a host on this machine: pairs, opens the app list, streams, counts
// the frames Android showed and compares the colour in the middle of the picture. Meant for CI (Linux with KVM).
//   node tooling/e2e-android.mjs --apk <moonlight.apk> --host <sunshine> --client <moonlight> --color 2060c0 [--entries a,b] [--entry Desktop] [--seconds 20]
// Needs a running emulator whose image allows `adb root`, and a screen of that one colour. `--entries` must all be in the
// app list, `--entry` is streamed. The desktop client only pairs first, as in every rig of e2e-stream.mjs.
import { execFileSync } from 'node:child_process';
import { setTimeout as sleep } from 'node:timers/promises';
import { fileURLToPath } from 'node:url';
import { parseArgs } from 'node:util';
import { hostReport, stream, until } from './e2e-stream.mjs';

const PACKAGE = 'com.limelight';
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
  return Math.max(0, ...layers.filter(([, name]) => name.includes(PACKAGE)).map(([, , frames]) => Number(frames)));
}

// `screencap` without -p: width, height, format and color space (4 bytes each), then RGBA.
export function middlePixel(raw) {
  const [width, height] = [raw.readUInt32LE(0), raw.readUInt32LE(4)];
  return [...raw.subarray(16 + 4 * (width * (height >> 1) + (width >> 1))).subarray(0, 3)];
}

const adb = (...args) => execFileSync('adb', args, { timeout: 60_000, maxBuffer: 64 << 20 });
const shell = (command) => adb('shell', command).toString();

async function main() {
  const { values: opt } = parseArgs({
    options: {
      apk: { type: 'string' },
      host: { type: 'string' },
      client: { type: 'string' },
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
  shell(`d=/data/data/${PACKAGE}; mkdir -p $d/shared_prefs
    echo '<map><string name="video_format">neverh265</string><string name="list_resolution">640x360</string><string name="list_fps">30</string><boolean name="checkbox_disable_warnings" value="true"/></map>' > $d/shared_prefs/${PACKAGE}_preferences.xml
    chown -R $(stat -c %u:%g $d) $d/shared_prefs; restorecon -R $d`);

  // The screen, once something on it matches; `uiautomator` fails while the screen changes
  const find = (what, seconds, match) => until(`the phone shows ${what}`, seconds, () => {
    try {
      return nodes(adb('exec-out', 'uiautomator', 'dump', '/dev/tty').toString()).find(match);
    } catch {
      return null;
    }
  });
  const tap = async (...args) => {
    const { x, y } = await find(...args);
    shell(`input tap ${x} ${y}`);
  };

  const seconds = Number(opt.seconds);
  const result = await stream({
    host: opt.host, client: opt.client, stockClient: true, encoder: 'software', hostSettings: { sunshine_name: HOST_NAME },
    run: async ({ address, api, hostLog }) => {
      shell(`am start -W -n ${PACKAGE}/.preferences.AddComputerManually`);
      await tap('the address field', 60, ({ id }) => id.endsWith('/hostTextView'));
      shell(`input text 10.0.2.2:${address.split(':')[1]}`); // this machine, seen from the emulator
      shell('input keyevent ENTER');
      await sleep(5000);
      shell(`am start -W -n ${PACKAGE}/.PcView`);
      await tap('the host', 60, ({ text }) => text === HOST_NAME);
      const { text } = await find('the PIN', 60, (node) => /PIN on the target PC: \d{4}/.test(node.text));
      const pending = await until('the phone asks to pair', 20, async () => (await api('GET', 'pin')).pairings[0]);
      const answer = await api('POST', 'pin', { pairing_id: pending.id, pin: /: (\d{4})/.exec(text)[1], name: 'phone' });
      if (!answer.status) throw new Error('the phone and the host disagree on the PIN');
      console.log('phone: paired');

      for (const entry of opt.entries.split(',')) await find(`the entry ${entry}`, 60, (node) => node.text === entry);
      console.log('phone: lists', opt.entries);
      const sentBefore = hostReport(hostLog()).sent;
      await tap(`the entry ${opt.entry}`, 20, (node) => node.text === opt.entry);
      await until('the host sends video', 60, () => hostReport(hostLog()).sent > sentBefore + 60);
      await sleep(5000);
      shell('dumpsys SurfaceFlinger --timestats -clear -enable');
      const start = { at: Date.now(), sent: hostReport(hostLog()).sent };
      await sleep(seconds * 1000);
      const DUMP = shell('dumpsys SurfaceFlinger --timestats -dump');
      console.log(DUMP.split('\n').filter((l) => /^(layerName|totalFrames|displayRefresh|droppedFrames|averageFPS|uid|statsStart|statsEnd|missed|clientC)/.test(l.trim())).join('\n'));
      try { console.log(nodes(adb('exec-out', 'uiautomator', 'dump', '/dev/tty').toString()).filter((n) => n.text || n.id)); } catch (e) { console.log(e.message); }
      console.log(shell('dumpsys window | grep -E "mCurrentFocus|mFocusedApp"; dumpsys SurfaceFlinger --list | grep -i limelight'));
      const shown = framesShown(DUMP);
      const elapsed = (Date.now() - start.at) / 1000;
      const report = hostReport(hostLog());
      const RAW = adb('exec-out', 'screencap'); const [W, H] = [RAW.readUInt32LE(0), RAW.readUInt32LE(4)];
      for (const fy of [0.05, 0.3, 0.5, 0.7, 0.95]) console.log('phone', W, H, fy, [0.05, 0.3, 0.5, 0.7, 0.95].map((fx) => [...RAW.subarray(16 + 4 * (W * Math.floor(H * fy) + Math.floor(W * fx))).subarray(0, 3)].join(',')).join(' '));
      const X = execFileSync('xwd', ['-root', '-silent'], { maxBuffer: 64 << 20 }).subarray(-1280 * 720 * 4);
      for (const fy of [0.05, 0.3, 0.5, 0.7, 0.95]) console.log('host', fy, [0.05, 0.3, 0.5, 0.7, 0.95].map((fx) => [...X.subarray(4 * (1280 * Math.floor(720 * fy) + Math.floor(1280 * fx))).subarray(0, 3)].join(',')).join(' '));
      try { console.log(execFileSync('xwininfo', ['-root', '-tree']).toString()); } catch (e) { console.log(e.message); }
      const pixel = middlePixel(RAW);
      const measured = { encoder: report.encoder, sentFps: (report.sent - start.sent) / elapsed, shownFps: shown / elapsed, pixel };
      console.log('phone:', measured);
      const wanted = [...Buffer.from(opt.color, 'hex')];
      const problems = [];
      if (!(measured.shownFps >= 10)) problems.push(`too few frames shown per second: ${measured.shownFps}`);
      if (!pixel.every((value, i) => Math.abs(value - wanted[i]) <= 24)) problems.push(`the picture is ${pixel}, not ${wanted}`);
      if (problems.length) throw new Error(problems.join('; '));
      return measured;
    },
  });
  console.log('PASS', result);
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  main().catch((error) => {
    console.error(`FAIL: ${error.message}`);
    process.exitCode = 1;
  });
}
