// Several real streams on one machine, unattended, on top of e2e-stream.mjs and with its rules and limits:
//   node tooling/e2e-sessions.mjs monitors|reconnect|join|virtual [--seconds 20] [--codec H.264] [--host <sunshine>] [--client <moonlight>] [--stock-client] [--tunnel]
// monitors: two monitors of this machine at once, each in its own client, then the desktop beside one. Needs two monitors.
// reconnect: a stream must survive a 15 s outage, and must stay closed once the host ends it. On Linux in software, with
//   xdotool, and a firewall rule for 127.0.0.2 makes the outage, as root: sending then fails at once on the client's own computer.
//   With --tunnel the stream goes through the tunnel of tunnel-rig.mjs, the outage also cuts the client off from the mailbox,
//   and the stream must soon come back through a new tunnel. In software.
// join: a view-only guest who joins while the screen is still must get its picture, and the first client must not notice.
//   Encodes and decodes in software. Needs a screen where nothing moves, the clients' windows included, and that isn't a
//   plain color: on Linux a headless Sway for the host and another X server for the clients, as CI does it.
// virtual: virtual monitors on Windows, in software: each has the mode its client asked for, is the one the stream shows,
//   and goes away after the client closes or dies, or the host is killed. Needs the driver of our installer, an elevated
//   shell and one screen of another size than those below. It changes the desktop: only on a machine nobody is using.
//   With the screen off, the desktop must get a virtual monitor by itself.
// --service <name>: the installed host runs as this Windows service, whose settings are replaced: only on a throwaway machine.
import { execFileSync, spawn, spawnSync } from 'node:child_process';
import { mkdirSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import { setTimeout as sleep } from 'node:timers/promises';
import { fileURLToPath } from 'node:url';
import { parseArgs } from 'node:util';
import { LISTEN } from './bad-network.mjs';
import { CLIENT, HOST, hostReport, problems as streamProblems, stream, until, videoStats } from './e2e-stream.mjs';
import { tunnelProblems } from './tunnel-rig.mjs';

const MIN_FPS = 50; // of 60
const OUTAGE = { after: 15, seconds: 15 };
const TUNNEL_BACK_SECONDS = 20; // after the outage: a client that could not ask for a tunnel must soon ask again
const LINUX = process.platform === 'linux';
const STAYS_CLOSED_SECONDS = 30;
const STILL_FRAMES = 300; // 10 s: the host sends 30 a second of a still screen
const VIRTUAL = 'Virtual monitor'; // the host's name for it in the app list
const KEPT_SECONDS = 10; // how long the host keeps an unused one: the next client needs a few seconds to start
const GONE_SECONDS = KEPT_SECONDS + 10;
const VIRTUAL_MIN_FPS = 10; // a runner encodes and decodes several streams without a GPU
const DEAD_CLIENT_SECONDS = 10; // until the host gives up on it
const PICTURE_SECONDS = 5; // half of the above, so that the guest's frame numbers stay below the first client's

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

// The pictures the host set out to capture, in order, each with its place counted from the top left corner of all displays.
export function captures(log) {
  return [...log.matchAll(/Capture size\s*: (\d+)x(\d+)\s+Offset\s*: (-?\d+)x(-?\d+)/g)]
    .map((found) => found.slice(1).map(Number)).map(([width, height, x, y]) => ({ width, height, x, y }));
}

export const isVirtual = ({ monitor }) => monitor.startsWith('MONITOR\\MTT1337\\');

// Why the virtual monitors among the screens that Windows reports are not those that the clients asked for, or are not
// captured, as messages. `modes`: [{ width, height, hz }], each once; `log`: the host's, since the last client came.
export function virtualProblems(modes, screens, log) {
  const text = ({ width, height, hz }) => `${width}x${height}@${hz}`;
  const found = screens.filter(isVirtual);
  const out = [];
  if (found.map(text).sort().join() !== modes.map(text).sort().join()) {
    out.push(`asked for ${modes.map(text).join(', ')}, Windows has ${found.map(text).join(', ') || 'no virtual monitor'}`);
  }
  const left = Math.min(...screens.map(({ x }) => x));
  const top = Math.min(...screens.map(({ y }) => y));
  for (const { width, height, x, y } of found) {
    // Before that line the host tries its encoders on the main screen, whatever the new session then shows. Those of the
    // other clients start to capture again as soon as the new monitor is there.
    const isNew = width === modes.at(-1).width && height === modes.at(-1).height;
    const captured = captures(isNew ? log.split('Session pinned to monitor [').slice(1).at(-1) ?? '' : log);
    if (!captured.some((one) => one.width === width && one.height === height && one.x === x - left && one.y === y - top)) {
      out.push(`the host never captured the virtual monitor of ${width}x${height} at ${x - left}x${y - top}, but ${JSON.stringify(captured)}`);
    }
  }
  return out;
}

// The app ids that clients asked the host to stream, in order.
export function requestedApps(log) {
  return [...log.matchAll(/DESTINATION :: \/(launch|resume)\b[\s\S]*?\bappid -- (\d+)/g)].map(([, verb, id]) => ({ verb, id }));
}

export const captureErrors = (log) => log.match(/.*(?:DuplicateOutput1? Failed|DuplicateOutput\(\) test failed|Failed to locate an output device).*/g) ?? [];

// Frames that the client's network code reported as lost.
export const lostFrames = (log) => [...log.matchAll(/Network dropped (\d+) frames?\b|Unrecoverable frame/g)]
  .reduce((sum, [, count]) => sum + Number(count ?? 1), 0);

// The frames in the host's log: [{ time, seq, shards, repeated }]. A large frame has several lines, one per block.
export function sentFrames(log) {
  return [...log.matchAll(/^\[(.+?)\].*Sent Frame seq \[(\d+)\] pts \[\d+\] shards \[(\d+)\/\d+%\](.*)/gm)]
    .map(([, time, seq, shards, flags]) => ({ time: Date.parse(time.replace(' ', 'T')), seq: Number(seq), shards: Number(shards), repeated: flags.includes('Dupe') }));
}

// What happened when a guest joined, from the host's log before and after. The log doesn't name the session of a frame,
// but each counts its own from 1. The host first sends a black picture, a few packets; the screen is as large as it was
// for the first client, and a repeat: a new one would only prove that the screen moved.
export function joinReport(before, after) {
  const earlier = sentFrames(before);
  const lead = earlier.at(-1).seq;
  const frames = sentFrames(after);
  const guest = frames.filter(({ seq }) => seq <= lead);
  const screen = Math.max(...earlier.map(({ shards }) => shards));
  const picture = guest.find(({ shards, repeated }) => repeated && shards >= screen / 2);
  const first = [earlier.at(-1), ...frames.filter(({ seq }) => seq > lead)];
  return {
    screenPackets: screen,
    guestPackets: Math.max(0, ...guest.map(({ shards }) => shards)),
    pictureAfterSeconds: picture ? (picture.time - guest[0].time) / 1000 : null,
    moved: first.filter(({ time, repeated }) => !repeated && !(time > picture?.time)).length,
    longestBreakSeconds: Math.max(0, ...first.slice(1).map(({ time }, i) => (time - first[i].time) / 1000)),
  };
}

export function joinProblems({ screenPackets, pictureAfterSeconds, moved, longestBreakSeconds }) {
  const out = [];
  if (screenPackets < 10) out.push(`the screen is too plain to tell from black: ${screenPackets} packets`);
  if (moved) out.push(`the screen moved ${moved} times before the guest had a picture, so this proves nothing`);
  if (pictureAfterSeconds === null) out.push('the guest never got the picture of the still screen');
  else if (pictureAfterSeconds > PICTURE_SECONDS) out.push(`the guest waited ${pictureAfterSeconds} s for the picture`);
  if (longestBreakSeconds > 1) out.push(`the first client had a break of ${longestBreakSeconds} s`);
  return out;
}

export const count = (log, text) => log.split(text).length - 1;

export function tools({ dir, address, api, startClient, hostLog, gone }, codec, decoder = 'hardware', displayMode = 'windowed') {
  const output = (name) => readFileSync(join(dir, `${name}.out`), 'utf8');
  return {
    output,
    async open(name, app, { width, height, hz } = { width: 1280, height: 720, hz: 60 }) {
      const launcher = startClient(name, [
        'stream', '--resolution', `${width}x${height}`, '--fps', String(hz), '--display-mode', displayMode, '--video-codec', codec,
        '--video-decoder', decoder, '--audio-on-host', '--no-vsync', '--no-frame-pacing', '--', address, app,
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
  await until('the client lists the apps', 60, () => gone(listing));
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
  const { api, hostLog, gone, introducer } = rig;
  const { output, open, framesPerSecond } = tools(rig, codec, LINUX || introducer ? 'software' : 'hardware');
  const started = () => count(hostLog(), 'New streaming session started');
  const problems = [];

  const survivor = await open('outage', 'Desktop');
  const start = Date.now();
  const before = introducer?.tunnels.length;
  if (introducer) {
    await sleep(OUTAGE.after * 1000);
    await introducer.outage(OUTAGE.seconds * 1000);
  }
  if (LINUX && !introducer) {
    const firewall = (action) => execFileSync('sudo', ['-n', 'iptables', '-w', action, 'OUTPUT', '-d', LISTEN, '-j', 'DROP']);
    await sleep(OUTAGE.after * 1000);
    // When input can't be sent, the client's network code reports the same as when the host disconnects
    const mouse = spawn('sh', ['-c', 'while xdotool mousemove 600 300 mousemove 620 320; do sleep 0.01; done'], { stdio: 'inherit' });
    await sleep(1000);
    firewall('-I');
    await sleep(OUTAGE.seconds * 1000).finally(() => {
      firewall('-D');
      mouse.kill();
    });
  }
  await until('the stream comes back', OUTAGE.after + OUTAGE.seconds + 60, () => {
    // On Linux the client that reopens the stream is not this one's child
    if (!LINUX && gone(survivor.launcher)) throw new Error('the client gave up');
    return started() === 2; // only the host tells: the log of a client that reopens a stream is lost here
  });
  if (LINUX) console.log('ended with:', /Connection lost: (-?\d+)/.exec(output('outage'))?.[1]);
  const backAfter = (Date.now() - start) / 1000 - OUTAGE.after - OUTAGE.seconds;
  const startFps = await framesPerSecond(5); // includes the wait for the first frame
  const fps = await framesPerSecond(5);
  const apps = requestedApps(hostLog());
  console.log('reconnect:', { secondsAfterTheOutage: backAfter, startFps, fps, apps });
  if (!(fps >= MIN_FPS)) problems.push(`the reopened stream has ${fps} frames per second`);
  // Not by how the host lost it: its own limit and the one of its network code both end after 10 s, and either may be first
  if (started() !== 2) problems.push('the host lost the client again');
  if (new Set(apps.map(({ id }) => id)).size !== 1) problems.push('it came back with another app');
  if (introducer) {
    const { connections } = await api('GET', 'connections');
    console.log('tunnels:', { before, after: introducer.tunnels.length });
    if (backAfter > TUNNEL_BACK_SECONDS) problems.push(`the stream came back ${backAfter} s after the outage, not within ${TUNNEL_BACK_SECONDS} s`);
    if (!(introducer.tunnels.length > before)) problems.push('the stream came back without a new tunnel');
    problems.push(...tunnelProblems({ connections, encrypted: hostReport(hostLog()).encrypted, introducer }));
  }

  survivor.launcher.kill();
  if (LINUX) {
    await api('POST', 'apps/close', {});
    await until('the stream ends', 30, async () => !(await framesPerSecond(1)));
  }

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

async function joinTest(rig, { codec }) {
  const { api, dir, hostLog, gone, pairClient } = rig;
  // View only: for a client with full access the host moves the mouse a little, which makes a new picture
  const guestRig = { ...rig, startClient: await pairClient('guest', join(dir, 'guest'), { access: 'view' }) };
  const first = tools(rig, codec, 'software');
  const second = tools(guestRig, codec, 'software');

  const owner = await first.open('owner', 'Desktop');
  await until('the screen stays still', 90, () => {
    if (gone(owner.launcher)) throw new Error('the first client stopped');
    const last = sentFrames(hostLog()).slice(-STILL_FRAMES);
    return last.length === STILL_FRAMES && last.every(({ repeated }) => repeated);
  }).catch((error) => {
    const last = sentFrames(hostLog()).slice(-STILL_FRAMES);
    throw new Error(`${error.message}; ${last.filter(({ repeated }) => !repeated).length} of the last ${last.length} frames were new`);
  });
  const before = hostLog();
  const guest = await second.open('guest', 'Desktop');
  await sleep(PICTURE_SECONDS * 1000);
  const report = joinReport(before, hostLog().slice(before.length));
  if (gone(owner.launcher) || gone(guest.launcher)) throw new Error('a client stopped during the stream');
  await api('POST', 'apps/close', {});
  const stats = await until('the clients report their statistics', 30, () => {
    const found = { owner: videoStats(first.output('owner')), guest: videoStats(first.output('guest')) };
    return found.owner && found.guest && found;
  });
  console.log('join:', { ...report, ...stats });
  return [
    ...joinProblems(report),
    ...Object.entries(stats).flatMap(([name, found]) => streamProblems(found).map((problem) => `${name}: ${problem}`)),
  ];
}

function screens(...args) {
  const script = fileURLToPath(new URL('displays.ps1', import.meta.url));
  const read = spawnSync('powershell', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', script, ...args], { encoding: 'utf8', timeout: 30_000 });
  if (read.status !== 0) throw new Error(`could not read the screens: ${read.stderr || read.stdout}`);
  return JSON.parse(read.stdout);
}

function virtualTools(rig, codec) {
  const { hostLog, startClient, gone } = rig;
  // Not in a window: Windows 11 and Server 2025 minimize the windows of a screen that goes away, which happens here each
  // time that the host adds a monitor beside another, and a client that starts minimized shows nothing
  const of = (from) => tools({ ...rig, startClient: from }, codec, 'software', 'borderless');
  const before = screens();
  const problems = [];
  return {
    before,
    problems,
    // Opens a stream that must bring a monitor, beside those of the streams that go on
    async open(name, app, mode, { from = startClient, beside = [] } = {}) {
      const logged = hostLog().length;
      const { launcher } = await of(from).open(name, app, mode);
      const modes = [...beside.map((other) => other.mode), mode];
      // Something that moves, on the main screen, which the first virtual monitor becomes
      const motion = beside.length ? null : spawn('powershell', [
        '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', fileURLToPath(new URL('motion.ps1', import.meta.url)), String(launcher.pid),
      ], { stdio: 'inherit' });
      let found = [];
      await until('the monitor is captured', 15, () => {
        found = virtualProblems(modes, screens(), hostLog().slice(logged));
        return !found.length;
      }).catch((error) => problems.push(...(found.length ? found : [error.message]).map((problem) => `${name}: ${problem}`)));
      const fps = await of(from).framesPerSecond(5);
      console.log(`${name}: ${fps} frames per second,`, JSON.stringify(screens()));
      if (fps < VIRTUAL_MIN_FPS) problems.push(`${name}: the host sent ${fps} frames per second`);
      for (const other of [...beside, { name, launcher }]) if (gone(other.launcher)) throw new Error(`${other.name} stopped`);
      return { name, launcher, mode, from };
    },
    async close({ name, launcher, from }) {
      const stats = await of(from).close({ name, launcher });
      console.log(`${name}:`, JSON.stringify(stats));
      // Drawing a full screen without a GPU is too slow for the usual limit, and a busy machine loses packets: neither
      // says anything about the monitor
      const judged = stats && { ...stats, renderedFps: stats.renderedFps > 0 ? stats.decodedFps : 0 };
      problems.push(...streamProblems(judged, { badNetwork: true }).map((problem) => `${name}: ${problem}`));
    },
    // Only what was there before the test may stay, in the same mode
    async restored(after, seconds = GONE_SECONDS) {
      const start = Date.now();
      const same = () => JSON.stringify(screens()) === JSON.stringify(before);
      await until('the screens are as before', seconds, same)
        .then(() => console.log(`${after}: the screens are as before, after ${(Date.now() - start) / 1000} s`))
        .catch(() => problems.push(`${after}: the screens are ${JSON.stringify(screens())}, and were ${JSON.stringify(before)}`));
    },
  };
}

async function virtualTest(rig, { codec }) {
  const { crashHost, dir, hostLog, pairClient } = rig;
  const { before, close, open, problems, restored } = virtualTools(rig, codec);
  if (!before.length || before.some(isVirtual)) throw new Error('this test needs a screen, and no virtual monitor');
  const fullHd = { width: 1920, height: 1080, hz: 60 };
  const small = { width: 1280, height: 720, hz: 60 };

  if (!process.env.LAST_ONLY) {
  // Opens before the host takes the monitor of the last one away
  await close(await open('first', VIRTUAL, fullHd));
  const fast = await open('fast', VIRTUAL, { ...small, hz: 120 });
  fast.launcher.kill();
  await restored('a client that died', DEAD_CLIENT_SECONDS + GONE_SECONDS);

  const { launcher } = await open('killed-host', VIRTUAL, { width: 2560, height: 1440, hz: 60 });
  launcher.kill(); // or it would open the stream again
  await crashHost();
  if (!hostLog().includes('Removed virtual monitors left by a crash')) problems.push('the host that came back found no monitor to remove');
  await restored('killing the host');
  await close(await open('after', VIRTUAL, fullHd));

  }
  // Another profile, as on another computer: one person has a single window per monitor
  const home = join(dir, 'guest');
  mkdirSync(join(home, 'AppData/Local'), { recursive: true });
  const guest = await pairClient('guest', home, {}, { USERPROFILE: home });
  const one = await open('one', VIRTUAL, small);
  await close(await open('two', VIRTUAL, { width: 1600, height: 900, hz: 30 }, { from: guest, beside: [one] }));

  // The host rearranges the screens then, and could turn the one below on again
  await until("the second client's monitor is gone", GONE_SECONDS, () => screens().filter(isVirtual).length === 1);

  // Without a screen of its own, the host gives the desktop a virtual one. Last: stock Moonlight asks before it opens
  // something else after the desktop
  for (const { monitor } of before) screens('-Off', monitor);
  await close(await open('desktop', 'Desktop', { width: 1366, height: 768, hz: 30 }, { from: guest, beside: [one] }));
  if (screens().some((screen) => !isVirtual(screen))) problems.push('the screen that was off came back during the streams');
  await close(one);
  await restored('two clients');
  return problems;
}

async function main() {
  const { values: opt, positionals: [test] } = parseArgs({
    allowPositionals: true,
    options: {
      'stock-client': { type: 'boolean', default: false },
      seconds: { type: 'string', default: '20' },
      codec: { type: 'string', default: 'H.264' },
      host: { type: 'string', default: HOST },
      service: { type: 'string' },
      client: { type: 'string', default: CLIENT },
      tunnel: { type: 'boolean', default: false },
    },
  });
  if (opt.tunnel && test !== 'reconnect') throw new Error('--tunnel is for reconnect');
  const run = { monitors: monitorsTest, reconnect: reconnectTest, join: joinTest, virtual: virtualTest }[test];
  if (!run) throw new Error('expected monitors, reconnect, join or virtual');
  await stream({
    host: opt.host,
    client: opt.client,
    service: opt.service,
    stockClient: opt['stock-client'],
    // The host's screen may be a Wayland session; the clients' windows belong on another one
    ...(test === 'join' && { encoder: 'software', clientEnv: { WAYLAND_DISPLAY: undefined, XDG_SESSION_TYPE: undefined } }),
    ...(test === 'virtual' && { encoder: 'software', hostSettings: { dd_config_revert_delay: KEPT_SECONDS * 1000 } }),
    ...(opt.tunnel && { tunnel: true, encoder: 'software' }),
    ...(test === 'reconnect' && (LINUX || opt.tunnel ? { network: '', encoder: 'software' } : { network: `--outage ${OUTAGE.after}:${OUTAGE.seconds}` })),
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
