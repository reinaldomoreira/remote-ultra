// The client's microphone through to an app on the host, unattended, on one machine:
//   Linux, with PulseAudio, xdotool and xwininfo:
//     xvfb-run -a -s '-screen 0 1280x720x24' node tooling/e2e-microphone.mjs --host /usr/bin/sunshine --client <AppRun>
//   macOS, with BlackHole 2ch, sox and Xcode, as --host and --client the programs inside the .app folders
// The default input must play a steady tone of 400 Hz, and the default output be another device: the host streams its
// sound, which on Linux must not hold the tone. .github/workflows/ci.yaml sets both up. Presses keys in the client's
// window, so it needs an X server of its own on Linux, and a Mac that nobody uses.
import { execFileSync, spawnSync } from 'node:child_process';
import { mkdtempSync, readFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { setTimeout as sleep } from 'node:timers/promises';
import { fileURLToPath } from 'node:url';
import { parseArgs } from 'node:util';
import { stream, until } from './e2e-stream.mjs';

const RATE = 48000;
const HZ = 400;
const WINDOW = RATE / 50; // 20 ms, one packet: whole periods of the tone
const SOURCE = 'remote-ultra-microphone';
const { name: CLIENT_NAME } = JSON.parse(readFileSync(new URL('../packaging/brand.json', import.meta.url), 'utf8'));

// How well 16-bit samples hold the tone: its amplitude (1 = full scale), its share of all the sound, and the
// percentage of 20 ms windows where it is missing. The first two are medians of the windows.
export function toneReport(samples) {
  const windows = [];
  for (let start = 0; start + WINDOW <= samples.length; start += WINDOW) {
    let sin = 0;
    let cos = 0;
    let power = 0;
    for (let i = 0; i < WINDOW; i++) {
      const sample = samples[start + i] / 32768;
      sin += sample * Math.sin((2 * Math.PI * HZ * i) / RATE);
      cos += sample * Math.cos((2 * Math.PI * HZ * i) / RATE);
      power += (sample * sample) / WINDOW;
    }
    const amplitude = (2 * Math.hypot(sin, cos)) / WINDOW;
    windows.push({ amplitude, share: power ? amplitude ** 2 / 2 / power : 0 });
  }
  const median = (values) => values.sort((a, b) => a - b)[values.length >> 1] ?? 0;
  const amplitude = median(windows.map((window) => window.amplitude));
  const missing = windows.filter((window) => window.amplitude <= amplitude / 2).length;
  return { amplitude, share: median(windows.map((window) => window.share)), missingPercent: (100 * missing) / (windows.length || 1) };
}

// Why the recording does not hold the tone, as messages.
export function toneProblems({ amplitude, share, missingPercent }) {
  if (!(amplitude > 0.05)) return [`the tone is not there: amplitude ${amplitude}`];
  const out = [];
  if (!(share > 0.9)) out.push(`something else than the tone: it is ${Math.round(share * 100)}% of the sound`);
  if (!(missingPercent < 5)) out.push(`the tone is interrupted: ${missingPercent}% is missing`);
  return out;
}

// 16-bit samples of a recording, one array per channel, without its start
function samples({ stdout, stderr }, seconds, channels = 1) {
  const all = new Int16Array(stdout.buffer.slice(stdout.byteOffset, stdout.byteOffset + (stdout.length & ~1)));
  if (all.length < (RATE * channels * seconds) / 2) throw new Error(`recorded only ${all.length} samples: ${stderr}`);
  return Array.from({ length: channels }, (_, channel) => all.filter((_, i) => i % channels === channel).subarray(RATE / 2));
}

function linux() {
  const pactl = (...args) => execFileSync('pactl', args, { encoding: 'utf8' }).trim();
  const rows = (what) => pactl('list', 'short', what).split('\n').map((line) => line.split('\t'));
  const record = (source, seconds) => samples(spawnSync('timeout', [
    String(seconds), 'parec', `--device=${source}`, '--format=s16le', `--rate=${RATE}`, '--channels=1', '--latency-msec=20',
  ], { maxBuffer: 2 ** 28 }), seconds);
  // The host's virtual microphone exists only while it is on
  const offered = () => rows('sources').some(([, name]) => name === SOURCE);
  return {
    clientEnv: { SDL_AUDIODRIVER: 'pulseaudio' },
    offered,
    // Whether any program records the default input
    isRecorded() {
      const name = pactl('get-default-source');
      const [index] = rows('sources').find((source) => source[1] === name);
      return rows('source-outputs').some(([, source]) => source === index);
    },
    record: (seconds) => record(SOURCE, seconds),
    off: () => until('the microphone goes away', 10, () => !offered()),
    checkEcho() {
      const { amplitude } = toneReport(record('@DEFAULT_MONITOR@', 2)[0]);
      if (amplitude > 0.001) throw new Error(`the host streams the microphone back: amplitude ${amplitude}`);
    },
    async press(keys) {
      const windows = execFileSync('xwininfo', ['-root', '-tree'], { encoding: 'utf8' });
      const window = new RegExp(` (0x[0-9a-f]+) "[^"]* - ${CLIENT_NAME}"`).exec(windows);
      if (!window) throw new Error(`the stream has no window:\n${windows}`);
      execFileSync('xdotool', ['windowfocus', window[1]]);
      for (const key of keys) {
        await sleep(500);
        execFileSync('xdotool', ['key', key === 'menu' ? 'ctrl+alt+shift+o' : key]);
      }
    },
  };
}

function macos() {
  const recorders = join(mkdtempSync(join(tmpdir(), 'remote-ultra-recorders-')), 'recorders');
  execFileSync('swiftc', ['-o', recorders, fileURLToPath(new URL('macos-recorders.swift', import.meta.url))], { stdio: 'inherit' });
  const KEYS = { Up: 'key code 126', Return: 'key code 36', menu: `
    key down control
    key down option
    key down shift
    key code 31
    key up shift
    key up option
    key up control` };
  return {
    clientEnv: { SDL_AUDIODRIVER: 'coreaudio' },
    // The host would press the keys of the menu's shortcut again on the same desktop, in the client's window: map them to none
    hostSettings: { keybindings: '[0xA0, 0, 0xA2, 0, 0xA4, 0]' },
    offered: () => true, // the driver is always there
    isRecorded: (client) => { const o = execFileSync(recorders, { encoding: 'utf8' }); console.log('TRIAL', client, JSON.stringify(o)); return o.split('\n').includes(String(client)); },
    record: (seconds) => samples(spawnSync('sox', [
      '-q', '-t', 'coreaudio', 'BlackHole 2ch', '-t', 'raw', '-e', 'signed', '-b', '16', '-r', String(RATE), '-c', '2', '-', 'trim', '0', String(seconds),
    ], { maxBuffer: 2 ** 28, timeout: 60_000 }), seconds, 2),
    off() {
      const amplitude = Math.max(...this.record(2).map((channel) => toneReport(channel).amplitude));
      if (amplitude > 0.001) throw new Error(`the microphone still sounds when off: amplitude ${amplitude}`);
    },
    checkEcho() {}, // here the host hears the program that plays the tone as well
    async press(keys, client) {
      execFileSync('osascript', ['-e', `tell application "System Events"
        set frontmost of (first process whose unix id is ${client}) to true
        ${keys.map((key) => `delay 0.5\n${KEYS[key]}`).join('\n')}
      end tell`], { stdio: 'inherit', timeout: 60_000 });
    },
  };
}

async function useMicrophone(system, client) {
  const isOn = () => system.isRecorded(client);
  // The menu item above the two for files and *Quit*, as a user would choose it
  const toggle = () => system.press(['menu', 'Up', 'Up', 'Up', 'Up', 'Return'], client);

  await sleep(2000); // a stream settles
  if (isOn()) throw new Error('the microphone was on before anyone turned it on');
  await system.off();

  for (const turn of ['first', 'second']) {
    await toggle();
    await until(`the ${turn} microphone`, 30, () => isOn() && system.offered());
    const reports = system.record(10).map(toneReport);
    console.log(`microphone, ${turn} time on, each channel:`, reports);
    const problems = reports.flatMap(toneProblems);
    if (problems.length) throw new Error(problems.join('; '));
    if (!isOn()) throw new Error('the client stopped recording');
    system.checkEcho();

    await toggle();
    await until('the client stops recording', 10, () => !isOn());
    await system.off();
    console.log('microphone: off');
  }
}

async function main() {
  const { values } = parseArgs({ options: { host: { type: 'string' }, client: { type: 'string' } } });
  const system = process.platform === 'darwin' ? macos() : linux();
  const options = {
    ...values, seconds: 25, codec: 'H.264', encoder: 'software', decoder: 'software',
    hostSettings: { ...system.hostSettings, keyboard: 'enabled' }, // a host that refuses typing refuses the microphone
    clientEnv: system.clientEnv,
  };
  const fps = ({ sent, captured, decodedFps, renderedFps }) => ({ sent, captured, decodedFps, renderedFps });
  console.log('stream, microphone off:', fps(await stream(options)));
  const { hostLog, ...report } = await stream({ ...options, onStreaming: ({ launcherPid }) => useMicrophone(system, launcherPid) });
  console.log('stream, microphone on most of the time:', fps(report));
  if (/may hear its own microphone/.test(hostLog)) throw new Error('the host streams the microphone back');
  console.log('PASS');
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  main().catch((error) => {
    console.error(`FAIL: ${error.message}`);
    process.exitCode = 1;
  });
}
