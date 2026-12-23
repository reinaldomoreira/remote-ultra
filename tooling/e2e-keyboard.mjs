// The client's keyboard through to a text field on the host, unattended, in real streams on one machine:
//   node tooling/e2e-keyboard.mjs --host <sunshine> --client <moonlight>
// Types into whatever has the focus and changes keyboard layouts: only on a machine nobody is using.
// Client and host must not get each other's keys, so the keys go to the client alone:
//   Linux: pressed on the client's own X server (run it under xvfb-run); the host types into a headless Sway with a seat for
//   real input devices, as .github/workflows/ci.yaml sets it up. Needs xdotool, setxkbmap, python3-gi and GTK 4.
//   Windows: posted to the client's window on its hidden desktop as the messages of a keyboard, so the client's hook for
//   system keys is not tested. macOS: posted to the client's process; the layout is the same for both sides there.
//   macOS needs `sudo ifconfig lo0 alias 127.0.0.2` first.
// Between a Mac and another system only what the client sends is checked: the host it streams from names another system
// than its own. That these same keys then copy or paste on that system is checked where the host runs on it.
import { execFileSync, spawn } from 'node:child_process';
import { readFileSync, readdirSync, writeFileSync } from 'node:fs';
import { createServer, request } from 'node:https';
import { join } from 'node:path';
import { createInterface } from 'node:readline';
import { setTimeout as sleep } from 'node:timers/promises';
import { fileURLToPath } from 'node:url';
import { parseArgs } from 'node:util';
import { LISTEN, options as networkOptions, startProxy } from './bad-network.mjs';
import { texts } from './e2e-android-keyboard.mjs';
import { savedPem } from './e2e-files.mjs';
import { count } from './e2e-sessions.mjs';
import { CLIENT, HOST, settingsFile, stream, until } from './e2e-stream.mjs';

const OS = process.platform === 'win32' ? 'windows' : process.platform === 'darwin' ? 'macos' : 'linux';
const brand = JSON.parse(readFileSync(new URL('../packaging/brand.json', import.meta.url), 'utf8'));
const tool = (name) => fileURLToPath(new URL(`keyboard/${name}`, import.meta.url));

// Keys by position: evdev code, Windows scan code (0x100: extended), macOS key code
const KEYS = {
  KeyA: [30, 0x1e, 0x00], KeyB: [48, 0x30, 0x0b], KeyC: [46, 0x2e, 0x08], KeyE: [18, 0x12, 0x0e], KeyI: [23, 0x17, 0x22],
  KeyL: [38, 0x26, 0x25], KeyQ: [16, 0x10, 0x0c], KeyU: [22, 0x16, 0x20], KeyV: [47, 0x2f, 0x09], KeyY: [21, 0x15, 0x10], KeyZ: [44, 0x2c, 0x06],
  Digit1: [2, 0x02, 0x12], Digit2: [3, 0x03, 0x13], Digit6: [7, 0x07, 0x16], Minus: [12, 0x0c, 0x1b], Equal: [13, 0x0d, 0x18],
  BracketLeft: [26, 0x1a, 0x21], Semicolon: [39, 0x27, 0x29], Quote: [40, 0x28, 0x27], Backslash: [43, 0x2b, 0x2a], Slash: [53, 0x35, 0x2c],
  IntlBackslash: [86, 0x56, 0x0a], IntlRo: [89, 0x73, 0x5e], NumpadComma: [121, 0x7e, 0x5f], NumpadDecimal: [83, 0x53, 0x41],
  Tab: [15, 0x0f, 0x30], End: [107, 0x14f, 0x77], ArrowRight: [106, 0x14d, 0x7c], NumLock: [69, 0x145, 0x47],
  ShiftLeft: [42, 0x2a, 0x38], ControlLeft: [29, 0x1d, 0x3b], ControlRight: [97, 0x11d, 0x3e], AltLeft: [56, 0x38, 0x3a],
  AltRight: [100, 0x138, 0x3d], MetaLeft: [125, 0x15b, 0x37],
};

// 'ShiftLeft+KeyA KeyB' as [key, down] in order
export const events = (steps) => steps.split(' ').flatMap((chord) => {
  const keys = chord.split('+');
  return [...keys.map((key) => [key, true]), ...keys.toReversed().map((key) => [key, false])];
});

// The keys a client sent, from the host's log: 'a2 v43/2' is Ctrl down, then C down with the modifiers it named
export const sentKeys = (log) => [...log.matchAll(
  /begin keyboard packet--\s+keyAction \[(\w+)\]\s+keyCode \[80(\w+)\]\s+modifiers \[(\w+)\]\s+flags \[(\w+)\]/g,
)].map(([, action, code, modifiers]) => ({ down: Number.parseInt(action, 16) === 3, code: code.toLowerCase(), modifiers: Number.parseInt(modifiers, 16) }));

const LAYOUTS = {
  linux: { br: 'br', de: 'de', us: 'us' },
  windows: { br: '00010416', de: '00000407', us: '00000409' },
  macos: { br: 'com.apple.keylayout.Brazilian-ABNT2', de: 'com.apple.keylayout.German', us: 'com.apple.keylayout.US' },
}[OS];

const TYPED = {
  br: [
    ['ç and Ç', 'Semicolon ShiftLeft+Semicolon', 'çÇ'],
    ['dead keys', 'Quote KeyA ShiftLeft+Quote KeyE BracketLeft KeyI ShiftLeft+BracketLeft KeyA ShiftLeft+Digit6 KeyU', 'ãêíàü'],
    ['/ and ? beside the right Shift', 'IntlRo ShiftLeft+IntlRo', '/?'],
    ['\\ and | beside the left Shift', 'IntlBackslash ShiftLeft+IntlBackslash', '\\|'],
    ['the dot of the numeric keypad', 'NumpadComma', '.'],
    ['the comma of the numeric keypad', 'NumLock NumpadDecimal NumLock', ','],
    ['AltGr', 'AltRight+Digit1 AltRight+KeyQ', '¹/'],
  ],
  de: [
    ['letters that moved', 'KeyY KeyZ', 'zy'],
    ['umlauts, ß and a dead key', 'BracketLeft Semicolon Quote Minus Equal KeyE', 'üöäßé'],
    ['AltGr', 'AltRight+KeyQ AltRight+KeyE', '@€'],
  ],
  us: [['letters and signs', 'KeyA ShiftLeft+KeyB Digit1 ShiftLeft+Digit2 Semicolon Quote Slash ShiftLeft+Slash Backslash', "aB1@;'/?\\"]],
};

function lines(child, onLine) {
  createInterface({ input: child.stdout }).on('line', onLine);
  child.on('error', (error) => { child.failure = error; });
  return child;
}

const powershell = (...args) => ['powershell', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', tool('keyboard.ps1'), ...args]];

function sway(...args) {
  const socket = readdirSync(process.env.XDG_RUNTIME_DIR).find((name) => /^sway-ipc\..*\.sock$/.test(name));
  execFileSync('swaymsg', ['-s', join(process.env.XDG_RUNTIME_DIR, socket), ...args]);
}

// A window on the host with a text field. `text()`: what it holds; `held()`: the keys that are down there
async function openField(layout) {
  let text = '';
  let held = '';
  let ready = false;
  if (OS === 'linux') sway('input', 'type:keyboard', 'xkb_layout', LAYOUTS[layout]);
  const [program, args] = {
    linux: () => ['python3', [tool('field.py')]],
    windows: () => powershell('field', LAYOUTS[layout]),
    macos: () => [join(process.env.RUNNER_TEMP ?? '/tmp', 'keyboard'), ['field', LAYOUTS[layout]]],
  }[OS]();
  const child = lines(spawn(program, args, { stdio: ['ignore', 'pipe', 'inherit'] }), (line) => {
    const said = JSON.parse(line);
    text = said.text ?? text;
    held = said.held ?? held;
    ready ||= said.ready;
    if (process.env.KEYBOARD_LOG) console.log('  field:', line);
  });
  await until('the text field has the focus', 30, () => {
    if (child.failure || child.exitCode !== null) throw new Error(`the text field stopped: ${child.failure ?? child.exitCode}`);
    return ready;
  });
  return { text: () => text, held: () => held, close: () => child.kill() };
}

// Presses keys in the client alone. `send` takes [key, down] pairs
async function openKeyboard(launcher) {
  const code = (key) => KEYS[key][{ linux: 0, windows: 1, macos: 2 }[OS]];
  if (OS === 'linux') {
    const windows = execFileSync('xwininfo', ['-root', '-tree'], { encoding: 'utf8' });
    const window = new RegExp(` (0x[0-9a-f]+) "[^"]* - ${brand.name}"`).exec(windows)?.[1];
    if (!window) throw new Error(`the stream has no window:\n${windows}`);
    execFileSync('xdotool', ['windowfocus', '--sync', window]);
    return {
      layout: async (name) => execFileSync('setxkbmap', ['-layout', LAYOUTS[name]]),
      send: async (list) => execFileSync('xdotool', list.flatMap(([key, down]) => [down ? 'keydown' : 'keyup', String(code(key) + 8), 'sleep', '0.03'])),
      // An X server without a window manager: the root window takes the focus
      leave: async () => execFileSync('xdotool', ['windowfocus', / Window id: (0x[0-9a-f]+)/.exec(windows)[1]]),
      close: () => {},
    };
  }
  let answers = 0;
  const [program, args] = OS === 'windows' ? powershell('press', String(launcher.pid)) : [join(process.env.RUNNER_TEMP ?? '/tmp', 'keyboard'), ['press', String(launcher.pid)]];
  const child = lines(spawn(program, args, { stdio: ['pipe', 'pipe', 'inherit'] }), (line) => {
    if (line === 'ok') answers++;
    else console.log('  keyboard:', line);
  });
  const ask = async (command) => {
    const before = answers;
    child.stdin.write(`${command}\n`);
    await until(`the keyboard does: ${command}`, 30, () => {
      if (child.failure || child.exitCode !== null) throw new Error(`the keyboard stopped: ${child.failure ?? child.exitCode}`);
      return answers > before;
    });
  };
  await ask('focus');
  return {
    layout: async (name) => { if (OS === 'windows') await ask(`layout ${LAYOUTS[name]}`); },
    send: (list) => ask(list.map(([key, down]) => `${code(key).toString(16)}${down ? '+' : '-'}`).join(' ')),
    leave: () => ask('leave'),
    close: () => child.stdin.end(),
  };
}

// Puts a proxy before the host that names another system than its own; the client then connects to LISTEN
async function pretend({ dir, address }, platform, identity) {
  const port = Number(address.split(':')[1]);
  const { tcp, ...rest } = networkOptions(['--port', String(port)]);
  const others = await startProxy({ ...rest, tcp: tcp.filter((one) => one !== port - 5) });
  const server = createServer({
    key: readFileSync(join(dir, 'key.pem')), cert: readFileSync(join(dir, 'cert.pem')), requestCert: true, rejectUnauthorized: false,
  }, (from, to) => {
    const passed = request({ host: '127.0.0.1', port: port - 5, method: from.method, path: from.url, headers: from.headers, rejectUnauthorized: false, ...identity }, (answer) => {
      if (!from.url.startsWith('/serverinfo')) {
        to.writeHead(answer.statusCode, answer.headers);
        answer.pipe(to);
        return;
      }
      let text = '';
      answer.on('data', (part) => { text += part; });
      answer.on('end', () => to.end(text.replace(/(<RemoteUltraPlatform>)\w+/, `$1${platform}`).replaceAll('127.0.0.1', LISTEN)));
    });
    passed.on('error', () => to.destroy());
    from.on('error', () => passed.destroy());
    from.pipe(passed);
  });
  await new Promise((done, fail) => { server.on('error', fail).listen(port - 5, LISTEN, done); });
  return {
    address: `${LISTEN}:${port}`,
    close() {
      others.close();
      server.close();
      server.closeAllConnections();
    },
  };
}

function rigTools(rig) {
  const { dir, api, startClient, hostLog, gone } = rig;
  const settings = join(dir, settingsFile(brand, process.platform));
  const paired = readFileSync(settings, 'utf8');
  return {
    identity: { cert: savedPem(paired, 'certificate'), key: savedPem(paired, 'key') },
    async open(name, { address = rig.address, characters = false } = {}) {
      // Host and client share one clipboard here, which they would send to each other
      const wanted = `[General]\nshareclipboard=false\nsendcharacters=${characters}`;
      writeFileSync(settings, paired.replace('[General]', wanted).replaceAll('127.0.0.1', address.split(':')[0]));
      const launcher = startClient(name, [
        'stream', '--resolution', '1280x720', '--fps', '30', '--display-mode', 'windowed', '--video-codec', 'H.264',
        '--video-decoder', 'software', '--audio-on-host', '--capture-system-keys', 'always', '--', address, 'Desktop',
      ]);
      await until(`the first frame of ${name}`, 60, () => {
        if (gone(launcher)) throw new Error(`${name} stopped before the first frame`);
        return readFileSync(join(dir, `${name}.out`), 'utf8').includes('Received first video packet');
      });
      await sleep(2000);
      return { launcher, keyboard: await openKeyboard(launcher) };
    },
    async close({ launcher, keyboard }) {
      keyboard.close();
      await api('POST', 'apps/close', {});
      await until('the client ends', 30, () => gone(launcher));
    },
    ended: (launcher) => until('the client ends', 30, () => gone(launcher)),
    sessionsEnded: () => count(hostLog(), 'CLIENT DISCONNECTED'),
  };
}

const problems = [];
function check(what, got, wanted) {
  const ok = got === wanted;
  console.log(`${ok ? 'ok   ' : 'WRONG'} ${what}: ${JSON.stringify(got)}${ok ? '' : `, not ${JSON.stringify(wanted)}`}`);
  if (!ok) problems.push(what);
}

const settled = async (value, wanted, seconds = 5) => {
  await until('', seconds, () => value() === wanted).catch(() => {});
  return value();
};

async function type(keyboard, field, what, steps, wanted) {
  const before = field.text();
  await keyboard.send(events(steps));
  check(what, (await settled(field.text, before + wanted)).slice(before.length), wanted);
}

// What the host's shortcuts are made with, by the client's keys when both run the same system
const COMMAND = OS === 'macos' ? 'MetaLeft' : 'ControlLeft';

async function edit(keyboard, field, name, command, undo) {
  const after = async (what, steps, wanted) => {
    await keyboard.send(events(steps));
    check(`${name}: ${what}`, await settled(field.text, wanted), wanted);
  };
  await after('typed', 'KeyA KeyB KeyC', 'abc');
  await after('copy and paste', `${command}+KeyA ${command}+KeyC ArrowRight ${command}+KeyV`, 'abcabc');
  await after('undo', `${command}+${undo}`, 'abc');
}

async function typingTest(rig) {
  const { open, close, ended } = rigTools(rig);
  const { hostLog } = rig;
  let session = await open('positions');
  let { keyboard } = session;

  for (const [host, client] of [['br', 'br'], ['de', 'us'], ['us', 'br']]) {
    await keyboard.layout(client);
    const field = await openField(host);
    for (const [what, steps, wanted] of TYPED[host]) await type(keyboard, field, `${client} client, ${host} host: ${what}`, steps, wanted);
    field.close();
  }

  let field = await openField('de');
  await edit(keyboard, field, 'shortcuts, de host', COMMAND, 'KeyY');
  field.close();

  field = await openField('us');
  await keyboard.send([['ControlLeft', true], ['ShiftLeft', true]]);
  await until('the host holds Ctrl and Shift', 5, () => field.held()).catch(() => {});
  console.log('held:', field.held());
  await keyboard.leave();
  check('nothing is held once the client loses the focus', await settled(field.held, ''), '');
  await keyboard.send([['ShiftLeft', false], ['ControlLeft', false]]);
  await close(session);

  session = await open('quit');
  ({ keyboard } = session);
  await keyboard.send([['ControlLeft', true], ['AltLeft', true], ['ShiftLeft', true], ['KeyQ', true]]);
  await ended(session.launcher);
  check('nothing is held after Ctrl+Alt+Shift+Q', await settled(field.held, ''), '');
  await keyboard.send([['KeyQ', false], ['ShiftLeft', false], ['AltLeft', false], ['ControlLeft', false]]).catch(() => {});
  keyboard.close();

  session = await open('killed');
  ({ keyboard } = session);
  await keyboard.send([['ControlLeft', true]]);
  await until('the host holds Ctrl', 5, () => field.held());
  session.launcher.kill('SIGKILL');
  check('nothing is held after the client was killed', await settled(field.held, '', 40), '');
  await keyboard.send([['ControlLeft', false]]).catch(() => {});
  keyboard.close();
  field.close();

  if (OS === 'linux') return; // its hosts type positions only
  session = await open('characters', { characters: true });
  ({ keyboard } = session);
  await keyboard.layout('br');
  field = await openField(OS === 'macos' ? 'br' : 'us');
  const before = texts(hostLog()).length;
  const written = TYPED.br.filter(([what]) => !what.includes('comma'));
  for (const [what, steps, wanted] of written) await type(keyboard, field, `characters of a br client, us host: ${what}`, steps, wanted);
  check('characters: sent as text', texts(hostLog()).slice(before).join(''), written.map(([, , wanted]) => wanted).join(''));
  field.close();
  await close(session);
}

// The same shortcuts between a Mac and another system, by what the client sends
async function otherSystemTest(rig) {
  const { hostLog } = rig;
  const { identity, open, close } = rigTools(rig);
  const other = OS === 'macos' ? 'windows' : 'macos';
  const proxy = await pretend(rig, other, identity);
  try {
    const session = await open('other-system', { address: proxy.address });
    const sent = async (what, steps, wanted) => {
      const before = hostLog().length;
      await session.keyboard.send(events(steps));
      const got = () => sentKeys(hostLog().slice(before)).map(({ down, code, modifiers }) => `${down ? '' : '-'}${code}/${modifiers & 15}`).join(' ');
      check(`${OS} client, ${other} host: ${what}`, await settled(got, wanted), wanted);
    };
    // Modifiers: 1 Shift, 2 Ctrl, 4 Alt, 8 Meta
    if (OS === 'macos') {
      await sent('Cmd+C is Ctrl+C', 'MetaLeft+KeyC', 'a3/2 43/2 -43/2 -a3/0');
      await sent('Ctrl+C stays', 'ControlLeft+KeyC', 'a2/2 43/2 -43/2 -a2/0');
    } else {
      await sent('Ctrl+C is Cmd+C', 'ControlLeft+KeyC', '5b/8 43/8 -43/8 -5b/0');
      await sent('the right Ctrl+C stays', 'ControlRight+KeyC', 'a3/2 43/2 -43/2 -a3/0');
      await sent('Win is Ctrl', 'MetaLeft+KeyC', 'a2/2 43/2 -43/2 -a2/0');
    }
    await sent('Alt+Tab', 'AltLeft+Tab', 'a4/4 09/4 -09/4 -a4/0');
    await close(session);
  } finally {
    proxy.close();
  }
}

async function main() {
  const { values } = parseArgs({ options: { host: { type: 'string', default: HOST }, client: { type: 'string', default: CLIENT } } });
  if (OS === 'macos') execFileSync('swiftc', ['-o', join(process.env.RUNNER_TEMP ?? '/tmp', 'keyboard'), tool('keyboard.swift')], { stdio: 'inherit' });
  const options = {
    ...values, encoder: 'software',
    // The host's screen may be a Wayland session; the client's window belongs on another one
    clientEnv: { WAYLAND_DISPLAY: undefined, XDG_SESSION_TYPE: undefined },
  };
  const tests = async (rig, test) => {
    const before = problems.length;
    await test(rig);
    if (problems.length > before) throw new Error(problems.slice(before).join('; ')); // inside, so that a failure keeps the logs
  };
  const failures = [];
  const attempt = (what) => what.catch((error) => failures.push(error.message));
  await attempt(stream({ ...options, hostSettings: { keyboard: 'enabled' }, run: (rig) => tests(rig, typingTest) }));
  // The host only logs these keys: it runs on another system than the one they are for
  await attempt(stream({ ...options, run: (rig) => tests(rig, otherSystemTest) }));
  if (failures.length) throw new Error(failures.join('; '));
  console.log('PASS');
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  main().catch((error) => {
    console.error(`FAIL: ${error.message}`);
    process.exitCode = 1;
  });
}
