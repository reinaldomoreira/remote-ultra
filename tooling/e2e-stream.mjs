// Real stream on one machine, unattended: starts our host and client, pairs them, streams, checks the client's statistics.
//   node tooling/e2e-stream.mjs [--seconds 20] [--codec H.264] [--encoder software] [--decoder software] [--bitrate <kbps>] [--resolution 1280x720] [--fps 60] [--host <sunshine>] [--client <moonlight>] [--stock-host] [--stock-client] [--pair-with <moonlight>] [--tunnel]
//   --pair-with pairs with a stock client, from which --client must take over the pairing and leave the original alone.
//   --network="--kbps 25000 --kbps-at 10:8000" puts bad-network.mjs in between, with its options except --port: then
//   lost frames are expected and do not fail the test, and `bitrates` lists what the host changed its bitrate to. It
//   fails when the link is slower than the bitrate and the host never lowered it, so keep something moving on the screen.
//   --tunnel puts both in one account, closes every address of the host to the client and streams through the tunnel that they
//   then open; see tunnel-rig.mjs. Fails too if the stream took another way or was not encrypted, or if the host pairs or shows
//   its web page through it. With --network the bad network is between the two ends of the tunnel.
//   --wsl host|client runs that program in the default WSL distribution, and so between two systems over WSL's network:
//   give it as a path in Linux. The other one runs on this Windows, whose firewall must let both
//   programs be reached, as their installers arrange. With the host in Linux, Linux must have no default route: this PC
//   would be its router, and a host doesn't pair with one.
//   --ssh host|client --ssh-to <user@address> runs that program on a Mac and the other one here, on this Windows, over the
//   real network: mac.mjs says what the Mac needs, and its `check` whether it is ready. Give the program as a path there.
//   The Mac's window shows, its screen stays on, and a person must have allowed there what macOS asks: a missing
//   permission ends the test with its name.
// macOS needs --host and --client: the programs inside the .app folders. So does Linux: the installed host, and AppRun of
// the unpacked AppImage; run it under xvfb-run there, or the client's window shows.
// Safe on a machine in use: own ports and settings, input off, and the client runs muted, on Windows
// on a hidden desktop (on macOS its window shows). It does use the GPU and CPU at high priority. It never looks at the picture, only at what both sides report.
import { spawn, spawnSync } from 'node:child_process';
import { createHash, randomBytes, randomInt } from 'node:crypto';
import { closeSync, mkdirSync, mkdtempSync, openSync, readFileSync, readdirSync, realpathSync, rmSync, writeFileSync } from 'node:fs';
import { request } from 'node:https';
import { createServer } from 'node:net';
import { tmpdir } from 'node:os';
import { dirname, join, posix, resolve } from 'node:path';
import { setTimeout as sleep } from 'node:timers/promises';
import { fileURLToPath } from 'node:url';
import { parseArgs } from 'node:util';
import { LISTEN, options as networkOptions, startProxy } from './bad-network.mjs';
import { agentScript, allow, localNetworkRefused, macSide, missingPermissions, quote, ssh as overSsh } from './mac.mjs';
import { awaySettings, certificateIn, clientCertificate, lastRecord, portProblems, readyAccount, savedHost, startRig, tunnelProblems, tunnelVariable } from './tunnel-rig.mjs';
import { inLinux, kill, linuxPath, linuxSide } from './wsl.mjs';

// The numbers of the "Global video stats" block Moonlight logs when a stream ends, or null without one.
export function videoStats(log) {
  const block = log.split('Global video stats').pop();
  if (block === log) return null;
  const number = (label) => {
    const found = new RegExp(`${label}: ([\\d.]+)`).exec(block);
    return found ? Number(found[1]) : NaN;
  };
  const host = /Host processing latency min\/max\/average: [\d.]+\/[\d.]+\/([\d.]+)/.exec(block);
  return {
    decodedFps: number('Decoding frame rate'),
    renderedFps: number('Rendering frame rate'),
    networkDropPercent: number('Frames dropped by your network connection'),
    hostMs: host ? Number(host[1]) : NaN,
    decodeMs: number('Average decoding time'),
    queueMs: number('Average frame queue delay'),
    renderMs: number('Average rendering time \\(including monitor V-sync latency\\)'),
  };
}

// What the client received and with what it decoded, from its log.
export function clientReport(log) {
  const [, resolution = 'unknown', codec = 'unknown'] = /Video stream: (\d+x\d+) [\d.]+ FPS \(Codec: (.+?)\)/.exec(log.split('Global video stats').pop()) ?? [];
  const [, renderer, backend] = [...log.matchAll(/Renderer '(.+?)'(?: with '(.+?)' backend)? chosen/g)].pop() ?? [];
  return { resolution, codec, decoder: backend ?? renderer ?? 'unknown' };
}

// Moonlight 6.2.0 cuts the pairing key at its first zero byte and may then call the right PIN wrong (1 pairing in 16).
// Fixed after that release, so only a stock client may do it: --stock-client.
export function hitsKeyBug(hostLog, pin) {
  const salt = [...hostLog.matchAll(/ salt -- ([0-9a-f]{32})/g)].at(-1)?.[1];
  if (!salt) return false;
  return createHash('sha256').update(Buffer.from(salt, 'hex')).update(pin).digest().subarray(0, 16).includes(0);
}

// Where a client keeps its settings, relative to its portable folder. Qt names the folder after the organization, on macOS
// after its domain. `brand`: packaging/brand.json, null for stock Moonlight.
export function settingsFile(brand, platform) {
  const folder = platform === 'darwin'
    ? brand?.id.split('.').reverse().join('.') ?? 'moonlight-stream.com'
    : brand?.name ?? 'Moonlight Game Streaming Project';
  return `${folder}/${brand?.name ?? 'Moonlight'}.ini`;
}

// The certificate and key of a client, from its settings
export const identity = (ini) => ini.match(/^(certificate|key)=.+$/gm)?.sort().join('\n') ?? '';

// Why the stream is not acceptable, as messages.
export function problems(stats, { badNetwork = false } = {}) {
  if (!stats) return ['the client logged no video statistics: no frame was shown'];
  const out = [];
  // Of 60 requested. Low on purpose: a CI machine without a GPU must pass, a stalled stream must not.
  if (!(stats.decodedFps >= 10)) out.push(`too few frames decoded per second: ${stats.decodedFps}`);
  if (!(stats.renderedFps >= 10)) out.push(`too few frames shown per second: ${stats.renderedFps}`);
  // Includes what the client discards while its decoder starts, a few percent of a short run.
  if (!badNetwork && !(stats.networkDropPercent < 10)) out.push(`frames lost on the way: ${stats.networkDropPercent}%`);
  return out;
}

// Why our client's own record of its last stream (network-report.jsonl) is wrong for one that worked, as messages.
export function recordProblems(text) {
  const last = JSON.parse(text.trim().split('\n').at(-1));
  return last.success === true && Number.isFinite(last.firstFrameMs) && last.path && last.path !== 'unreachable'
    ? [] : [`the client recorded the stream wrongly: ${JSON.stringify(last)}`];
}

// What the host did, from its verbose log: the encoder of the stream, the frames sent, those with a new
// screen image, whether the video was encrypted, and the bitrates the host changed to, in kbps.
export function hostReport(log) {
  const sent = log.match(/Sent Frame seq .*/g) ?? [];
  return {
    encoderFound: !log.includes("Couldn't find any working encoder matching"),
    encoder: [...log.matchAll(/Creating encoder \[(.+?)\]/g)].pop()?.[1] ?? 'none',
    sent: sent.length,
    captured: sent.filter((line) => !/ Dupe\b/.test(line)).length,
    encrypted: log.includes('Video encryption enabled'),
    bitrates: [...log.matchAll(/Adaptive bitrate: (\d+) kbps/g)].map((found) => Number(found[1])),
  };
}

// Why the host's bitrate is wrong for a link this slow, as messages. A limit counts once the host had 10 seconds for it.
export function networkProblems({ conditions, changes }, { bitrates, bitrateKbps, seconds }) {
  const limits = [conditions.kbps, ...changes.filter(({ after }) => after + 10_000 <= seconds * 1000).map(({ kbps }) => kbps)];
  const slowest = Math.min(...limits.map((kbps) => kbps ?? Infinity));
  return slowest < bitrateKbps && !bitrates.some((kbps) => kbps < bitrateKbps)
    ? [`the host kept ${bitrateKbps} kbps on a link of ${slowest} kbps`] : [];
}

const CODECS = { 'H.264': /264/, HEVC: /hevc|265/, AV1: /av1/ };

// Both programs fall back to another codec or to software without failing: catches that, no capture, and a frozen host.
// `sentLastSecond`: frames the host sent in the final second.
export function hostProblems({ encoder, encoderFound, captured }, sentLastSecond, { codec, software, captureUnknown = false }) {
  const out = [];
  if (!CODECS[codec]?.test(encoder)) out.push(`asked for ${codec}, the host used ${encoder}`);
  if (encoder.startsWith('lib') !== software) out.push(`asked for ${software ? 'software' : 'GPU'} encoding, the host used ${encoder}`);
  if (!encoderFound) out.push(`the encoder asked for does not work, the host used ${encoder}`);
  if (!captured && !captureUnknown) out.push('the host never captured the screen');
  if (!(sentLastSecond >= 10)) out.push(`the stream froze: ${sentLastSecond} frames in the last second`);
  return out;
}

export async function until(what, seconds, check) {
  const deadline = Date.now() + seconds * 1000;
  while (Date.now() < deadline) {
    const value = await check();
    if (value) return value;
    await sleep(250);
  }
  throw new Error(`timed out after ${seconds}s: ${what}`);
}

// For xwininfo and xwd: a look at the whole screen fails when a window closes meanwhile
export function look(command, ...args) {
  for (let tries = 0; tries < 20; tries++) {
    const { status, stdout } = spawnSync(command, args, { maxBuffer: 2 ** 26 });
    if (status === 0) return stdout;
  }
  throw new Error(`${command} fails`);
}

const free = (port) => new Promise((done) => {
  const server = createServer().on('error', () => done(false));
  server.listen(port, '127.0.0.1', () => server.close(() => done(true)));
});

// A base port whose TCP ports nobody uses: HTTPS, HTTP, web interface and RTSP. Random, so parallel runs don't meet.
// Below 32768, from where Linux takes ports for outgoing connections: one of those could come before the host starts.
async function freePort() {
  for (;;) {
    const port = 20000 + randomInt(12000);
    const open = await Promise.all([-5, 0, 1, 21].map((offset) => free(port + offset)));
    if (open.every(Boolean)) return port;
  }
}

export function serviceCommand(command, service) {
  const done = spawnSync('powershell', ['-NoProfile', '-Command', command, service], { encoding: 'utf8', timeout: 60_000 });
  if (done.status !== 0) throw new Error(`${command} ${service}: ${done.error ?? done.stderr}`);
}

const root = join(dirname(fileURLToPath(import.meta.url)), '..');

export const HOST = join(root, 'sunshine/build/sunshine.exe');
export const CLIENT = join(root, 'moonlight-qt/build/deploy-x64-release/Moonlight.exe');

async function main() {
  const { values: opt } = parseArgs({
    options: {
      seconds: { type: 'string', default: '20' },
      codec: { type: 'string', default: 'H.264' },
      encoder: { type: 'string' },
      decoder: { type: 'string', default: 'hardware' },
      bitrate: { type: 'string' },
      network: { type: 'string' },
      host: { type: 'string', default: HOST },
      client: { type: 'string', default: CLIENT },
      'stock-host': { type: 'boolean', default: false },
      'stock-client': { type: 'boolean', default: false },
      'pair-with': { type: 'string' },
      wsl: { type: 'string' },
      ssh: { type: 'string' },
      'ssh-to': { type: 'string' },
      tunnel: { type: 'boolean', default: false },
      resolution: { type: 'string' },
      fps: { type: 'string' },
    },
  });
  const { hostLog, ...report } = await stream({
    ...opt, bitrateKbps: opt.bitrate, stockHost: opt['stock-host'], stockClient: opt['stock-client'], pairWith: opt['pair-with'],
    sshTo: opt['ssh-to'],
  });
  console.log('stream:', report);
  console.log('PASS');
}

// How a program ended. Windows shows and records no crash of a program that Node started, only a code like 0xc0000005.
export const exitReason = (code, signal) => signal ?? (code > 255 ? `code 0x${code.toString(16)}` : `code ${code}`);

// Runs one stream and returns what both sides report, plus the host's log. Throws when the stream is not acceptable.
// `onStreaming({ hostPid, launcherPid })` runs from the first frame on (the client is the launcher's child); the stream
// lasts until it settles, and at least `seconds`.
// `wsl`: 'host' or 'client', the one that runs in Linux while the other runs on this Windows.
// `ssh`: the same with the Mac `sshTo` (user@address) in the place of Linux.
// `showClient`: on Windows too the client's window is on the desktop, where it gets the focus and real input.
// `service`: the name of the Windows service that runs the host, which then replaces its settings.
// `tunnel`: true for a stream through the tunnel, 'direct' for one without bad-network.mjs in the middle of it.
// With `run(rig)`, this only prepares the paired host and client, and returns what `run` does; without `client`, the host alone.
export async function stream({
  seconds, codec, encoder, decoder = 'hardware', host: hostPath, client: clientPath,
  resolution = '1280x720', fps = 60, bitrateKbps, hostSettings = {}, clientEnv = {}, onStreaming, network, run,
  stockHost = false, stockClient = false, pairWith, port, service, showClient = false, wsl, ssh, sshTo, tunnel = false, packetSize,
}) {
  if (service && process.env.RUNNER_ENVIRONMENT !== 'github-hosted') throw new Error('only a throwaway machine may lose the settings of its installed host');
  if (![undefined, 'host', 'client'].includes(wsl)) throw new Error(`--wsl: expected host or client, got ${wsl}`);
  if (wsl && (network !== undefined || pairWith || service)) throw new Error('--wsl does not go with --network, --pair-with or a service');
  if (![undefined, 'host', 'client'].includes(ssh)) throw new Error(`--ssh: expected host or client, got ${ssh}`);
  if (!ssh !== !sshTo) throw new Error('--ssh and --ssh-to go together');
  if (ssh && (wsl || network !== undefined || pairWith || service || run || stockClient)) throw new Error('--ssh does not go with --wsl, --network, --pair-with, --stock-client, a service or another test');
  if (tunnel && (wsl || ssh || service || stockHost || stockClient || pairWith)) throw new Error('--tunnel does not go with --wsl, --ssh, a stock program or a service');
  const linux = wsl && linuxSide();
  const mac = ssh && await macSide(sshTo);
  const hostOnMac = ssh === 'host';
  const clientOnMac = ssh === 'client';
  const hostInLinux = wsl === 'host';
  const clientInLinux = wsl === 'client';
  const hostAddress = (hostOnMac && mac.address) || mac?.pcAddress || (hostInLinux ? linux.address : linux?.windowsAddress ?? '127.0.0.1');
  const clientPlatform = clientOnMac ? 'darwin' : clientInLinux ? 'linux' : process.platform;
  const hostExe = hostOnMac ? mac.path(hostPath) : hostInLinux ? hostPath : resolve(hostPath);
  const clientExe = clientOnMac ? mac.path(clientPath) : clientInLinux ? clientPath : clientPath && resolve(clientPath);
  port ??= await freePort();
  const badNetwork = network !== undefined;
  if (badNetwork) bitrateKbps ??= 10_000; // the client's own default for this resolution, needed to judge the host
  const conditions = badNetwork && networkOptions(['--port', String(port), ...network.split(/\s+/).filter(Boolean)]);
  const address = `${badNetwork && !tunnel ? LISTEN : hostAddress}:${port}`;
  const password = randomBytes(12).toString('hex');
  const made = mkdtempSync(join(tmpdir(), 'remote-ultra-e2e-'));
  const dir = wsl ? realpathSync.native(made) : made; // Linux doesn't know the short name of a folder
  const forHost = (file) => (hostOnMac ? `${mac.dir}/${file}` : hostInLinux ? linuxPath(join(dir, file)) : join(dir, file));
  const children = [];

  let host;
  let hostFailed;
  const hostStopped = new Promise((_, fail) => { hostFailed = fail; }); // never with a service: it has no process to watch
  hostStopped.catch(() => {}); // seen by whatever waits for it
  let hostKilled = false;
  const start = (name, exe, args, { input, ...options }) => {
    // What ran beside a host that stopped may go on, and nobody would stop a client it starts now
    if (host && gone(host)) throw new Error('the host is gone');
    const log = openSync(join(dir, `${name}.out`), 'a');
    const child = spawn(exe, args, { ...options, stdio: [input ? 'pipe' : 'ignore', log, log] });
    closeSync(log);
    child.on('error', (error) => { child.failure = error; });
    child.stdin?.on('error', () => {}); // it ended first, which its exit tells
    child.stdin?.write(input);
    children.push(child);
    return child;
  };
  // `pattern`: how the command lines of the program and of its successors begin
  const startInLinux = (name, pattern, exe, args, options) => {
    // A stream that reconnects goes on in a new process, which writes to the same output: it closes with this child
    const untilTheLast = ['-c', '"$@"; while pgrep -f "^$0" > /dev/null; do sleep 0.2; done', pattern, exe, ...args];
    const child = start(name, ...inLinux('sh', untilTheLast, options));
    child.kill = (signal) => kill(pattern, signal);
    return child;
  };
  const startOnMac = (name, exe, args, options) => {
    const child = start(name, ...overSsh(sshTo), { input: agentScript(mac.dir, name, exe, args, options) });
    const kill = child.kill.bind(child);
    child.kill = (signal) => (signal === 'SIGKILL' ? kill() : child.stdin.end());
    return child;
  };
  const gone = (child) => child.failure || child.exitCode !== null || child.signalCode !== null;
  // Windows ends a killed program at once; elsewhere it is asked to quit, and may not
  const stop = async (child) => {
    if (gone(child)) return;
    child.kill();
    await until('the program quits', 12, () => gone(child)).catch(() => child.kill('SIGKILL'));
  };
  // For a test of what a dead host leaves behind: any other end of the host fails the run
  const killHost = (signal = 'SIGKILL') => {
    hostKilled = true;
    host.kill(signal);
    return host;
  };
  const api = (method, path, body) => new Promise((done, fail) => {
    const req = request({
      host: hostAddress, port: port + 1, method, path: `/api/${path}`, timeout: 30_000, // the host answers a refused PIN only after 10 s
      auth: `e2e:${password}`, rejectUnauthorized: false, // the host signs its own certificate
      headers: { 'Content-Type': 'application/json' },
    }, (res) => {
      let text = '';
      res.on('data', (part) => { text += part; });
      res.on('end', () => {
        if (res.statusCode === 200) done(JSON.parse(text));
        else fail(new Error(`${method} ${path}: HTTP ${res.statusCode} ${text}`));
      });
    });
    req.on('timeout', () => req.destroy(new Error(`${method} ${path}: no answer`)));
    req.on('error', fail);
    req.end(body && JSON.stringify(body));
  });
  // A file that a client on a Mac writes
  const readClient = (file) => {
    if (clientOnMac) mac.pull(dir);
    return readFileSync(file, 'utf8');
  };
  const clientLogs = () => {
    if (clientOnMac) mac.pull(dir);
    return readdirSync(dir)
      .filter((file) => /^(.+-\d+\.log|stream\.out)$/.test(file))
      .map((file) => readFileSync(join(dir, file), 'utf8')).join('\n');
  };

  const hostLog = () => readFileSync(join(dir, service ? 'sunshine.log' : 'host.out'), 'utf8');
  const report = () => hostReport(hostLog());

  let passed = false;
  let proxy;
  let tunnelRig;
  let tunnelEnv = {};
  try {
    if (tunnel) {
      tunnelRig = await startRig({ network: conditions || {}, direct: tunnel === 'direct' });
      proxy = tunnelRig.introducer?.proxy;
    } else if (badNetwork) proxy = await startProxy(conditions);
    writeFileSync(join(dir, 'apps.json'), JSON.stringify({ env: {}, apps: [{ name: 'Desktop' }] }));
    const conf = service ? join(dirname(hostExe), 'config/sunshine.conf') : join(dir, 'sunshine.conf');
    writeFileSync(conf, Object.entries({
      port,
      file_apps: forHost('apps.json'),
      file_state: forHost('state.json'),
      credentials_file: forHost('state.json'),
      pkey: forHost('key.pem'),
      cert: forHost('cert.pem'),
      log_path: forHost('sunshine.log'),
      bind_address: hostAddress,
      system_tray: 'disabled',
      install_steam_audio_drivers: 'disabled',
      keyboard: 'disabled',
      mouse: 'disabled',
      controller: 'disabled',
      min_log_level: 'verbose', // reports every frame sent
      nvenc_opengl_vulkan_on_dxgi: 'disabled', // a global driver setting the host restores only on a clean exit
      ...(encoder && { encoder }),
      ...hostSettings,
    }).map(([key, value]) => `${key} = ${value}\n`).join(''));
    if (hostOnMac) mac.push(dir, 'apps.json', 'sunshine.conf');
    const brand = JSON.parse(readFileSync(join(root, 'packaging/brand.json'), 'utf8'));
    const pairingSettings = settingsFile(stockClient || pairWith ? null : brand, clientPlatform); // of the client that pairs

    // Sunshine finds its assets relative to the working directory
    const inBuild = {
      cwd: hostInLinux ? dir : dirname(hostExe),
      ...(tunnel && { env: { ...process.env, REMOTE_ULTRA_MAILBOX: tunnelRig.hostUrl } }),
    };
    const setLogin = [hostExe, [hostInLinux || hostOnMac ? forHost('sunshine.conf') : conf, '--creds', 'e2e', password], inBuild];
    const [exe, args, options] = hostOnMac
      ? [...overSsh(sshTo), { input: `cd ${quote(posix.dirname(hostExe))} && HOME=${quote(mac.dir)} exec ${[hostExe, ...setLogin[1]].map(quote).join(' ')} 2>&1` }]
      : hostInLinux ? inLinux(...setLogin) : setLogin;
    const creds = spawnSync(exe, args, { ...options, timeout: 60_000 });
    if (creds.status !== 0) throw new Error(`could not set the host's login: ${creds.error ?? `${creds.stdout}${creds.stderr}`}`);
    let waiting; // of the host that runs now: crashHost() ends one before
    const startHost = () => {
      const own = new AbortController();
      waiting = own;
      host = hostOnMac
        ? startOnMac('host', hostExe, [forHost('sunshine.conf')], {
          cwd: posix.dirname(hostExe), env: { HOME: mac.dir }, // where it keeps what has no setting, away from an installed Sunshine
        })
        : hostInLinux ? startInLinux('host', hostExe, hostExe, [forHost('sunshine.conf')], inBuild)
        : start('host', hostExe, [conf], inBuild);
      hostKilled = false;
      host.once('error', hostFailed);
      host.once('exit', (code, signal) => {
        own.abort(); // it also stops at the end of every run
        if (!hostKilled) hostFailed(new Error(`the host stopped with ${exitReason(code, signal)}`));
      });
    };
    const hostAnswers = async () => {
      await until('the host answers', 60, async () => {
        if (host && gone(host)) throw new Error('the host stopped at startup');
        return api('GET', 'clients/list').catch(() => null);
      });
      console.log('host: running');
    };
    if (service) serviceCommand('Restart-Service', service);
    else startHost();
    await hostAnswers();
    if (hostOnMac) {
      const answer = await api('GET', 'permissions').catch(() => ({ permissions: [] })); // a stock host may not know the question
      console.log('permissions on the Mac:', Object.fromEntries(answer.permissions.map(({ id, status }) => [id, status])));
      const missing = missingPermissions(answer);
      if (missing.length) throw new Error(missing.map((permission) => allow(permission, hostExe)).join('; '));
    }
    if (clientOnMac && !mac.reaches(port)) throw new Error(`the Mac does not reach ${address}: the firewall of this PC must let ${hostExe} be reached`);
    // Kills the host as a crash would, and starts it again, after `whileGone()`. Its service does that by itself.
    const crashHost = async (whileGone) => {
      if (service) {
        serviceCommand('Stop-Process -Force -Name', 'sunshine');
      } else {
        killHost();
        await until('the host is gone', 12, () => gone(host));
        host = undefined;
        whileGone?.();
        startHost();
      }
      await hostAnswers();
    };

    if (!clientPath) {
      const result = await Promise.race([hostStopped, run({ dir, address, api, hostLog, crashHost })]);
      passed = true;
      return result;
    }

    const startIn = (home, name, args, exe = clientExe, env = {}) => {
      const settings = { SDL_AUDIODRIVER: 'dummy', ...clientEnv, ...tunnelEnv, ...env };
      if (clientOnMac) return startOnMac(name, exe, args, { env: settings });
      if (clientInLinux) return startInLinux(name, dirname(exe), exe, args, { cwd: home, env: settings });
      const hidden = { cwd: home, env: { ...process.env, ...settings } };
      // Only Windows has hidden desktops: elsewhere the client's window shows
      return process.platform === 'win32' && !showClient
        ? start(name, 'powershell', [
          '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', join(root, 'tooling/hidden-desktop.ps1'), exe, ...args,
        ], hidden)
        : start(name, exe, args, hidden);
    };
    // Pairs a client that keeps its identity and settings in the folder `home`; `access` goes into the answer to its PIN,
    // `env` into its environment when it streams
    const pairClient = async (name, home, access = {}, env = {}) => {
      const settings = join(home, pairingSettings);
      mkdirSync(dirname(settings), { recursive: true });
      writeFileSync(join(home, 'portable.dat'), '');
      const pin = '4321';
      let pairing;
      for (;;) {
        // Keeps the test out of the user's Discord status and away from the other hosts on the network. Written for every
        // attempt: a client that already knows the host may miss it (see below).
        writeFileSync(settings, '[General]\nrichpresence=false\nmdns=false\n');
        if (clientOnMac) mac.push(dir, 'portable.dat', pairingSettings);
        pairing = startIn(home, `pair-${name}`, ['pair', address, '--pin', pin], pairWith ? resolve(pairWith) : clientExe);
        const pending = await until('the client asks to pair', 60, async () => {
          if (gone(pairing)) throw new Error('the client stopped before pairing');
          return (await api('GET', 'pin')).pairings[0];
        }).catch((error) => { throw clientOnMac ? new Error(`${error.message}; most likely a permission: ${allow('Local Network', clientExe)}`) : error; });
        const answer = await api('POST', 'pin', { pairing_id: pending.id, pin, name, ...access });
        if (answer.status) break;
        if (!(stockClient || pairWith) || !hitsKeyBug(hostLog(), pin)) throw new Error('the client and the host disagree on the PIN');
        console.log('pairing: again, the key had a zero byte');
        await stop(pairing);
      }
      await until('the host lists the client', 20, async () => (await api('GET', 'clients/list')).named_certs?.some((client) => client.name === name));
      // The client saves the pairing, then waits on a dialog. Before pairing it saves an empty
      // certificate, and until the backup is gone the save is incomplete: the next start would restore the backup.
      await until('the client saves the pairing', 30, () => {
        let saved;
        try {
          saved = readClient(settings);
        } catch (error) {
          if (error.code !== 'EBUSY') throw error; // Windows: the client is writing it right now
          return false;
        }
        return /srvcert=.*BEGIN CERTIFICATE-----\\n\w/.test(saved) && !saved.includes('hostsbackup');
      });
      await stop(pairing);
      console.log('pairing: ok');
      if (proxy && !tunnel) {
        // The host reports 127.0.0.1 as its address, which the client would try first, around the proxy
        writeFileSync(settings, readFileSync(settings, 'utf8').replace(/(localaddress=)127\.0\.0\.1\b/g, `$1${LISTEN}`));
      }
      return (streamName, args) => startIn(home, streamName, args, clientExe, env);
    };
    const startClient = await pairClient('e2e', dir);

    let computer = address; // what the client is told to stream from
    if (tunnel) {
      const settings = join(dir, pairingSettings);
      const ini = readFileSync(settings, 'utf8');
      const hostCertificate = certificateIn(readFileSync(join(dir, 'cert.pem'), 'utf8'));
      const account = readyAccount({ hostCertificate, clientCertificate: clientCertificate(ini) });
      await crashHost(() => writeFileSync(join(dir, 'account.json'), JSON.stringify(account.host)));
      await until('the host reaches the mailbox', 60, async () => (await api('GET', 'account')).connected);
      if (tunnelRig.introducer) tunnelRig.introducer.hostKey = Buffer.from(account.host.private_key, 'hex');
      writeFileSync(settings, awaySettings(ini, account.client));
      computer = savedHost(ini);
      tunnelEnv = { REMOTE_ULTRA_MAILBOX: tunnelRig.clientUrl, REMOTE_ULTRA_TUNNEL: tunnelVariable(hostCertificate) };
      console.log('tunnel: both are in one account, and the client knows no address that answers');
    }

    if (run) {
      const result = await Promise.race([hostStopped, run({ dir, address: computer, introducer: tunnelRig?.introducer, api, auth: `e2e:${password}`, killHost, crashHost, startClient, startIn, pairClient, hostLog, hostPid: host?.pid, gone, proxy, linux })]);
      passed = true;
      return result;
    }

    const paired = readFileSync(join(dir, pairingSettings), 'utf8');
    const streaming = startClient('stream', [
      'stream', computer, 'Desktop', '--resolution', resolution, '--fps', String(fps), '--display-mode', 'windowed',
      '--video-codec', codec, '--video-decoder', decoder, '--audio-on-host', '--no-vsync', '--no-frame-pacing',
      ...(bitrateKbps ? ['--bitrate', String(bitrateKbps)] : []),
      ...(packetSize ? ['--packet-size', String(packetSize)] : []),
    ]);
    // On macOS Moonlight 6.2.0 misses a host that is online before it listens, and gives up (fixed in our client):
    // keep the host silent until it listens.
    if (stockClient && process.platform === 'darwin') {
      host.kill('SIGSTOP');
      await sleep(4000);
      host.kill('SIGCONT');
    }
    await until('the first frame', 60, () => {
      if (gone(streaming)) throw new Error('the client stopped before the first frame');
      return /Received first video packet/.test(clientLogs());
    }).catch((error) => { throw hostOnMac && localNetworkRefused(hostLog()) ? new Error(allow('Local Network', hostExe)) : error; });
    const [atPorts] = await Promise.race([hostStopped, Promise.all([
      tunnelRig?.introducer?.tunnels.length ? portProblems(tunnelRig.introducer.tunnels.at(-1), { auth: `e2e:${password}`, certificate: readFileSync(join(dir, 'cert.pem'), 'utf8') }) : [],
      sleep(Number(seconds) * 1000, undefined, { signal: waiting?.signal }).catch(() => { throw new Error(`the host stopped within the ${seconds} s of the stream`); }),
      onStreaming?.({ hostPid: host.pid, launcherPid: streaming.pid }),
    ])]);
    const before = report();
    await sleep(1000);
    const after = report();
    if (gone(streaming)) throw new Error('the client stopped during the stream');
    await api('POST', 'apps/close', {});
    const stats = await until('the client reports its statistics', 30, () => videoStats(clientLogs()));
    // Written once the window closed, after the statistics
    const record = !stockClient && await until('the client records the stream', 30, () => {
      try {
        return readClient(join(dir, 'network-report.jsonl'));
      } catch (error) {
        if (!['ENOENT', 'EBUSY', 'EPERM'].includes(error.code)) throw error; // Windows: the client is replacing it right now
        return null;
      }
    });
    if (pairWith) {
      await stop(streaming); // it may still be writing
      if (readFileSync(join(dir, pairingSettings), 'utf8') !== paired) throw new Error("the client changed stock Moonlight's settings");
      if (!identity(paired) || identity(readFileSync(join(dir, settingsFile(brand, process.platform)), 'utf8')) !== identity(paired)) {
        throw new Error("the client did not take over stock Moonlight's key");
      }
      console.log('import: ok');
    }
    const found = [
      ...problems(stats, { badNetwork }),
      ...(record ? recordProblems(record) : []),
      ...atPorts,
      ...(tunnel ? tunnelProblems({
        record: lastRecord(record), encrypted: after.encrypted, introducer: tunnelRig.introducer, connections: (await api('GET', 'connections')).connections,
      }) : []),
      ...(badNetwork ? networkProblems(conditions, { bitrates: after.bitrates, bitrateKbps: Number(bitrateKbps), seconds: Number(seconds) }) : []),
      ...(proxy && proxy.udpFromHost.length < after.sent ? ['the stream went around the proxy'] : []),
      ...hostProblems(after, after.sent - before.sent, {
        codec,
        software: encoder === 'software',
        // Sunshine v2026.914 doesn't time its frames on macOS and so reports every one as a repeat
        captureUnknown: stockHost && (hostOnMac || (!ssh && process.platform === 'darwin')),
      }),
    ];
    if (found.length) {
      console.log('stream:', { ...after, ...clientReport(clientLogs()), ...stats });
      throw new Error(found.join('; '));
    }
    passed = true;
    return { ...after, ...clientReport(clientLogs()), ...stats, hostLog: hostLog() };
  } catch (error) {
    // A host that dies shows first as a refused connection, a client that stops or a timeout
    if (host) await Promise.race([hostStopped, sleep(1000)]);
    throw error;
  } finally {
    // The client first, so the host ends the session and undoes what it changed for it
    for (const child of children) if (child !== host) await stop(child);
    if (host && !gone(host)) {
      await api('POST', 'apps/close', {}).catch(() => {});
      await sleep(2000);
    }
    const crashed = passed && host && gone(host) && !hostKilled; // closing the app closes the encoders, which can crash it too
    if (crashed) passed = false;
    if (host) await stop(host);
    try {
      if (service) serviceCommand('Stop-Service', service);
    } catch (error) {
      console.error(error.message); // not thrown: it would hide why the test failed
    }
    if (tunnelRig) tunnelRig.close();
    else proxy?.close();
    if (mac) {
      try {
        if (!passed && clientOnMac) mac.pull(dir);
      } catch (error) {
        console.error(error.message);
      }
      await mac.close();
    }
    await sleep(1000); // Windows frees the files a moment after the exit
    if (passed && !process.env.KEEP) rmSync(dir, { recursive: true, force: true, maxRetries: 10 });
    else console.error(`logs kept in ${dir}`);
    if (crashed) await hostStopped;
  }
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  main().catch((error) => {
    console.error(`FAIL: ${error.message}`);
    process.exitCode = 1;
  });
}
