// The client's microphone through to an app on the host, unattended, on one Linux machine with PulseAudio, xdotool and xwininfo:
//   xvfb-run -a -s '-screen 0 1280x720x24' node tooling/e2e-microphone.mjs --host /usr/bin/sunshine --client <AppRun>
// The default input must play a steady tone of 400 Hz, and the default output be another device: the host streams its
// sound, which must not hold the tone. .github/workflows/ci.yaml sets both up. Presses keys in the client's window, so
// it needs an X server of its own.
import { execFileSync, spawnSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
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

// `from` is a device, or an option of parec that names something else to record
export function record(from, seconds) {
  const { stdout, stderr } = spawnSync('timeout', [
    String(seconds), 'parec', from.startsWith('--') ? from : `--device=${from}`, '--format=s16le', `--rate=${RATE}`, '--channels=1', '--latency-msec=20',
  ], { maxBuffer: 2 ** 28 });
  const samples = new Int16Array(stdout.buffer.slice(stdout.byteOffset, stdout.byteOffset + (stdout.length & ~1)));
  if (samples.length < (RATE * seconds) / 2) throw new Error(`recorded only ${samples.length} samples of ${from}: ${stderr}`);
  return samples.subarray(RATE / 2); // without the start of the recording
}

const pactl = (...args) => execFileSync('pactl', args, { encoding: 'utf8' }).trim();
const rows = (what) => pactl('list', 'short', what).split('\n').map((line) => line.split('\t'));

const exists = () => rows('sources').some(([, name]) => name === SOURCE);

// Whether any program records the default input
function isRecorded() {
  const name = pactl('get-default-source');
  const [index] = rows('sources').find((source) => source[1] === name);
  return rows('source-outputs').some(([, source]) => source === index);
}

// Into the window with this id of an X server
export async function press(window, ...keys) {
  execFileSync('xdotool', ['windowfocus', window]);
  for (const key of keys) {
    await sleep(500);
    execFileSync('xdotool', ['key', key]);
  }
}

// The menu item above the two for files and *Quit*, as a user would choose it
async function toggle() {
  const windows = execFileSync('xwininfo', ['-root', '-tree'], { encoding: 'utf8' });
  const window = new RegExp(` (0x[0-9a-f]+) "[^"]* - ${CLIENT_NAME}"`).exec(windows);
  if (!window) throw new Error(`the stream has no window:\n${windows}`);
  await press(window[1], 'ctrl+alt+shift+o', 'Up', 'Up', 'Up', 'Up', 'Return');
}

async function useMicrophone() {
  await sleep(2000); // a stream settles
  if (exists() || isRecorded()) throw new Error('the microphone was on before anyone turned it on');

  for (const turn of ['first', 'second']) {
    await toggle();
    await until(`the ${turn} microphone`, 30, exists);
    const report = toneReport(record(SOURCE, 10));
    console.log(`microphone, ${turn} time on:`, report);
    const problems = toneProblems(report);
    if (problems.length) throw new Error(problems.join('; '));

    if (!isRecorded()) throw new Error('the tone does not come from the default input');
    const { amplitude } = toneReport(record('@DEFAULT_MONITOR@', 2));
    if (amplitude > 0.001) throw new Error(`the host streams the microphone back: amplitude ${amplitude}`);

    await toggle();
    await until('the client stops recording and the microphone goes away', 10, () => !isRecorded() && !exists());
    console.log('microphone: off');
  }
}

async function main() {
  const { values } = parseArgs({ options: { host: { type: 'string' }, client: { type: 'string' } } });
  const options = {
    ...values, seconds: 25, codec: 'H.264', encoder: 'software', decoder: 'software',
    hostSettings: { keyboard: 'enabled' }, // a host that refuses typing refuses the microphone
    clientEnv: { SDL_AUDIODRIVER: 'pulseaudio' },
  };
  const fps = ({ sent, captured, decodedFps, renderedFps }) => ({ sent, captured, decodedFps, renderedFps });
  console.log('stream, microphone off:', fps(await stream(options)));
  console.log('stream, microphone on most of the time:', fps(await stream({ ...options, onStreaming: useMicrophone })));
  console.log('PASS');
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  main().catch((error) => {
    console.error(`FAIL: ${error.message}`);
    process.exitCode = 1;
  });
}
