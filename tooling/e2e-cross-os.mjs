// Host and client on two systems, Windows and Linux, unattended, on top of e2e-stream.mjs and its --wsl: discovery on the
// network, text and a file each way (a Linux host only receives files), an outage, and what is encrypted by default.
//   node tooling/e2e-cross-os.mjs --wsl host|client --host <sunshine> --client <moonlight>
// Not on a machine in use: it replaces the clipboard, puts files in Downloads, and cuts and changes the network of the
// WSL distribution, as tooling/cross-os.sh sets it up: with iptables, and for the host a Wayland session and wl-clipboard, for
// the client an X server, xclip and a window manager, because the client shares its clipboard only with the keyboard.
import { existsSync, mkdirSync, readFileSync, readdirSync, rmSync, writeFileSync } from 'node:fs';
import { basename, dirname, join } from 'node:path';
import { setTimeout as sleep } from 'node:timers/promises';
import { fileURLToPath } from 'node:url';
import { parseArgs } from 'node:util';
import { copy, downloads, powershell } from './e2e-files.mjs';
import { count, lostFrames, requestedApps, tools } from './e2e-sessions.mjs';
import { hostReport, problems as streamProblems, settingsFile, stream, until, videoStats } from './e2e-stream.mjs';
import { run as wsl } from './wsl.mjs';

const OUTAGE_SECONDS = 15;
const brand = JSON.parse(readFileSync(new URL('../packaging/brand.json', import.meta.url), 'utf8'));

// What a person does at each computer. Paths are as this Windows opens them; `native` gives the system's own.
const windows = {
  downloads: downloads(),
  data: process.env.LOCALAPPDATA,
  native: (path) => path,
  copyText: (text) => powershell(`Set-Clipboard -Value ([Text.Encoding]::UTF8.GetString([Convert]::FromBase64String('${Buffer.from(text).toString('base64')}')))`),
  text: () => powershell('[Console]::OutputEncoding=[Text.Encoding]::UTF8;Get-Clipboard -Raw'),
};
function linuxDesktop({ share, home }, wayland) {
  // They stay in the background to answer, and would keep the output open
  const copyText = (input) => wsl(['--exec', 'setsid', '--wait', ...(wayland ? ['wl-copy', '--type', 'text/plain;charset=utf-8'] : ['xclip', '-selection', 'clipboard', '-t', 'UTF8_STRING'])],
    { input, stdio: ['pipe', 'ignore', 'ignore'] });
  const native = (path) => path.replaceAll('\\', '/').replace(share, '');
  return {
    downloads: `${share}${home}/Downloads`,
    data: `${share}${home}/.local/share`,
    native,
    copyText,
    text: () => wsl(['--exec', ...(wayland ? ['wl-paste', '--no-newline'] : ['xclip', '-selection', 'clipboard', '-o', '-t', 'UTF8_STRING'])]),
  };
}

// The content, once the file is whole. Not opened before: Windows can't give a file its name while someone reads what holds the name.
const received = (path) => {
  const files = existsSync(dirname(path)) ? readdirSync(dirname(path)) : [];
  return files.includes(basename(path)) && !files.some((name) => name.endsWith('.ru-part')) && readFileSync(path);
};

async function crossTest(rig, { wsl: where }) {
  const { dir, address, api, hostLog, gone, startIn, linux } = rig;
  const [host, client] = where === 'host' ? [linuxDesktop(linux, true), windows] : [windows, linuxDesktop(linux, false)];
  const { output, open, framesPerSecond } = tools(rig, 'H.264', 'software');
  const asRoot = (script) => wsl(['-u', 'root', '--exec', 'sh', '-ec', script]);
  const streams = () => count(hostLog(), 'New streaming session started');
  const problems = [];

  // A client that never heard of the host
  const stranger = join(dir, 'stranger');
  const settings = join(stranger, settingsFile(brand, where === 'client' ? 'linux' : 'win32'));
  mkdirSync(dirname(settings), { recursive: true });
  writeFileSync(join(stranger, 'portable.dat'), '');
  writeFileSync(settings, '[General]\nrichpresence=false\nmdns=true\n');
  // The main window looks for hosts only while it has the keyboard, a command always. It asks once a minute, and a lost
  // question is not a failure: three tries.
  for (let attempt = 1, found = false; !found; attempt++) {
    const looking = startIn(stranger, 'discovery', ['stream', 'nobody', 'Desktop']);
    found = await until('the client finds the host on the network', 25, () => output('discovery').includes(`from mDNS with local address "${address}"`))
      .catch((error) => {
        if (attempt === 3) throw error;
        console.log('discovery: no answer, again');
        return false;
      });
    looking.kill();
    await until('the client stops', 20, () => gone(looking));
  }
  console.log('discovery: ok');

  const close = async ({ name, launcher }) => {
    await api('POST', 'apps/close', {});
    await until(`${name} ends`, 40, () => gone(launcher));
    const stats = { ...videoStats(output(name)), lostFrames: lostFrames(output(name)) };
    console.log(`${name}:`, stats);
    problems.push(...streamProblems(stats).map((problem) => `${name}: ${problem}`));
  };

  // The client looks at its clipboard when its window gets the keyboard, so the first text is there before the stream
  const lines = (way, side) => [`${way}: ação 你好 👍`, 'line 2'].join(side === windows ? '\r\n' : '\n');
  const arrives = async (way, side) => {
    let last;
    await until(`the text from ${way}`, 30, () => {
      try {
        last = side.text();
      } catch (error) {
        last = error.message; // an empty clipboard, or another program has it open
      }
      return last === lines(way, side);
    }).catch((error) => problems.push(`${error.message}, it has ${JSON.stringify(last)}`));
    console.log(`clipboard, ${way}:`, JSON.stringify(last));
  };
  client.copyText(lines('client to host', client));
  const text = await open('text', 'Desktop');
  if (hostReport(hostLog()).encrypted) problems.push('the video is encrypted on the local network, which is not the default');
  await arrives('client to host', host);
  host.copyText(lines('host to client', host));
  await arrives('host to client', client);
  await sleep(3000); // too short a stream has no statistics
  await close(text);

  // The client starts from the record that a stream leaves for the one that continues it, as in e2e-files.mjs
  const offers = where === 'client'; // a Wayland host receives files but offers none
  const tag = `ru-e2e-${Date.now()} `;
  const [sent, saved] = ['Relatório nº 1 & ata.txt', 'Orçamento (março) #2.txt'].map((name) => tag + name);
  const content = Buffer.from('linha 1\r\nlinha 2\n\0\xff', 'latin1');
  const outbox = (side) => (side === windows ? dir : dirname(side.downloads));
  const [upload, offer] = [join(outbox(client), sent), join(outbox(host), saved)];
  const [arrivedUp, arrivedDown] = [join(host.downloads, sent), join(client.downloads, saved)];
  try {
    writeFileSync(upload, content);
    writeFileSync(offer, content);
    if (offers) copy([offer]);
    const uuid = /\\uuid=([\w-]+)/.exec(readFileSync(join(dir, settingsFile(brand, where === 'client' ? 'linux' : 'win32')), 'utf8'))[1];
    const record = join(client.data, brand.name, brand.name, 'locks', `files-${requestedApps(hostLog()).at(-1).id}-${uuid}`);
    mkdirSync(dirname(record), { recursive: true });
    writeFileSync(record, JSON.stringify([`send:${client.native(upload)}`, ...(offers ? ['list'] : [])]));
    // WSL hands on a name in WSLENV as an empty variable when it isn't set, which would count too
    const { WSLENV = '' } = process.env;
    Object.assign(process.env, { REMOTE_ULTRA_LAUNCHED: 'continued', WSLENV: `REMOTE_ULTRA_LAUNCHED:${WSLENV}` });
    const files = await tools({ ...rig, address: uuid }, 'H.264', 'software').open('files', 'Desktop');
    delete process.env.REMOTE_ULTRA_LAUNCHED;
    process.env.WSLENV = WSLENV;
    for (const [way, path] of [['client to host', arrivedUp], ...(offers ? [['host to client', arrivedDown]] : [])]) {
      const file = await until(`the file from ${way}`, 60, () => received(path)).catch((error) => { problems.push(error.message); });
      if (file && !content.equals(file)) problems.push(`the file from ${way} arrived changed`);
      console.log(`file, ${way}:`, file ? 'arrived' : hostLog().match(/File transfer failed.*/g), path);
    }
    await sleep(3000); // as above
    await close(files);
  } finally {
    for (const path of [upload, offer, arrivedUp, arrivedDown]) rmSync(path, { force: true });
  }

  const outage = await open('outage', 'Desktop');
  await sleep(5000);
  const before = streams();
  // What Linux sends goes to a computer that isn't there: a firewall would tell the client at once, which no network does
  asRoot(`iptables -I INPUT -i eth0 -j DROP
    ip neigh replace ${linux.windowsAddress} lladdr 02:00:00:00:00:01 dev eth0 nud permanent
    sleep ${OUTAGE_SECONDS}
    ip neigh del ${linux.windowsAddress} dev eth0
    iptables -D INPUT -i eth0 -j DROP`);
  await until('the stream comes back', 60, () => {
    if (gone(outage.launcher)) throw new Error('the client gave up');
    return streams() > before;
  });
  await sleep(5000);
  const fps = await framesPerSecond(5);
  console.log('after the outage:', { fps });
  if (!(fps >= 10)) problems.push(`the reopened stream has ${fps} frames per second`);
  await api('POST', 'apps/close', {});
  await until('the client ends', 40, () => gone(outage.launcher));

  if (where === 'host') {
    // Now this PC is the router of the host, from where the internet comes
    asRoot(`ip route add default via ${linux.windowsAddress}`);
    try {
      const logged = hostLog().length;
      const router = await open('router', 'Desktop');
      await sleep(5000);
      if (!hostReport(hostLog().slice(logged)).encrypted) problems.push('the video that goes through the router is not encrypted');
      await close(router);
    } finally {
      asRoot('ip route del default');
    }
  }
  return problems;
}

async function main() {
  const { values: opt } = parseArgs({ options: { wsl: { type: 'string' }, host: { type: 'string' }, client: { type: 'string' } } });
  if (!opt.wsl) throw new Error('expected --wsl host or --wsl client');
  await stream({
    ...opt,
    encoder: 'software',
    // Clipboard and files need the keyboard's permission; the clipboard of a Windows host is read by the tray's application
    hostSettings: { keyboard: 'enabled', system_tray: 'enabled' },
    clientEnv: { REMOTE_ULTRA_TEST_VISIBLE: '1' }, // the clipboard is shared only by a window with the keyboard
    // Thrown inside, so that a failure keeps the logs
    run: async (rig) => {
      const problems = await crossTest(rig, opt);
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
