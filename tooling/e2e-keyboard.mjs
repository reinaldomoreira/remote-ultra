// The client's keyboard through to a text field on the host, unattended, in real streams on one machine:
//   node tooling/e2e-keyboard.mjs --host <sunshine> --client <moonlight>
// Types into whatever has the focus and changes keyboard layouts: only on a machine nobody is using.
// First the host types. It and the client must not get each other's keys:
//   Linux: the client's keys are pressed on its own X server (run this under xvfb-run); the host types into a text field in a
//   headless Sway with a seat for real input devices, as .github/workflows/ci.yaml sets it up. Needs xdotool, setxkbmap,
//   xwininfo, python3-gi and GTK 4.
//   Windows: posted to the client's window on its hidden desktop, as the messages of a keyboard; the host types into a text field.
//   macOS: pressed with the client in front; what the host posts is taken before any app gets it, and read with the host's
//   layout. No app acts on it. Needs `sudo ifconfig lo0 alias 127.0.0.2`.
// Then the host only logs, and the keys are pressed as a keyboard does, with the client in front: system keys, the loss of the
// focus, the mode *Characters*, and the shortcuts between a Mac and another system. For these the host names another system than
// its own; what the same keys do on that system is checked by the first part, when it runs there.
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
import { CLIENT, HOST, look, settingsFile, stream, until } from './e2e-stream.mjs';

const OS = process.platform === 'win32' ? 'windows' : process.platform === 'darwin' ? 'macos' : 'linux';
const brand = JSON.parse(readFileSync(new URL('../packaging/brand.json', import.meta.url), 'utf8'));
const SWIFT = join(process.env.RUNNER_TEMP ?? '/tmp', 'keyboard'); // keyboard.swift, compiled
const tool = (name) => fileURLToPath(new URL(`keyboard/${name}`, import.meta.url));
export const buildSwift = () => execFileSync('swiftc', ['-o', SWIFT, tool('keyboard.swift')], { stdio: 'inherit' });

// Keys by position: evdev code, Windows scan code (0x100: extended), macOS key code
const KEYS = {
  KeyA: [30, 0x1e, 0x00], KeyB: [48, 0x30, 0x0b], KeyC: [46, 0x2e, 0x08], KeyE: [18, 0x12, 0x0e], KeyI: [23, 0x17, 0x22],
  KeyL: [38, 0x26, 0x25], KeyO: [24, 0x18, 0x1f], KeyQ: [16, 0x10, 0x0c], KeyU: [22, 0x16, 0x20],
  KeyV: [47, 0x2f, 0x09], KeyW: [17, 0x11, 0x0d], KeyX: [45, 0x2d, 0x07], KeyY: [21, 0x15, 0x10], KeyZ: [44, 0x2c, 0x06],
  Digit1: [2, 0x02, 0x12], Digit2: [3, 0x03, 0x13], Digit6: [7, 0x07, 0x16], Minus: [12, 0x0c, 0x1b], Equal: [13, 0x0d, 0x18],
  BracketLeft: [26, 0x1a, 0x21], Semicolon: [39, 0x27, 0x29], Quote: [40, 0x28, 0x27], Backslash: [43, 0x2b, 0x2a], Slash: [53, 0x35, 0x2c],
  IntlBackslash: [86, 0x56, 0x0a], IntlRo: [89, 0x73, 0x5e], NumpadComma: [121, 0x7e, 0x5f], NumpadDecimal: [83, 0x53, 0x41],
  Tab: [15, 0x0f, 0x30], Enter: [28, 0x1c, 0x24], ArrowUp: [103, 0x148, 0x7e], ArrowDown: [108, 0x150, 0x7d], ArrowRight: [106, 0x14d, 0x7c], NumLock: [69, 0x145, 0x47],
  ShiftLeft: [42, 0x2a, 0x38], ControlLeft: [29, 0x1d, 0x3b], ControlRight: [97, 0x11d, 0x3e], AltLeft: [56, 0x38, 0x3a],
  AltRight: [100, 0x138, 0x3d], MetaLeft: [125, 0x15b, 0x37],
};

// 'ShiftLeft+KeyA KeyB' as [key, down] in order
export const events = (steps) => steps.split(' ').flatMap((chord) => {
  const keys = chord.split('+');
  return [...keys.map((key) => [key, true]), ...keys.toReversed().map((key) => [key, false])];
});

// The keys a client sent, from the host's log, with the modifiers it named: '43/2 -43/2' is C down and up while Ctrl is
// down. Modifiers: 1 Shift, 2 Ctrl, 4 Alt, 8 Meta
export const sentKeys = (log) => [...log.matchAll(
  /begin keyboard packet--\s+keyAction \[(\w+)\]\s+keyCode \[80(\w+)\]\s+modifiers \[(\w+)\]\s+flags \[(\w+)\]/g,
)].map(([, action, code, modifiers]) => `${Number.parseInt(action, 16) === 3 ? '' : '-'}${code.toLowerCase()}/${Number.parseInt(modifiers, 16) & 15}`).join(' ');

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
    ['the comma of the numeric keypad', OS === 'macos' ? 'NumpadDecimal' : 'NumLock NumpadDecimal NumLock', ','],
    ['AltGr', 'AltRight+Digit1 AltRight+KeyQ', '¹/'],
  ],
  de: [
    ['letters that moved', 'KeyY KeyZ', 'zy'],
    ['umlauts, ß and a dead key', 'BracketLeft Semicolon Quote Minus Equal KeyE', 'üöäßé'],
    ['AltGr', `AltRight+Key${OS === 'macos' ? 'L' : 'Q'} AltRight+KeyE`, '@€'],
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

// Where the host types. `text()`: what it has typed there; `held()`: the keys that are down there; `mouse()`: the events of
// its mouse, only on macOS: [{ mouse: 'move', 'down' or 'up', x, y }]
export async function openField(layout, hostPid) {
  const mouse = [];
  let text = '';
  let held = '';
  let ready = false;
  if (OS === 'linux') sway('input', 'type:keyboard', 'xkb_layout', LAYOUTS[layout]);
  const [program, args] = {
    linux: () => ['python3', [tool('field.py')]],
    windows: () => powershell('field', LAYOUTS[layout]),
    macos: () => [SWIFT, ['field', LAYOUTS[layout], String(hostPid)]],
  }[OS]();
  const child = lines(spawn(program, args, { stdio: ['ignore', 'pipe', 'inherit'] }), (line) => {
    const said = JSON.parse(line);
    text = said.text ?? text;
    held = said.held ?? held;
    if (said.mouse) mouse.push(said);
    ready ||= said.ready;
    if (process.env.KEYBOARD_LOG) console.log('  field:', line);
  });
  await until('the text field has the focus', 30, () => {
    if (child.failure || child.exitCode !== null) throw new Error(`the text field stopped: ${child.failure ?? child.exitCode}`);
    return ready;
  });
  return { text: () => text, held: () => held, mouse: () => mouse, close: () => child.kill() };
}

// Presses keys in the client. `posted`: on Windows, to its window on the hidden desktop. `send` takes [key, down] pairs
export async function openKeyboard(pid, posted) {
  const code = (key) => KEYS[key][{ linux: 0, windows: 1, macos: 2 }[OS]];
  if (OS === 'linux') {
    const windows = look('xwininfo', '-root', '-tree').toString();
    const window = new RegExp(` (0x[0-9a-f]+) "[^"]* - ${brand.name}"`).exec(windows)?.[1];
    if (!window) throw new Error(`the stream has no window:\n${windows}`);
    // The click makes the client capture the system's keys
    execFileSync('xdotool', ['windowfocus', '--sync', window, 'mousemove', '--window', window, '200', '200', 'click', '1']);
    return {
      layout: async (name) => execFileSync('setxkbmap', ['-layout', LAYOUTS[name]]),
      send: async (list) => execFileSync('xdotool', list.flatMap(([key, down]) => [down ? 'keydown' : 'keyup', String(code(key) + 8), 'sleep', '0.03'])),
      // An X server without a window manager: the root window takes the focus
      leave: async () => execFileSync('xdotool', ['windowfocus', / Window id: (0x[0-9a-f]+)/.exec(windows)[1]]),
      close: () => {},
    };
  }
  let answers = 0;
  const args = [posted ? 'post' : 'press', String(pid)];
  const child = lines(spawn(...(OS === 'windows' ? powershell(...args) : [SWIFT, args]), { stdio: ['pipe', 'pipe', 'inherit'] }), (line) => {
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
  if (!posted) await ask('front');
  return {
    layout: (name) => ask(`layout ${LAYOUTS[name]}`),
    send: (list) => ask(list.map(([key, down]) => `${code(key).toString(16)}${down ? '+' : '-'}`).join(' ')),
    front: () => ask('front'),
    click: (x, y) => ask(`click ${x} ${y}`), // macOS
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

const problems = [];
function check(what, got, wanted, sent = '') {
  const ok = got === wanted;
  console.log(`${ok ? 'ok   ' : 'WRONG'} ${what}: ${JSON.stringify(got)}${ok ? '' : `, not ${JSON.stringify(wanted)}${sent && `; the client sent ${sent}`}`}`);
  if (!ok) problems.push(what);
}

const settled = async (value, wanted, seconds = 5) => {
  await until('', seconds, () => value() === wanted).catch(() => {});
  await sleep(100); // for what must not follow
  return value();
};

function clients({ dir, api, startClient, hostLog, gone, address: hostAddress }, posted) {
  const settings = join(dir, settingsFile(brand, process.platform));
  const paired = readFileSync(settings, 'utf8');
  const frames = () => readdirSync(dir).filter((file) => /\.(log|out)$/.test(file) && !/^(host|pair|sunshine)/.test(file))
    .reduce((sum, file) => sum + count(readFileSync(join(dir, file), 'utf8'), 'Received first video packet'), 0);
  return {
    identity: { cert: savedPem(paired, 'certificate'), key: savedPem(paired, 'key') },
    async open(name, { address = hostAddress, characters = false } = {}) {
      // Host and client share one clipboard here, which they would send to each other
      const wanted = `[General]\nshareclipboard=false\nsendcharacters=${characters}`;
      writeFileSync(settings, paired.replace('[General]', wanted).replaceAll('127.0.0.1', address.split(':')[0]));
      const before = frames();
      const launcher = startClient(name, [
        'stream', '--resolution', '1280x720', '--fps', '30', '--display-mode', 'windowed', '--video-codec', 'H.264',
        '--video-decoder', 'software', '--audio-on-host', '--capture-system-keys', 'always', '--', address, 'Desktop',
      ]);
      await until(`the first frame of ${name}`, 60, () => {
        if (gone(launcher)) throw new Error(`${name} stopped before the first frame`);
        return frames() > before;
      });
      await sleep(2000);
      const keyboard = await openKeyboard(launcher.pid, posted);
      return {
        ...keyboard,
        // Checks what the keys lead to: `value` by what the host has, or by default what the client sent
        async expect(what, steps, wanted, value) {
          const start = hostLog().length;
          const sent = () => sentKeys(hostLog().slice(start));
          await keyboard.send(events(steps));
          check(what, await settled(value ?? sent, wanted), wanted, value && sent());
        },
        kill: () => launcher.kill('SIGKILL'),
        ended: () => until(`${name} ends`, 30, () => gone(launcher)),
        async close() {
          keyboard.close();
          await api('POST', 'apps/close', {});
          await sleep(2000);
          launcher.kill();
          await until(`${name} ends`, 30, () => gone(launcher));
        },
      };
    },
  };
}

async function typeAll(client, field, name, cases) {
  for (const [what, steps, wanted] of cases) {
    const before = field.text();
    await client.expect(`${name}: ${what}`, steps, wanted, () => field.text().slice(before.length));
  }
}

async function typingTest(rig) {
  const { open } = clients(rig, OS === 'windows');
  const fieldOf = (layout) => openField(layout, rig.hostPid);
  let client = await open('positions');
  let field;
  // On the host the keys have the characters of its own layout, whatever the client's is. Not the same on Windows: all
  // programs there share one dead key per layout, so here each would be pressed twice
  for (const [host, own] of [['br', OS === 'windows' ? 'us' : 'br'], ['de', 'us'], ['us', 'br']]) {
    await client.layout(own);
    field = await fieldOf(host);
    await typeAll(client, field, `${own} client, ${host} host`, TYPED[host]);
    field.close();
  }

  field = await fieldOf('de');
  await client.expect('typed', 'KeyA KeyB KeyC', 'abc', field.text);
  if (OS === 'macos') {
    await client.expect('copy, paste, cut, undo by the place of Z on the host, switch of apps', 'MetaLeft+KeyC MetaLeft+KeyV MetaLeft+KeyX MetaLeft+KeyY MetaLeft+Tab',
      'abc<cmd c><cmd v><cmd x><cmd z><cmd \t>', field.text);
  } else {
    // The right Ctrl is what a Mac's Cmd arrives as
    await client.expect('copy and paste', 'ControlRight+KeyA ControlRight+KeyC ArrowRight ControlRight+KeyV', 'abcabc', field.text);
    await client.expect('cut', 'ControlLeft+KeyA ControlLeft+KeyX', '', field.text);
    await client.expect('undo, by the place of Z on the host', 'ControlLeft+KeyY', 'abcabc', field.text);
    const other = await fieldOf('de');
    await client.send(events('AltLeft+Tab'));
    await sleep(1000);
    await client.expect('Alt+Tab goes to the other window', 'KeyA', 'a', field.text); // where the undo left all selected
    other.close();
  }
  await client.close();

  client = await open('quit');
  const quit = events('ControlLeft+AltLeft+ShiftLeft+KeyQ');
  await client.send(quit.slice(0, 3));
  await until('the host holds the modifiers', 5, () => field.held());
  await client.send(quit.slice(3, 4));
  await client.ended();
  check('nothing is held after Ctrl+Alt+Shift+Q', await settled(field.held, ''), '');
  await client.send(quit.slice(4)).catch(() => {});
  await client.close();

  client = await open('killed');
  await client.send([['ControlLeft', true]]);
  await until('the host holds Ctrl', 5, () => field.held());
  client.kill();
  check('nothing is held after the client was killed', await settled(field.held, '', 40), '');
  await client.send([['ControlLeft', false]]).catch(() => {});
  await client.close();
  field.close();

  if (OS === 'linux') return; // its hosts type text in a way that many apps ignore
  // The client sends the clipboard as it sends what is typed in the mode *Characters*, which needs the focus
  const text = 'ção – ñ €';
  if (OS === 'macos') execFileSync('pbcopy', { input: text, env: { ...process.env, LC_ALL: 'en_US.UTF-8' } });
  else execFileSync('powershell', ['-NoProfile', '-Command', `Set-Clipboard ([Text.Encoding]::UTF8.GetString([Convert]::FromBase64String('${Buffer.from(text).toString('base64')}')))`]);
  client = await open('text');
  field = await fieldOf('us');
  await client.expect('text that no key of the host has', 'ControlLeft+AltLeft+ShiftLeft+KeyV', text, field.text);
  field.close();
  await client.close();
}

async function pressingTest(rig) {
  const { identity, open } = clients(rig, false);
  const other = OS === 'macos' ? 'windows' : 'macos';
  const proxy = await pretend(rig, other, identity);
  try {
    let client = await open('other-system', { address: proxy.address });
    const name = (what) => `${OS} client, ${other} host: ${what}`;
    const chord = (modifier, key, bit) => `${modifier}/${bit} ${key}/${bit} -${key}/${bit} -${modifier}/0`;
    // The host already holds the modifier that the other keys need
    const tab = (usual, usualBit, modifier, bit) => `${usual}/${usualBit} -${usual}/0 ${chord(modifier, '09', bit)}`;
    if (OS === 'macos') {
      for (const [key, code] of [['C', '43'], ['V', '56'], ['Z', '5a'], ['W', '57'], ['Q', '51']]) {
        await client.expect(name(`Cmd+${key} is Ctrl+${key}`), `MetaLeft+Key${key}`, chord('a3', code, 2));
      }
      await client.expect(name('Cmd+Tab is Alt+Tab'), 'MetaLeft+Tab', tab('a3', 2, 'a4', 4));
      await client.expect(name('Ctrl+Tab stays'), 'ControlLeft+Tab', chord('a2', '09', 2));
      await client.expect(name('Option+Tab is Alt+Tab'), 'AltLeft+Tab', chord('a4', '09', 4));
      await client.expect(name('Ctrl+C stays'), 'ControlLeft+KeyC', chord('a2', '43', 2));
    } else {
      for (const [key, code] of [['C', '43'], ['V', '56'], ['Z', '5a']]) {
        await client.expect(name(`Ctrl+${key} is Cmd+${key}`), `ControlLeft+Key${key}`, chord('5b', code, 8));
      }
      await client.expect(name('Alt+Tab is Cmd+Tab'), 'AltLeft+Tab', tab('a4', 4, '5b', 8));
      await client.expect(name('Ctrl+Tab stays'), 'ControlLeft+Tab', tab('5b', 8, 'a2', 2));
      await client.expect(name('the right Ctrl+C stays'), 'ControlRight+KeyC', chord('a3', '43', 2));
      await client.expect(name('Win is Ctrl'), 'MetaLeft+KeyC', chord('a2', '43', 2));
      await client.layout('br');
      await client.expect('AltGr is the right Alt alone', 'AltRight+KeyQ', chord('a5', '51', OS === 'linux' ? 0 : 4)); // the host holds Alt either way
      await client.layout('us');
    }

    const start = rig.hostLog().length;
    await client.send([['ShiftLeft', true]]);
    await client.leave();
    const sent = () => sentKeys(rig.hostLog().slice(start));
    check('a held Shift is released once the client loses the focus', await settled(sent, 'a0/1 -a0/0'), 'a0/1 -a0/0');
    await client.send([['ShiftLeft', false]]);
    await client.close();

    client = await open('characters', { address: proxy.address, characters: true });
    await client.layout('br');
    for (const [what, steps, wanted] of TYPED.br.filter(([, keys]) => !keys.includes('NumLock'))) {
      const start = rig.hostLog().length;
      // With the keys that went beside the text, which would type it twice
      await client.expect(name(`as characters, ${what}`), steps, wanted, () => {
        const log = rig.hostLog().slice(start);
        return texts(log).join('') + sentKeys(log).split(' ').filter((key) => !/^-?a0\//.test(key)).join(' ');
      });
    }
    await client.layout('de');
    await client.expect(name('as characters, the shortcut of the printed Z'), OS === 'macos' ? 'MetaLeft+KeyY' : 'ControlLeft+KeyY', OS === 'macos' ? chord('a3', '5a', 2) : chord('5b', '5a', 8));
    await client.close();
  } finally {
    proxy.close();
  }
}

async function main() {
  const { values } = parseArgs({ options: { host: { type: 'string', default: HOST }, client: { type: 'string', default: CLIENT } } });
  if (OS === 'macos') buildSwift();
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
  await attempt(stream({ ...options, showClient: true, run: (rig) => tests(rig, pressingTest) }));
  if (failures.length) throw new Error(failures.join('; '));
  console.log('PASS');
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  main().catch((error) => {
    console.error(`FAIL: ${error.message}`);
    process.exitCode = 1;
  });
}
