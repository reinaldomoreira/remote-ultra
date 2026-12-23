// File transfer both ways over the real HTTPS of a real stream, unattended, on top of e2e-stream.mjs and with its options:
//   node tooling/e2e-files.mjs --host <sunshine> --client <moonlight> [--megabytes 300]
//     [--resolution 1280x720] [--fps 30] [--codec H.264] [--encoder software] [--decoder software] [--kbps 100000]
// --encoder: `encoder` in the host's settings, such as amdvce. --kbps: limit of the link, or Infinity. A file must take
// well over 10 s, and one of 2000 MB does at the 1 Gbit/s that a transfer never exceeds.
// Not on a machine in use: it replaces the clipboard, shows the host's tray icon and puts files in Downloads, which it
// removes at the end. Host and client share that folder. Linux needs xclip and a system tray; macOS first `sudo ifconfig lo0 alias 127.0.0.2`.
// The host's files come from the real clipboard. On Windows the large file is really dropped on the client's window;
// everything else starts from the record that a stream leaves for the one that continues it, so neither the drop on macOS
// and Linux nor the menu's *Send copied files* and *Save copied files* are tested.
import { execFile, spawn, spawnSync } from 'node:child_process';
import { createHash, randomBytes } from 'node:crypto';
import { closeSync, createReadStream, existsSync, mkdirSync, openSync, readFileSync, readdirSync, rmSync, statSync, writeFileSync, writeSync } from 'node:fs';
import { request } from 'node:https';
import { homedir } from 'node:os';
import { join } from 'node:path';
import { setTimeout as sleep } from 'node:timers/promises';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { parseArgs, promisify } from 'node:util';
import { count, lostFrames, requestedApps, sentFrames } from './e2e-sessions.mjs';
import { CLIENT, HOST, settingsFile, stream, until, videoStats } from './e2e-stream.mjs';

const OUTAGE_SECONDS = 15;
const SAMPLE_SECONDS = 8;
const STALL_SECONDS = 90; // without a byte more: the interruption, the stream's return and the host's answer fit in twice
const MAX_WAIT_MS = 5; // that a transfer may add to a packet of the stream, on average: MAX_RTT_GROWTH_MS in fileworker.cpp
const PART = /^\.[0-9a-f]{64}\.ru-part$/;

const windows = process.platform === 'win32';
const brand = JSON.parse(readFileSync(new URL('../packaging/brand.json', import.meta.url), 'utf8'));

// Why the stream suffered from a transfer, as messages. Against the worse of the two moments without one, on the same
// machine: a CI machine is too slow for fixed limits, and two such moments differ by some percent.
// `asked`: the frames per second the stream was started with.
export function transferProblems(name, { before, during, after }, asked) {
  const fps = Math.min(before.fps, after.fps);
  const lost = Math.max(before.lostPercent, after.lostPercent);
  const wait = Math.max(before.waitMs, after.waitMs);
  return [
    ...(fps >= asked / 3 ? [] : [`${name}: only ${fps} frames per second without the transfer, too few to compare with`]),
    ...(during.transferMbps >= 5 ? [] : [`${name}: the transfer ran at ${during.transferMbps} Mbit/s, too slow to weigh on the stream`]),
    ...(during.fps >= 0.85 * fps ? [] : [`${name}: ${during.fps} frames per second during the transfer, ${fps} without`]),
    ...(during.lostPercent <= lost + 2 ? [] : [`${name}: ${during.lostPercent}% of the frames lost during the transfer, ${lost}% without`]),
    ...(during.waitMs <= wait + MAX_WAIT_MS ? [] : [`${name}: the stream's packets took ${during.waitMs} ms during the transfer, ${wait} ms without`]),
  ];
}

// The frames in a part of the host's log. Each may have several lines, one per block.
export const framesSent = (log) => new Set(sentFrames(log).map(({ seq }) => seq)).size;

// A PEM block that QSettings wrote to an ini file
export function savedPem(ini, name) {
  const found = new RegExp(`^${name}=.*?(-----BEGIN .*?-----END [A-Z ]+-----)`, 'm').exec(ini);
  if (!found) throw new Error(`the client saved no ${name}`);
  return found[1].replaceAll('\\n', '\n');
}

// What a client sends to prove which stream it has: from the key of the last stream in the host's log
export function sessionToken(hostLog) {
  const key = [...hostLog.matchAll(/\brikey -- ([0-9a-fA-F]{32})/g)].at(-1)?.[1];
  if (!key) throw new Error('the host logged no stream');
  return createHash('sha256').update('remote-ultra-clipboard-v1').update(Buffer.from(key, 'hex')).digest('hex');
}

async function hash(path) {
  const sum = createHash('sha256');
  for await (const part of createReadStream(path)) sum.update(part);
  return sum.digest('hex');
}

function makeFile(path, megabytes) {
  const file = openSync(path, 'w');
  for (let i = 0; i < megabytes; i++) writeSync(file, randomBytes(1 << 20));
  closeSync(file);
  return path;
}

function run(program, args, options) {
  const { status, stdout, stderr, error } = spawnSync(program, args, { encoding: 'utf8', timeout: 60_000, ...options });
  if (status !== 0) throw new Error(`${program}: ${error ?? (stderr || stdout)}`);
  return stdout?.trim();
}

export const powershell = (script) => run('powershell', ['-NoProfile', '-EncodedCommand', Buffer.from(`$ProgressPreference='SilentlyContinue';${script}`, 'utf16le').toString('base64')]);

// Copies files as the desktop's file manager does
export function copy(paths) {
  if (windows) {
    powershell(`Set-Clipboard -LiteralPath ${paths.map((path) => `'${path.replaceAll("'", "''")}'`).join(',')}`);
  } else if (process.platform === 'darwin') {
    run('osascript', ['-l', 'JavaScript', '-e', `ObjC.import('AppKit');
      function run(paths) {
        const board = $.NSPasteboard.generalPasteboard;
        board.clearContents;
        if (!board.writeObjects($(paths.map((path) => $.NSURL.fileURLWithPath(path))))) throw new Error('not copied');
        // Leaving at once loses some of the files, or all
        $.NSRunLoop.currentRunLoop.runUntilDate($.NSDate.dateWithTimeIntervalSinceNow(1));
      }`, ...paths]);
  } else {
    // It stays in the background to answer, and would keep the output open
    run('xclip', ['-selection', 'clipboard', '-t', 'text/uri-list'], {
      input: paths.map((path) => `${pathToFileURL(path)}\r\n`).join(''), stdio: ['pipe', 'ignore', 'ignore'],
    });
  }
}

export const downloads = () => (windows
  ? powershell("[Console]::OutputEncoding=[Text.Encoding]::UTF8;(New-Object -ComObject Shell.Application).NameSpace('shell:Downloads').Self.Path")
  : join(homedir(), 'Downloads'));

// Where the client keeps what a stream leaves for the next one: hostFilePath() in hostlock.cpp
function recordPath(uuid, app) {
  const data = windows ? process.env.LOCALAPPDATA
    : process.platform === 'darwin' ? join(homedir(), 'Library/Application Support')
      : process.env.XDG_DATA_HOME || join(homedir(), '.local/share');
  const folder = join(data, brand.name, brand.name, 'locks');
  mkdirSync(folder, { recursive: true });
  return join(folder, `files-${app}-${uuid}`);
}

async function filesTest(rig, { megabytes, resolution, fps, codec, decoder }) {
  const { dir, address, api, startClient, hostLog, gone, proxy } = rig;
  const folder = downloads();
  mkdirSync(folder, { recursive: true });
  const tag = `ru-e2e-${randomBytes(4).toString('hex')}`;
  const [source, copied] = ['source', 'copied'].map((name) => join(dir, name));
  mkdirSync(source);
  mkdirSync(copied);
  const problems = [];
  const check = (ok, problem) => { if (!ok) problems.push(problem); };

  const ini = join(dir, settingsFile(brand, process.platform));
  const saved = readFileSync(ini, 'utf8');
  // Host and client share one clipboard here, which they would send to each other
  writeFileSync(ini, saved.replace('[General]', '[General]\nshareclipboard=false'));
  const uuid = /\\uuid=([\w-]+)/.exec(saved)[1];
  const identity = { cert: savedPem(saved, 'certificate'), key: savedPem(saved, 'key') };

  const clientLog = () => readdirSync(dir).filter((file) => /\.(log|out)$/.test(file) && !/^(host|pair)/.test(file) && file !== 'sunshine.log')
    .map((file) => readFileSync(join(dir, file), 'utf8')).join('\n');
  const old = new Set(readdirSync(folder));
  // What has arrived of the file on its way, or undefined
  const arrived = () => {
    const part = readdirSync(folder).find((name) => PART.test(name) && !old.has(name));
    return part && statSync(join(folder, part), { throwIfNoEntry: false })?.size;
  };
  const received = () => readdirSync(folder).filter((name) => name.normalize().startsWith(tag)).map((name) => name.normalize());

  // An idle screen repeats few frames, which would hide a slowdown. macOS: only what moves by itself.
  const motion = windows && spawn('powershell', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', fileURLToPath(new URL('motion.ps1', import.meta.url)), String(process.pid)], { stdio: ['ignore', 'ignore', 'inherit'] });
  let launcher;
  let streams = 0;
  let lastPid;
  const started = () => count(hostLog(), 'New streaming session started');
  const close = async () => {
    await api('POST', 'apps/close', {});
    await until('the client ends', 40, () => gone(launcher));
    await sleep(3000); // a client that reopened its stream is no longer our child
    console.log(`stream ${streams}, as the client saw it:`, videoStats(clientLog()));
    const pace = clientLog().split('\n').filter((line) => line.includes('PACE '));
    for (const way of ['PACE down', 'PACE up']) {
      const lines = pace.filter((line) => line.includes(way) && Number(/PACE \w+ (\d+)/.exec(line)[1]) > 8192);
      const get = (key) => lines.map((line) => Number(new RegExp(`${key} ([\\d.]+)`).exec(line)?.[1])).filter(Number.isFinite).sort((a, b) => a - b);
      const q = (key) => { const v = get(key); return `${key} ${[0.1, 0.5, 0.9].map((p) => v[Math.floor(p * (v.length - 1))]).join('/')}`; };
      if (lines.length > 50) console.log(way, lines.length, [way, 'first', 'at', 'answered', 'burst', 'rtt', 'pause', 'rate'].map(q).join(', '));
      if (lines.length > 50) console.log(lines.slice(200, 260).map((line) => line.slice(line.indexOf('PACE'))).join('\n'));
    }
  };
  // `pending`: what the stream continues, see FileWorker::resume()
  const open = async (pending) => {
    const before = started();
    if (pending) {
      writeFileSync(recordPath(uuid, requestedApps(hostLog()).at(-1).id), JSON.stringify(pending));
      process.env.REMOTE_ULTRA_LAUNCHED = 'continued';
    }
    launcher = startClient(`stream${++streams}`, [
      'stream', '--resolution', resolution, '--fps', fps, '--display-mode', 'windowed', '--video-codec', codec,
      '--video-decoder', decoder, '--audio-on-host', '--no-vsync', '--no-frame-pacing', '--', pending ? uuid : address, 'Desktop',
    ]);
    lastPid = launcher.pid;
    delete process.env.REMOTE_ULTRA_LAUNCHED;
    await until('the stream starts', 60, () => {
      if (gone(launcher)) throw new Error('the client stopped before the stream');
      return started() > before;
    });
  };
  const sample = async (seconds = SAMPLE_SECONDS) => {
    const [logged, lost, bytes, packets] = [hostLog().length, lostFrames(clientLog()), arrived() ?? 0, proxy.udpFromHost.length];
    const start = performance.now();
    await sleep(seconds * 1000);
    const elapsed = (performance.now() - start) / 1000;
    const waits = proxy.udpFromHost.slice(packets).filter(Number.isFinite).sort((a, b) => a - b);
    const frames = framesSent(hostLog().slice(logged));
    return {
      fps: Number((frames / elapsed).toFixed(1)),
      lostPercent: Number(((lostFrames(clientLog()) - lost) / Math.max(1, frames) * 100).toFixed(1)),
      waitMs: Number((waits.reduce((sum, wait) => sum + wait, 0) / Math.max(1, waits.length)).toFixed(1)),
      longWaitMs: Number((waits[Math.floor(waits.length * 0.99)] ?? 0).toFixed(1)),
      transferMbps: Math.round(Math.max(0, (arrived() ?? 0) - bytes) * 8 / elapsed / 1e6),
    };
  };
  // On Linux and macOS an empty file takes the name first, and then the part replaces it
  const finished = (what) => until(`${what} leaves no unfinished file`, 10, () => arrived() === undefined).catch((error) => problems.push(error.message));
  const compare = async (original, name) => {
    if (!received().includes(name)) problems.push(`${name} did not arrive`);
    else check(await hash(original) === await hash(join(folder, readdirSync(folder).find((file) => file.normalize() === name))), `${name} arrived changed`);
  };
  // A request that no client of ours would make
  const ask = (method, query = '', headers = {}, body = '') => new Promise((done, fail) => {
    const req = request({
      host: '127.0.0.1', port: Number(address.split(':')[1]) - 5, method, path: `/remote-ultra/files${query}`, timeout: 30_000,
      ...identity, rejectUnauthorized: false, agent: false, // the host signs its own certificate
      headers: { 'X-Remote-Ultra-Session': sessionToken(hostLog()), 'Content-Length': Buffer.byteLength(body), ...headers },
    }, (res) => {
      let text = '';
      res.on('data', (part) => { text += part; });
      res.on('end', () => done({ status: res.statusCode, text }));
    });
    req.on('timeout', () => req.destroy(new Error('the host did not answer about files')));
    req.on('error', fail);
    req.end(body);
  });
  const post = (name, body) => ask('POST', '', {
    'X-Remote-Ultra-File-Id': randomBytes(32).toString('hex'), 'X-Remote-Ultra-File-Name': encodeURIComponent(name),
    'X-Remote-Ultra-File-Size': Buffer.byteLength(body), 'X-Remote-Ultra-File-Offset': 0,
  }, body);

  // Waits for a large file on its way, measures the stream, interrupts it, and waits for the rest
  const large = async (name, original, before) => {
    await until(`${name} is on its way`, 60, () => arrived() > 4 << 20);
    const during = await sample();
    const kept = arrived();
    check(kept, `${name} arrived before the measurement ended: use more --megabytes`);
    const sessions = started();
    proxy.outage(OUTAGE_SECONDS * 1000);
    let least = kept ?? 0;
    let most = least;
    let grew = performance.now();
    await until(`${name} arrives after the interruption`, Math.max(240, megabytes * 0.8), () => {
      const size = arrived();
      if (size !== undefined) least = Math.min(least, size);
      if (size > most) [most, grew] = [size, performance.now()];
      if (performance.now() - grew > STALL_SECONDS * 1000) throw new Error(`${name} stopped at ${most} bytes after the interruption`);
      return received().includes(name);
    });
    check(started() > sessions, `${name}: the stream never ended`);
    await finished(name);
    check(least >= (kept ?? 0), `${name} started over after the interruption`);
    await compare(original, name);
    await sleep(2000);
    const after = await sample();
    console.log(`${name}:`, { before, during, after, keptMegabytes: Math.round(kept / 2 ** 20) });
    problems.push(...transferProblems(name, { before, during, after }, Number(fps)));
    return after;
  };

  try {
    const small = (where, name, text) => {
      const path = join(where, `${tag} ${name}`);
      writeFileSync(path, text);
      return path;
    };
    // Named by the direction they go, since both ends share the folder
    const sent = [small(source, 'Relatório de março, versão 2.txt', 'olá'), small(source, 'sent empty.bin', ''), small(source, 'sent taken.txt', 'new')];
    const offered = [small(copied, 'Ações & orçamento é #1.txt', 'até já'), small(copied, 'saved empty.bin', ''), small(copied, 'saved taken.txt', 'new')];
    for (const name of ['sent taken.txt', 'saved taken.txt']) small(folder, name, 'mine');

    // Not during a stream: this blocks the network in between, which runs in this process
    const [up, down] = [makeFile(join(source, `${tag} sent large.bin`), megabytes), makeFile(join(copied, `${tag} saved large.bin`), megabytes)];

    await open();
    await sleep(3000); // for the client to save the host's list of apps, which the next streams are found in
    await close();

    copy(offered);
    await open([...sent.map((path) => `send:${path}`), 'list']);
    await until('the small files arrive', 60, () => received().length >= 8).catch(() => {});
    await finished('the last small file');
    for (const path of [...sent, ...offered]) {
      const name = path.slice(path.indexOf(tag));
      await compare(path, name.includes('taken') ? name.replace('.txt', ' (1).txt') : name);
    }
    for (const name of ['sent taken.txt', 'saved taken.txt']) check(readFileSync(join(folder, `${tag} ${name}`), 'utf8') === 'mine', `${name} was replaced`);
    console.log('small files:', received());

    // Names that try to leave the folder
    for (const [i, path] of ['../', '..\\', `${folder}/../`, 'C:\\'].entries()) {
      const name = `${tag} escape ${i}.txt`;
      const { status } = await post(path + name, 'x');
      check(status === 201 && existsSync(join(folder, name)) && !existsSync(join(folder, '..', name)), `${path}${name} got ${status} and left the folder or got lost`);
    }
    for (const name of ['..', '.', 'a/..', `${tag}\0.txt`]) check((await post(name, 'x')).status === 400, `the host accepted the name ${JSON.stringify(name)}`);

    const before = await sample();
    if (windows) {
      // Not with run(), which would block the network in between for seconds, just as the transfer starts
      const { stdout } = await promisify(execFile)('powershell', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', fileURLToPath(new URL('drop-hidden.ps1', import.meta.url)), String(lastPid), up], { timeout: 60_000 });
      console.log('drop:', stdout.trim());
    } else {
      await close();
      await open([`send:${up}`]);
    }
    const between = await large(`${tag} sent large.bin`, up, before);
    await close();

    copy([down]);
    await open(['list']);
    await large(`${tag} saved large.bin`, down, between);
    await close();

    // Access lowered while a file is on its way
    const stopped = makeFile(join(source, `${tag} stopped.bin`), megabytes);
    copy([offered[0]]);
    await open([`send:${stopped}`]);
    await until('the last file is on its way', 60, () => arrived() > 4 << 20);
    const listed = await ask('GET');
    check(listed.status === 200, `with full access the list got ${listed.status}`);
    const [{ uuid: device }] = (await api('GET', 'clients/list')).named_certs;
    await api('POST', 'clients/update', { uuid: device, access: 'view' });
    await until('the host removes what a client without access sent', 30, () => arrived() === undefined);
    const guest = await sample(5);
    check(arrived() === undefined && !received().includes(`${tag} stopped.bin`), 'the transfer went on without access');
    check(guest.fps > 0, 'the stream ended with the access to files');
    const refused = {
      send: (await post(`${tag} guest.txt`, 'x')).status,
      list: (await ask('GET')).status,
      fetch: (await ask('GET', `?offer=${JSON.parse(listed.text).offer}&index=0&offset=0`)).status,
    };
    console.log('view-only guest:', refused);
    check(Object.values(refused).every((status) => status === 403), `a view-only guest got ${JSON.stringify(refused)}`);
    check(!received().includes(`${tag} guest.txt`), 'a view-only guest sent a file');
    return problems;
  } catch (error) {
    throw new Error([...problems, error.message].join('; '));
  } finally {
    if (motion) motion.kill();
    await close().catch(() => {}); // or a transfer would go on after the cleaning
    for (const name of readdirSync(folder)) {
      if (!old.has(name) && (name.normalize().startsWith(tag) || /\.ru-part(\.lock)?$/.test(name))) rmSync(join(folder, name), { force: true });
    }
  }
}

async function main() {
  const { values: opt } = parseArgs({
    options: {
      megabytes: { type: 'string', default: '300' },
      resolution: { type: 'string', default: '1280x720' },
      fps: { type: 'string', default: '30' }, // as in perf.mjs
      codec: { type: 'string', default: 'H.264' },
      encoder: { type: 'string', default: 'software' },
      decoder: { type: 'string', default: 'software' },
      // Slow enough for the large file to take a while, and to compete with the video
      kbps: { type: 'string', default: '100000' },
      host: { type: 'string', default: HOST },
      client: { type: 'string', default: CLIENT },
    },
  });
  await stream({
    host: opt.host,
    client: opt.client,
    encoder: opt.encoder,
    network: `--kbps ${opt.kbps}`,
    // Files need the keyboard's permission; the clipboard of the host is read by the tray's application
    hostSettings: { keyboard: 'enabled', system_tray: 'enabled' },
    // Thrown inside, so that a failure keeps the logs
    run: async (rig) => {
      const problems = await filesTest(rig, { ...opt, megabytes: Number(opt.megabytes) });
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
