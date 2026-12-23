// Moonlight for Android in an emulator against a host on this machine: pairs, checks the app list, streams, counts the
// frames Android showed and compares the colour of the picture. For CI (Linux with KVM); starts neither emulator nor screen.
//   node tooling/e2e-android.mjs --apk <file> --host <sunshine> --color 2060c0 [--package com.limelight] [--entries a,b] [--entry Desktop] [--seconds 20] [--reopen]
// The emulator's image must allow `adb root`. The screen streamed must be of that one colour. `--entries` must all be in
// the app list, `--entry` is streamed; the start of a name is enough. `--package` is the installed name; the activities stay com.limelight.*.
// `--reopen` (our app only) then checks that Desktop comes back after an outage and on return to the app, and stays closed
// once its user or the host ended it.
import { execFileSync } from 'node:child_process';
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
      reopen: { type: 'boolean', default: false },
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

  // The screen, once something on it matches; `uiautomator` fails while the screen changes
  const find = async (what, seconds, match) => {
    let seen;
    try {
      return await until(`the phone shows ${what}`, seconds, () => {
        try {
          const dump = adb('exec-out', 'uiautomator', 'dump', '/dev/tty').toString();
          const found = nodes(dump);
          seen = found.length ? found.map(({ text }) => text).filter(Boolean).join(' | ') : dump;
          return found.find(match);
        } catch (error) {
          seen = error.message;
          return null;
        }
      });
    } catch (error) {
      throw new Error(`${error.message}; last seen: ${seen}\n${shell('dumpsys window | grep -E "mCurrentFocus|mFocusedApp"')}`);
    }
  };
  const tap = async (...args) => {
    const { x, y } = await find(...args);
    shell(`input tap ${x} ${y}`);
  };

  // As a tap on the app's icon does: the first time opens the list of hosts, later whatever was in front
  const launcher = () => shell(`monkey -p ${opt.package} -c android.intent.category.LAUNCHER 1`);

  // Our app on the host's Desktop entry, from the screen of the entry streamed before
  const reopening = async (hostLog, api, port) => {
    const started = () => hostLog().split('New streaming session started').length - 1;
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
    const back = () => shell('input keyevent BACK');
    // Without `silent`, the phone also refuses to send, which the app notices at once instead of after 10 s
    const network = (flag, { silent: quiet = false } = {}) => {
      const rules = ['INPUT -s 10.0.2.2 -p udp', ...[port - 5, port, port + 21].map((p) => `OUTPUT -d 10.0.2.2 -p tcp --dport ${p}`)];
      if (!quiet) rules.push('OUTPUT -d 10.0.2.2 -p udp');
      for (const rule of rules) shell(`iptables -w ${flag} ${rule} -j DROP`);
    };
    const search = () => find('the search for the host', 40, ({ text }) => text === `Looking for ${HOST_NAME}…`);

    back();
    await silent('the first stream ends');
    await open(false);
    await sends('Desktop streams', 30);
    for (const [what, kind] of [['after the phone could not send', {}], ['after the host fell silent', { silent: true }]]) {
      await comesBack(what, async () => {
        network('-A', kind);
        await search();
        network('-D', kind);
      });
    }
    await comesBack('on return to the app', async () => {
      home();
      await silent('the stream ends in the background');
      launcher();
    });
    await staysClosed('after its user closed it', async () => {
      back();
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
  };

  const seconds = Number(opt.seconds);
  const result = await stream({
    host: opt.host, encoder: 'software', hostSettings: { sunshine_name: HOST_NAME },
    run: async ({ address, api, hostLog }) => {
      shell(`am start -W -n ${opt.package}/com.limelight.preferences.AddComputerManually`);
      await tap('the address field', 60, ({ id }) => id.endsWith('/hostTextView'));
      shell(`input text 10.0.2.2:${address.split(':')[1]}`); // this machine, seen from the emulator
      shell('input keyevent ENTER');
      // Leaving this screen earlier would drop the new host
      await until('the phone adds the host', 60, () => !/ResumedActivity.*AddComputerManually/.test(shell('dumpsys activity activities')));
      launcher();
      // That screen closes all dialogs of the app when it goes away, up to 10 s later: the PIN too
      await until('the old screen is gone', 30, () => !/Hist .*AddComputerManually/.test(shell('dumpsys activity activities')));
      await tap('the host', 60, ({ text }) => text === HOST_NAME);
      const { text } = await find('the PIN', 60, (node) => /PIN on the target PC: \d{4}/.test(node.text));
      const pending = await until('the phone asks to pair', 20, async () => (await api('GET', 'pin')).pairings[0]);
      const answer = await api('POST', 'pin', { pairing_id: pending.id, pin: /: (\d{4})/.exec(text)[1], name: 'phone' });
      if (!answer.status) throw new Error('the phone and the host disagree on the PIN');
      console.log('phone: paired');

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
      if (opt.reopen) await reopening(hostLog, api, Number(address.split(':')[1]));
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
