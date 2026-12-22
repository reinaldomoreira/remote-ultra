// Several real streams on one machine, unattended, on top of e2e-stream.mjs and with its rules and limits:
//   node tooling/e2e-sessions.mjs monitors|reconnect [--seconds 20] [--codec H.264] [--host <sunshine>] [--client <moonlight>]
// monitors: two monitors of this machine at once, each in its own client, then the desktop beside one. Needs two monitors.
// reconnect: a stream must survive a 15 s outage, and must stay closed once the host ends it.
import { spawnSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { setTimeout as sleep } from 'node:timers/promises';
import { fileURLToPath } from 'node:url';
import { parseArgs } from 'node:util';
import { CLIENT, HOST, stream, until, videoStats } from './e2e-stream.mjs';

const MIN_FPS = 50; // of 60
const OUTAGE = { after: 15, seconds: 15 };
const STAYS_CLOSED_SECONDS = 30;

// The monitors in what `Moonlight list <host> --csv` prints: [{ number, name, id }].
export function monitors(csv) {
  return [...csv.matchAll(/^"(Monitor (\d+)\b.*)",(\d+),/gm)]
    .map(([, name, number, id]) => ({ number: Number(number), name, id }));
}

// The displays the host lists in its log, by device id: { name: '\\\\.\\DISPLAY1', x, y }. The last list wins.
export function displays(log) {
  const found = {};
  for (const device of log.split('"device_id": ').slice(1)) {
    const id = /^"(.+?)"/.exec(device)?.[1];
    const name = /"display_name": (".*?")/.exec(device)?.[1];
    const origin = /"origin_point": \{\s*"x": (-?\d+),\s*"y": (-?\d+)/.exec(device);
    if (id && name && origin) found[id] = { name: JSON.parse(name), x: Number(origin[1]), y: Number(origin[2]) };
  }
  return found;
}

// The monitor sessions in the host's log, in order, each with the place of the display that it captured first,
// counted from the top left corner of all displays: [{ device, x, y }].
export function pinnedSessions(log) {
  return log.split('Session pinned to monitor [').slice(1).map((part) => {
    const place = /Offset\s*: (-?\d+)x(-?\d+)/.exec(part);
    return { device: part.slice(0, part.indexOf(']')), x: place ? Number(place[1]) : NaN, y: place ? Number(place[2]) : NaN };
  });
}

// Why a session captured another display than its own, or null.
export function wrongDisplay({ device, x, y }, known) {
  const own = known[device];
  if (!own) return `the host does not list the monitor ${device}`;
  const all = Object.values(known);
  const left = own.x - Math.min(...all.map((display) => display.x));
  const top = own.y - Math.min(...all.map((display) => display.y));
  return x === left && y === top ? null : `the session of ${own.name} at ${left}x${top} captured the display at ${x}x${y}`;
}

// The app ids that clients asked the host to stream, in order.
export function requestedApps(log) {
  return [...log.matchAll(/DESTINATION :: \/(launch|resume)\b[\s\S]*?\bappid -- (\d+)/g)].map(([, verb, id]) => ({ verb, id }));
}

export const captureErrors = (log) => log.match(/.*(?:DuplicateOutput1? Failed|DuplicateOutput\(\) test failed|Failed to locate an output device).*/g) ?? [];

// Frames that the client's network code reported as lost.
export const lostFrames = (log) => [...log.matchAll(/Network dropped (\d+) frames?\b|Unrecoverable frame/g)]
  .reduce((sum, [, count]) => sum + Number(count ?? 1), 0);

export const count = (log, text) => log.split(text).length - 1;

function tools({ dir, address, api, startClient, hostLog, gone }, codec) {
  const output = (name) => readFileSync(join(dir, `${name}.out`), 'utf8');
  return {
    output,
    async open(name, app) {
      const launcher = startClient(name, [
        'stream', '--resolution', '1280x720', '--fps', '60', '--display-mode', 'windowed', '--video-codec', codec,
        '--video-decoder', 'hardware', '--audio-on-host', '--no-vsync', '--no-frame-pacing', '--', address, app,
      ]);
      await until(`the first frame of ${name}`, 60, () => {
        if (gone(launcher)) throw new Error(`${name} stopped before the first frame`);
        return output(name).includes('Received first video packet');
      });
      return { name, launcher };
    },
    // Closes the window, so that the client reports its statistics
    async close({ name, launcher }) {
      const script = fileURLToPath(new URL('close-hidden.ps1', import.meta.url));
      const closed = spawnSync('powershell', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', script, String(launcher.pid)], { encoding: 'utf8', timeout: 30_000 });
      if (closed.status !== 0) throw new Error(`could not close ${name}: ${closed.stderr || closed.stdout}`);
      await until(`${name} ends`, 30, () => gone(launcher));
      return { ...videoStats(output(name)), lostFrames: lostFrames(output(name)) };
    },
    async framesPerSecond(seconds) {
      const before = count(hostLog(), 'Sent Frame seq');
      await sleep(seconds * 1000);
      return (count(hostLog(), 'Sent Frame seq') - before) / seconds;
    },
  };
}

function check(name, stats) {
  const problems = [];
  if (!(stats.decodedFps >= MIN_FPS)) problems.push(`${name} decoded ${stats.decodedFps} frames per second`);
  if (!(stats.renderedFps >= MIN_FPS)) problems.push(`${name} showed ${stats.renderedFps} frames per second`);
  if (stats.lostFrames) problems.push(`${name} lost ${stats.lostFrames} frames`);
  return problems;
}

async function monitorsTest(rig, { seconds, codec }) {
  const { hostLog, gone, address, startClient } = rig;
  const { output, open, close, framesPerSecond } = tools(rig, codec);

  const listing = startClient('list', ['list', address, '--csv']);
  await until('the client lists the apps', 60, () => gone(listing) || /^"Desktop",.*[\r\n]/m.test(output('list')));
  listing.kill(); // on its first run, the client may hang at exit, with the box art still loading
  const found = monitors(output('list'));
  console.log('monitors:', found);
  if (found.length < 2) throw new Error('this test needs two monitors');

  const [first, second] = [await open('monitor1', found[0].id), await open('monitor2', found[1].id)];
  const together = await framesPerSecond(seconds);
  const result = { monitor2: await close(second) };
  if (gone(first.launcher)) throw new Error('closing monitor 2 ended monitor 1');
  const alone = await framesPerSecond(5);

  const desktop = await open('desktop', 'Desktop');
  const besideDesktop = await framesPerSecond(seconds);
  result.desktop = await close(desktop);
  if (gone(first.launcher)) throw new Error('closing the desktop ended monitor 1');
  result.monitor1 = await close(first);

  const log = hostLog();
  const known = displays(log);
  const sessions = pinnedSessions(log);
  Object.assign(result, { sentPerSecond: { together, alone, besideDesktop }, sessions, displays: known });
  console.log(JSON.stringify(result, null, 2));
  return [
    ...['monitor1', 'monitor2', 'desktop'].flatMap((name) => check(name, result[name])),
    ...(sessions.length === 2 ? [] : [`the host pinned ${sessions.length} sessions, not 2`]),
    ...(sessions[0]?.device === sessions[1]?.device ? ['both sessions got the same monitor'] : []),
    ...sessions.map((session) => wrongDisplay(session, known)).filter(Boolean),
    ...(together >= 2 * MIN_FPS ? [] : [`the host sent ${together} frames per second for two monitors`]),
    ...(alone >= MIN_FPS ? [] : [`monitor 1 fell to ${alone} frames per second once monitor 2 closed`]),
    ...captureErrors(log),
  ];
}

async function reconnectTest(rig, { codec }) {
  const { api, hostLog, gone } = rig;
  const { output, open, framesPerSecond } = tools(rig, codec);
  const started = () => count(hostLog(), 'New streaming session started');
  const problems = [];

  const survivor = await open('outage', 'Desktop');
  const start = Date.now();
  await until('the stream comes back', OUTAGE.after + OUTAGE.seconds + 60, () => {
    if (gone(survivor.launcher)) throw new Error('the client gave up');
    return started() === 2; // only the host tells: the log of a client that reopens a stream is lost here
  });
  const backAfter = (Date.now() - start) / 1000 - OUTAGE.after - OUTAGE.seconds;
  const startFps = await framesPerSecond(5); // includes the wait for the first frame
  const fps = await framesPerSecond(5);
  const apps = requestedApps(hostLog());
  console.log('reconnect:', { secondsAfterTheOutage: backAfter, startFps, fps, apps });
  if (!(fps >= MIN_FPS)) problems.push(`the reopened stream has ${fps} frames per second`);
  if (count(hostLog(), 'Ping Timeout') !== 1) problems.push('the host lost the client again');
  if (new Set(apps.map(({ id }) => id)).size !== 1) problems.push('it came back with another app');

  survivor.launcher.kill();

  const staysClosed = async (what, stop) => {
    await open(what, 'Desktop');
    const before = { started: started(), requests: requestedApps(hostLog()).length };
    await stop();
    await sleep(STAYS_CLOSED_SECONDS * 1000);
    const after = { started: started(), requests: requestedApps(hostLog()).length };
    const sent = await framesPerSecond(1);
    // The host refuses a disabled client before it counts a request, so the client's log must tell too
    const reopening = output(what).includes('Reopening the stream');
    console.log(`${what}:`, { before, after, sent, reopening });
    if (reopening || after.started !== before.started || after.requests !== before.requests) problems.push(`${what}: the stream came back`);
    if (sent) problems.push(`${what}: the stream never ended`);
  };
  await staysClosed('close app', () => api('POST', 'apps/close', {}));
  await staysClosed('disable client', async () => {
    const [{ uuid }] = (await api('GET', 'clients/list')).named_certs;
    await api('POST', 'clients/update', { uuid, enabled: false });
  });
  return problems;
}

async function main() {
  const { values: opt, positionals: [test] } = parseArgs({
    allowPositionals: true,
    options: {
      seconds: { type: 'string', default: '20' },
      codec: { type: 'string', default: 'H.264' },
      host: { type: 'string', default: HOST },
      client: { type: 'string', default: CLIENT },
    },
  });
  const run = { monitors: monitorsTest, reconnect: reconnectTest }[test];
  if (!run) throw new Error('expected monitors or reconnect');
  await stream({
    host: opt.host,
    client: opt.client,
    ...(test === 'reconnect' && { network: `--outage ${OUTAGE.after}:${OUTAGE.seconds}` }),
    // Thrown inside, so that a failure keeps the logs
    run: async (rig) => {
      const problems = await run(rig, { seconds: Number(opt.seconds), codec: opt.codec });
      if (problems.length) throw new Error(problems.join('; '));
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
