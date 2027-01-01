// Real stream between two of GitHub's machines over the internet, through the tunnel of tunnel/: each machine runs one side.
//   node tooling/e2e-internet.mjs host|client --pair <name> --end <tunnel-end> --program <sunshine|moonlight> [--seconds 30] [--outage 15]
// Both sides get the same --pair, --seconds and --outage. --end is tunnel-end.cpp, built; .github/workflows/internet.yaml does it all.
// The two ends of the tunnel ask the STUN server of packaging/brand.json where they are and tell each other in statuses of the
// commit. Those are public, so they only hold addresses and the public half of a key that lives for one tunnel.
// The host listens on 127.0.0.1 alone. The client connects to bad-network.mjs on its own machine, which leads to the tunnel:
// --outage stops the stream's packets there for that many seconds, while the tunnel stays open. Only with the client on Windows:
// elsewhere the log of a client that opens its stream again is lost.
// Some of GitHub's machines are behind a router that no tunnel crosses: then it only warns.
// It fails like e2e-stream.mjs, and if the video was not encrypted or, after an outage, the stream did not come back.
import { spawn } from 'node:child_process';
import { randomBytes } from 'node:crypto';
import { createSocket } from 'node:dgram';
import { lookup } from 'node:dns/promises';
import { closeSync, mkdirSync, mkdtempSync, openSync, readFileSync, readdirSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { setTimeout as sleep } from 'node:timers/promises';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { parseArgs } from 'node:util';
import { publicOf, tunnelKeys } from './account-format.mjs';
import { LISTEN, hostPorts, startProxy } from './bad-network.mjs';
import { clientReport, hostProblems, hostReport, problems, recordProblems, settingsFile, stream, until, videoStats } from './e2e-stream.mjs';

const root = fileURLToPath(new URL('..', import.meta.url));
const PORT = 47989;
const PIN = '4321';
const TRIES = 4;
const OUTAGE_AFTER = 10;
const PACKET_BYTES = 1024; // what our client uses through its own tunnel
const PEER_SECONDS = 25 * 60; // the other machine may wait for its turn, above all a Mac

// The ports of a host in the order of tunnel::Service
export function services(base) {
  const { tcp: [https, http, rtsp], udp } = hostPorts(base);
  return [http, https, rtsp, ...udp];
}

// What a tunnel-end has printed: { ports, candidates, open, ended }, each a list of words, missing until it is there
export function endReport(output) {
  const complete = output.slice(0, output.lastIndexOf('\n') + 1);
  return Object.fromEntries([...complete.matchAll(/^(\w+) ?(.*)$/gm)].map(([, name, words]) => [name, words.split(' ').filter(Boolean)]));
}

// The line that starts a tunnel-end. `mine` is this side's private key, `theirs` the other side's public one
export function startLine({ role, mine, theirs, candidates }) {
  const own = publicOf('x25519', mine);
  const none = Buffer.alloc(0);
  const [client, host] = role === 'client' ? [own, theirs] : [theirs, own];
  const keys = tunnelKeys({ mine, theirs, client, host, clientDevice: none, hostDevice: none });
  const [send, receive] = role === 'client' ? [keys.client, keys.host] : [keys.host, keys.client];
  return `${send.toString('hex')} ${receive.toString('hex')} ${candidates.join(' ')}\n`;
}

// What the host's log says that the client asked for, as the client doesn't report it with every decoder
export function askedVideo(log) {
  const number = (name) => Number([...log.matchAll(new RegExp(`x-nv-video\\[0\\]\\.${name}:(\\d+)`, 'g'))].pop()?.[1]);
  return `${number('clientViewportWd')}x${number('clientViewportHt')} at ${number('maxFPS')} fps`;
}

// The network of one of the two machines can't be crossed: nothing here is wrong
export class NoWay extends Error {}
const CLOSED = 'closed';

// The port that a STUN answer names, still masked: enough to compare
export function maskedPort(answer) {
  for (let at = 20; at + 8 <= answer.length; at += 4 + Math.ceil(answer.readUInt16BE(at + 2) / 4) * 4) {
    if (answer.readUInt16BE(at) === 0x0020) return answer.readUInt16BE(at + 6);
  }
}

// Whether the router names a socket differently to each destination, as some of GitHub's Linux machines have it. Nobody
// can then tell the other side the right port
async function changesPort(server, ports) {
  const socket = createSocket('udp4');
  const seen = new Map();
  socket.on('message', (answer, from) => seen.set(from.port, maskedPort(answer)));
  const request = Buffer.concat([Buffer.from('000100002112a442', 'hex'), randomBytes(12)]);
  try {
    for (let i = 0; i < 10 && seen.size < ports.length; i++) {
      for (const port of ports) socket.send(request, port, server);
      await sleep(300);
    }
  } finally {
    socket.close();
  }
  return new Set(seen.values()).size > 1;
}

// Opens a tunnel to the other side. `board` has post(name, text) and read(name, seconds), which waits for the other side;
// `startEnd()` starts a tunnel-end and gives { report(), start(line), stop() }. `closed`: this side's network can't be crossed.
export async function meet({ role, board, startEnd, closed = false, random = randomBytes, log = console.log }) {
  const other = role === 'host' ? 'client' : 'host';
  for (let attempt = 1; attempt <= TRIES; attempt++) {
    const mine = random(32);
    // The key first: a router forgets an address that nobody uses, so both ask for theirs only once both are there
    await board.post(`${attempt}/${role}/key`, closed ? CLOSED : publicOf('x25519', mine).toString('hex'));
    if (closed) throw new NoWay("this machine's router changes the port for each destination");
    const key = await board.read(`${attempt}/${other}/key`, PEER_SECONDS);
    if (key === CLOSED) throw new NoWay("the other machine's router changes the port for each destination");
    const theirs = Buffer.from(key, 'hex');
    // Who sends first can decide: from Windows to one of GitHub's Macs, 18 of 18 tries opened when the Mac did, and none of 18 when
    // Windows did
    const first = attempt % 2 ? 'host' : 'client';
    const end = startEnd();
    try {
      const { candidates } = await until('the STUN server answers', 15, () => end.report().candidates && end.report());
      if (!candidates.length) throw new Error('the STUN server gave no address');
      await board.post(`${attempt}/${role}/at`, candidates.join(' '));
      const at = (await board.read(`${attempt}/${other}/at`, 60)).split(' ');
      if (role !== first) await board.read(`${attempt}/${first}/started`, 60);
      end.start(startLine({ role, mine, theirs, candidates: at }));
      if (role === first) await board.post(`${attempt}/${role}/started`, 'yes');
      const { open } = await until('the tunnel opens or gives up', 30, () => (end.report().open || end.report().ended) && end.report());
      if (open) {
        log(`tunnel: open at try ${attempt}, to ${open[0]}; the ${first} sent first`);
        return end;
      }
      log(`tunnel: no way through at try ${attempt}, from ${candidates} to ${at}; the ${first} sent first`);
    } catch (error) {
      end.stop();
      throw error;
    }
    end.stop();
  }
  throw new Error(`the two networks let no tunnel through in ${TRIES} tries`);
}

// The statuses of the commit as a board for both jobs of this run
function commitBoard(pair) {
  const { GITHUB_API_URL, GITHUB_REPOSITORY, GITHUB_SHA, GITHUB_TOKEN, GITHUB_RUN_ID, GITHUB_RUN_ATTEMPT } = process.env;
  const commit = `${GITHUB_API_URL}/repos/${GITHUB_REPOSITORY}`;
  const context = (name) => `internet/${GITHUB_RUN_ID}-${GITHUB_RUN_ATTEMPT}/${pair}/${name}`;
  const call = async (path, options) => {
    const answer = await fetch(`${commit}/${path}`, {
      ...options, headers: { Authorization: `Bearer ${GITHUB_TOKEN}`, ...options.headers }, signal: AbortSignal.timeout(30_000),
    });
    if (!answer.ok && answer.status !== 304) throw new Error(`GitHub answered ${answer.status} to ${path}`);
    return answer;
  };
  // Every job of the repository shares 1000 requests an hour, but one that brings nothing new is free
  let etag = '';
  let statuses = [];
  return {
    post: (name, description) => call(`statuses/${GITHUB_SHA}`, { method: 'POST', body: JSON.stringify({ state: 'success', context: context(name), description }) }),
    async read(name, seconds) {
      for (const deadline = Date.now() + seconds * 1000; Date.now() < deadline; await sleep(2000)) {
        try {
          const answer = await call(`commits/${GITHUB_SHA}/statuses?per_page=100`, { headers: { 'If-None-Match': etag } });
          if (answer.status === 200) [etag, statuses] = [answer.headers.get('etag') ?? '', await answer.json()];
        } catch (error) {
          console.log(error.message); // the next try may work
        }
        const found = statuses.find((status) => status.context === context(name));
        if (found) return found.description;
      }
      throw new Error(`the other machine did not send ${name} within ${seconds} s`);
    },
  };
}

function tunnelEnd(program, args) {
  const child = spawn(resolve(program), args, { stdio: ['pipe', 'pipe', 'inherit'] });
  let output = '';
  let failure;
  child.stdout.on('data', (data) => { output += data; });
  child.stdin.on('error', () => {}); // it ended first, which its report tells
  child.on('error', (error) => { failure = error; });
  return {
    report() {
      if (failure) throw failure;
      return endReport(output);
    },
    start: (line) => child.stdin.write(line),
    stop: () => child.stdin.end(),
  };
}

// Something that moves and doesn't compress well, so that the stream fills its bitrate
function showMotion(dir) {
  const page = `<body style="margin:0;background:#246"><canvas width=320 height=180></canvas><script>
    const pen = document.querySelector('canvas').getContext('2d');
    const images = Array.from({ length: 16 }, () => {
      const image = pen.createImageData(320, 180);
      const pixels = new Uint32Array(image.data.buffer);
      for (let i = 0; i < pixels.length; i++) pixels[i] = 0xff000000 | Math.random() * 0xffffff;
      return image;
    });
    let shown = 0;
    (function next() { pen.putImageData(images[shown++ % 16], 0, 0); requestAnimationFrame(next); })();
  </script>`;
  writeFileSync(join(dir, 'motion.html'), page);
  const chrome = {
    win32: 'C:/Program Files/Google/Chrome/Application/chrome.exe',
    darwin: '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome',
  }[process.platform] ?? '/usr/bin/google-chrome';
  return spawn(chrome, [
    `--user-data-dir=${join(dir, 'chrome')}`, '--no-first-run', '--no-default-browser-check', '--use-mock-keychain', '--kiosk',
    '--window-position=0,0', '--window-size=1280,720', String(pathToFileURL(join(dir, 'motion.html'))),
  ], { stdio: 'ignore' });
}

async function hostSide({ program, seconds, outage, open }) {
  await stream({
    host: program, port: PORT, encoder: 'software',
    hostSettings: { lan_encryption_mode: 2 }, // the tunnel ends on this machine, which the host takes for the local network
    async run({ dir, api, hostLog }) {
      const end = await open(services(PORT));
      const motion = showMotion(dir);
      try {
        const pending = await until('the client asks to pair', 120, async () => (await api('GET', 'pin')).pairings[0]);
        if (!(await api('POST', 'pin', { pairing_id: pending.id, pin: PIN, name: 'internet' })).status) throw new Error('the client and the host disagree on the PIN');
        console.log('pairing: ok');
        const started = (count) => () => hostLog().split('New streaming session started').length > count;
        await until('the stream starts', 120, started(1));
        console.log('stream: started');
        if (outage) {
          await until('the stream comes back after the outage', OUTAGE_AFTER + outage + 60, started(2));
          console.log('stream: came back');
        }
        await sleep(seconds * 1000);
        const before = hostReport(hostLog());
        await sleep(1000);
        const report = hostReport(hostLog());
        await api('POST', 'apps/close', {});
        console.log('host:', { video: askedVideo(hostLog()), ...report });
        const found = [
          ...hostProblems(report, report.sent - before.sent, { codec: 'H.264', software: true }),
          ...(report.encrypted ? [] : ['the video was not encrypted']),
        ];
        if (motion.exitCode !== null) console.log(`the moving picture ended with code ${motion.exitCode}`);
        // Its last requests still need the tunnel
        await until('the client is done', 90, () => end.report().ended);
        if (found.length) throw new Error(found.join('; '));
      } finally {
        motion.kill();
        end.stop();
      }
    },
  });
}

async function clientSide({ program, seconds, outage, open }) {
  const dir = mkdtempSync(join(tmpdir(), 'remote-ultra-internet-'));
  const settings = join(dir, settingsFile(JSON.parse(readFileSync(join(root, 'packaging/brand.json'), 'utf8')), process.platform));
  mkdirSync(dirname(settings), { recursive: true });
  writeFileSync(join(dir, 'portable.dat'), '');
  writeFileSync(settings, '[General]\nrichpresence=false\nmdns=false\n');
  const address = `${LISTEN}:${PORT}`;
  const start = (name, ...args) => {
    const log = openSync(join(dir, `${name}.out`), 'a');
    const [exe, before] = process.platform === 'win32'
      ? ['powershell', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', join(root, 'tooling/hidden-desktop.ps1'), resolve(program)]]
      : [resolve(program), []];
    const child = spawn(exe, [...before, ...args], { cwd: dir, env: { ...process.env, SDL_AUDIODRIVER: 'dummy' }, stdio: ['ignore', log, log] });
    closeSync(log);
    child.on('error', (error) => { console.error(error.message); });
    return child;
  };
  const gone = (child) => child.exitCode !== null || child.signalCode !== null || !child.pid;
  // Nothing while the file is not there or, on Windows, being written
  const readNow = (file) => {
    try {
      return readFileSync(file, 'utf8');
    } catch (error) {
      if (!['ENOENT', 'EBUSY', 'EPERM'].includes(error.code)) throw error;
      return '';
    }
  };
  const logs = () => readdirSync(dir).filter((file) => /^(.+-\d+\.log|stream\.out)$/.test(file)).map((file) => readNow(join(dir, file))).join('\n');

  const end = await open();
  const ports = new Map(services(PORT).map((port, i) => [port, Number(end.report().ports[i])]));
  let proxy;
  let client;
  let passed = false;
  try {
    proxy = await startProxy({ ...hostPorts(PORT), to: (port) => ports.get(port), outages: outage ? [{ after: OUTAGE_AFTER * 1000, length: outage * 1000 }] : [] });
    client = start('pair', 'pair', address, '--pin', PIN);
    await until('the client saves the pairing', 150, () => {
      if (gone(client)) throw new Error('the client stopped before pairing');
      const saved = readNow(settings);
      return /srvcert=.*BEGIN CERTIFICATE-----\\n\w/.test(saved) && !saved.includes('hostsbackup');
    });
    client.kill();
    await until('the client quits', 12, () => gone(client));
    console.log('pairing: ok');

    client = start('stream', 'stream', address, 'Desktop', '--resolution', '1280x720', '--fps', '60', '--display-mode', 'windowed',
      '--video-codec', 'H.264', '--video-decoder', 'software', '--packet-size', String(PACKET_BYTES), '--audio-on-host', '--no-vsync', '--no-frame-pacing');
    await until('the first frame', 90, () => {
      if (gone(client)) throw new Error('the client stopped before the first frame');
      return logs().includes('Received first video packet');
    });
    console.log('stream: started');
    const packets = proxy.udpFromHost.length;
    await sleep(5000);
    console.log(`packets per second from the host: ${(proxy.udpFromHost.length - packets) / 5}`);
    // The host ends the stream. One that an outage ended has its own statistics
    const streams = outage ? 2 : 1;
    const stats = await until('the client reports its statistics', (outage ? OUTAGE_AFTER + outage + 60 : 0) + seconds + 60, () => {
      if (end.report().ended) throw new Error(`the tunnel ended with reason ${end.report().ended}`);
      return logs().split('Global video stats').length > streams && videoStats(logs());
    });
    const record = await until('the client records the stream', 30, () => {
      const text = readNow(join(dir, 'network-report.jsonl'));
      return text.trim().split('\n').length >= streams && text;
    });
    console.log('client:', { decoder: clientReport(logs()).decoder, ...stats });
    const found = [...problems(stats), ...recordProblems(record)];
    if (found.length) throw new Error(found.join('; '));
    passed = true;
  } finally {
    client?.kill();
    end.stop();
    proxy?.close();
    if (!passed) for (const file of readdirSync(dir).filter((name) => /\.(out|log)$/.test(name))) console.log(`== ${file}\n${readFileSync(join(dir, file), 'utf8').slice(-6000)}`);
  }
}

async function main() {
  const { values, positionals: [role] } = parseArgs({
    allowPositionals: true,
    options: {
      pair: { type: 'string' },
      end: { type: 'string' },
      program: { type: 'string' },
      seconds: { type: 'string', default: '30' },
      outage: { type: 'string', default: '0' },
    },
  });
  if (!['host', 'client'].includes(role) || !values.pair || !values.end || !values.program) throw new Error('expected host or client, --pair, --end and --program');
  if (process.env.RUNNER_ENVIRONMENT !== 'github-hosted') throw new Error("only for GitHub's own machines: it opens a way in from the internet");
  const [name, port] = JSON.parse(readFileSync(join(root, 'packaging/brand.json'), 'utf8')).stun.split(':');
  const { address } = await lookup(name, { family: 4 });
  const closed = await changesPort(address, [Number(port), 53]); // Cloudflare's answers at both
  const side = role === 'host' ? hostSide : clientSide;
  await side({
    program: values.program,
    seconds: Number(values.seconds),
    outage: Number(values.outage),
    open: (ports = []) => meet({ role, board: commitBoard(values.pair), startEnd: () => tunnelEnd(values.end, [`${address}:${port}`, ...ports.map(String)]), closed }),
  });
  console.log('PASS');
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  main().then(() => process.exit(), (error) => { // a socket may still be closing
    const skipped = error instanceof NoWay;
    console.log(skipped ? `::warning::No stream: ${error.message}, so no tunnel can open` : `FAIL: ${error.message}`);
    process.exit(skipped ? 0 : 1);
  });
}
