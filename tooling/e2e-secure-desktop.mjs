// Is the host of use where Windows lets no program of a user look or type: the sign-in screen, a UAC prompt, the lock screen?
//   node tooling/e2e-secure-desktop.mjs --host <installed sunshine.exe> --client <Moonlight.exe> [--pictures <folder>]
// The host runs as its service. The client signs in, says yes to a UAC prompt and unlocks Windows with the keys that it
// sends, and what it shows must be each of these screens and then the desktop again. It opens Windows' security screen with
// Send Ctrl+Alt+Del from the stream menu, and unlocks a Windows that asks for these keys. Then: locking at the end of a virtual
// monitor's stream (needs the virtual display driver), a stream that comes back by itself after signing out and stays closed
// when the service ends it, and a start of the service while nobody is signed in.
// It adds an administrator and changes how Windows signs in: only for a throwaway Windows Server, started from its console.
// That session loses the console and goes on without a screen, with the client in it. Not covered: a restart of Windows.
import { spawnSync } from 'node:child_process';
import { randomInt } from 'node:crypto';
import { copyFileSync, mkdirSync, readFileSync, readdirSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { setTimeout as sleep } from 'node:timers/promises';
import { fileURLToPath } from 'node:url';
import { parseArgs } from 'node:util';
import { hostReport, serviceCommand, stream, until } from './e2e-stream.mjs';

const USER = 'e2e';
const SERVICE = JSON.parse(readFileSync(new URL('../packaging/brand.json', import.meta.url), 'utf8')).windowsService;
// Parts of the pixels: two of these screens differ by half or more, a clock, a cursor or the encoder changes about 1%
const OTHER_SCREEN = 0.25;
const SAME_SCREEN = 0.05;
const STILL = 0.01;
const FOCUS = 0.001; // the frame around the chosen button is 0.0024, and nothing else moves in a UAC prompt

// The brightness of each pixel of an uncompressed BMP, from 0 to 255
export function pixels(bmp) {
  const [start, width, height, bytes] = [bmp.readUInt32LE(10), bmp.readInt32LE(18), bmp.readInt32LE(22), bmp.readUInt16LE(28) / 8];
  const stride = Math.ceil(width * bytes / 4) * 4;
  return Uint8Array.from({ length: width * height }, (_, i) => {
    const at = start + Math.floor(i / width) * stride + (i % width) * bytes;
    return (bmp[at] + bmp[at + 1] + bmp[at + 2]) / 3;
  });
}

// The part of the pixels that differ, from 0 to 1
export function difference(a, b) {
  if (a.length !== b.length) throw new Error('pictures of different sizes');
  return a.reduce((sum, value, i) => sum + (Math.abs(value - b[i]) > 16), 0) / a.length;
}

export const isBlack = (picture) => difference(picture, new Uint8Array(picture.length)) < 0.002; // the security screen is white text on black, 0.8 %

function powershell(script, ...args) {
  const file = fileURLToPath(new URL(script, import.meta.url));
  const done = spawnSync('powershell', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', file, ...args.map(String)], {
    encoding: 'utf8', timeout: 60_000,
    env: { ...process.env, PSModulePath: undefined }, // that of PowerShell 7, when it started this, has modules that don't load here
  });
  if (done.status !== 0) throw new Error(`${script} ${args[0]}: ${done.error ?? done.stderr}`);
  return done.stdout;
}
const windows = (...args) => powershell('secure-desktop.ps1', ...args);
const state = () => JSON.parse(windows('state'));

async function secureDesktops({ dir, address, api, hostLog, startClient, gone }, pictures) {
  const password = `k7-${randomInt(1e9, 1e10)}`; // without Shift, and with the three kinds of characters that a server wants
  const elevated = join(process.env.ProgramData, 'e2e-elevated.txt');
  let client;
  let shown = 0;
  const type = (...keys) => powershell('hidden-stream.ps1', client.pid, 'type', ...keys);
  const look = (name) => {
    const file = resolve(pictures, `${++shown}-${name}.bmp`);
    powershell('hidden-stream.ps1', client.pid, 'picture', file);
    return pixels(readFileSync(file));
  };
  // What the client shows once it holds still, isn't black, as between two screens, and passes `test`
  const settled = async (name, test = () => true) => {
    let last;
    return until(`the client shows ${name}`, 45, () => {
      const before = last;
      last = look(name);
      return before && !isBlack(last) && difference(before, last) < STILL && test(last) && last;
    });
  };
  const other = (name, before) => settled(name, (picture) => difference(before, picture) > OTHER_SCREEN);
  const same = (name, before) => settled(name, (picture) => difference(before, picture) < SAME_SCREEN);
  const connect = async (name, app = 'Desktop') => {
    client = startClient(name, [
      'stream', address, app, '--resolution', '1024x768', '--fps', '30', '--display-mode', 'windowed',
      '--video-codec', 'H.264', '--video-decoder', 'software', '--audio-on-host', '--no-vsync', '--no-frame-pacing',
    ]);
    await until(`the first frame of ${name}`, 60, () => {
      if (gone(client)) throw new Error('the client stopped before the first frame');
      return readFileSync(join(dir, `${name}.out`), 'utf8').includes('Received first video packet');
    });
    return settled(name);
  };
  const disconnect = async () => {
    powershell('close-hidden.ps1', client.pid);
    await until('the client ends', 30, () => gone(client));
  };
  const allow = async (access) => {
    const [{ uuid }] = (await api('GET', 'clients/list')).named_certs;
    await api('POST', 'clients/update', { uuid, access });
  };
  // The host must capture what the keys change while the secure desktop is up
  const capturing = async (name, run) => {
    const before = hostReport(hostLog());
    await run();
    const after = hostReport(hostLog());
    const captured = after.captured - before.captured;
    console.log(`${name}:`, { captured, sent: after.sent - before.sent });
    if (!(captured > 0)) throw new Error(`${name}: the host captured nothing`);
  };
  // The host has moved to the session at the console, a new one with nobody in it
  const signInScreen = (session) => until('the host serves the sign-in screen', 90, async () => {
    const now = state();
    return now.session !== session && !now.user && now.host.includes(now.session)
      && api('GET', 'clients/list').then(() => now, () => null);
  });

  windows('prepare', USER, password, elevated);
  const { session: own } = state();
  windows('leave');
  const { session } = await signInScreen(own);
  const signIn = await connect('sign-in');
  await capturing('sign-in screen', async () => {
    type('{esc}');
    await other('sign-in-form', signIn);
  });
  type(USER, '{tab}', password, '{enter}');
  await until('the user signs in', 90, () => {
    const { user, programs } = state();
    return user === USER && programs.includes('explorer') && !programs.includes('LogonUI');
  });
  let desktop = await other('desktop', signIn);
  await until('the desktop is complete', 90, async () => {
    await sleep(5000);
    const before = desktop;
    desktop = look('desktop');
    return difference(before, desktop) < STILL;
  });

  windows('elevate');
  await until('the UAC prompt', 30, () => state().programs.includes('consent'));
  const prompt = await other('uac', desktop);
  await capturing('UAC prompt', async () => {
    type('{left}');
    await settled('uac-yes', (picture) => difference(prompt, picture) > FOCUS && difference(prompt, picture) < SAME_SCREEN);
  });
  type('{enter}');
  await until('the program runs with the rights of an administrator', 30, () => {
    try {
      return readFileSync(elevated, 'latin1').includes('S-1-16-12288');
    } catch (error) {
      if (!['ENOENT', 'EBUSY'].includes(error.code)) throw error;
      return false;
    }
  });
  await same('after-uac', desktop);

  windows('lock');
  await until('Windows locks', 30, () => state().locked);
  const locked = await other('locked', desktop);
  await capturing('lock screen', async () => {
    await allow('view');
    type('{esc}');
    await sleep(3000);
    if (difference(locked, look('locked-view-only')) > SAME_SCREEN) throw new Error('a client that may only watch reached the lock screen');
    await allow('full');
    type('{esc}');
    await other('locked-form', locked);
  });
  type(password, '{enter}');
  await until('Windows unlocks', 30, () => !state().locked);
  await same('unlocked', desktop);

  const ctrlAltDel = () => type('{menu}', '{up}', '{up}', '{enter}'); // it comes just before Quit, the last one
  ctrlAltDel();
  await until('Windows shows its security screen', 30, () => state().programs.includes('LogonUI'));
  await other('security-screen', desktop);
  type('{esc}');
  await until('the security screen closes', 30, () => !state().programs.includes('LogonUI'));
  await same('after-security-screen', desktop);

  windows('ask');
  windows('lock');
  await until('Windows locks and asks for Ctrl+Alt+Del', 30, () => state().locked);
  const asking = await other('locked-asking', desktop);
  ctrlAltDel();
  await other('locked-asking-form', asking);
  type(password, '{enter}');
  await until('Windows unlocks after Ctrl+Alt+Del', 30, () => !state().locked);
  await same('unlocked-after-asking', desktop);
  windows('dontask');
  console.log('Ctrl+Alt+Del: ok');
  if (state().session !== session) throw new Error('the console has another session'); // so all of this was one stream

  await disconnect();
  await sleep(5000);
  if (state().locked) throw new Error('the stream of a physical monitor locked the host');
  await connect('virtual', 'Virtual monitor');
  await disconnect();
  await until('the host locks after the stream of a virtual monitor', 30, () => state().locked);
  console.log('lock_on_disconnect: ok');

  await connect('locked-by-host');
  await same('locked-by-host', locked);
  windows('signout');
  const signedOut = await signInScreen(session);
  await until('the stream comes back by itself after the sign-out', 120, () => {
    if (gone(client)) throw new Error('the client gave up after the sign-out');
    return hostLog().includes('New streaming session started'); // the host that started since then has its own log
  });
  const back = await same('back-after-sign-out', signIn);
  await capturing('sign-in screen after the sign-out', async () => {
    type('{esc}');
    await other('back-after-sign-out-form', back);
  });
  serviceCommand('Restart-Service', SERVICE);
  await until('the client stays closed after the host ended the stream', 30, () => gone(client));
  await until('the host answers after its start', 90, () => api('GET', 'clients/list').catch(() => null));
  if (state().session !== signedOut.session || state().user) throw new Error('somebody is signed in');
  await connect('signed-out');
  const again = await same('signed-out', signIn);
  await capturing('sign-in screen after a start of the service', async () => {
    type('{esc}');
    await other('signed-out-form', again);
  });
}

async function main() {
  const { values: opt } = parseArgs({
    options: { host: { type: 'string' }, client: { type: 'string' }, pictures: { type: 'string', default: 'pictures' } },
  });
  mkdirSync(opt.pictures, { recursive: true });
  await stream({
    host: opt.host, client: opt.client, encoder: 'software', service: SERVICE,
    clientEnv: { SDL_RENDER_DRIVER: 'software' }, // for hidden-stream.ps1
    hostSettings: { keyboard: 'enabled', ctrl_alt_del: 'enabled', lock_on_disconnect: 'enabled', dd_config_revert_delay: 1000 },
    run: async (rig) => {
      try {
        await secureDesktops(rig, opt.pictures);
      } finally {
        for (const file of readdirSync(rig.dir)) if (/^(sunshine.*\.log|.*\.out)$/.test(file)) copyFileSync(join(rig.dir, file), join(opt.pictures, file));
      }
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
