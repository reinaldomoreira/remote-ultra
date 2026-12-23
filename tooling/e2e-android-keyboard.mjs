// The keyboard part of e2e-android.mjs (--keyboard): types on the emulated phone with a hardware keyboard, an on-screen one
// (moonlight-android/app/src/androidTest) and the bar of extra keys, and reads what a program on the host receives.
// `wev` prints that input; sway must take real input devices and have the Brazilian layout, for the ABNT2 keys.
import { spawn } from 'node:child_process';
import { setTimeout as sleep } from 'node:timers/promises';
import { until } from './e2e-stream.mjs';

// What wev printed: the names of the keys pressed, in order, and those that are still down.
export function received(log) {
  const down = new Set();
  const pressed = [];
  for (const [, code, state, name] of log.matchAll(/wl_keyboard\] key: .*key: (\d+); state: (\d)[^\n]*\n\s*sym: (\S+)/g)) {
    if (state === '1') {
      pressed.push(name);
      down.add(code);
    } else down.delete(code);
  }
  return { pressed: pressed.join(' '), down: down.size };
}

// The texts the host got as text, from its log.
export const texts = (log) => [...log.matchAll(/begin unicode packet--\s+text \[(.*)\]/g)].map(([, text]) => text);

// Whether the last thing the client itself sent for a key was its release.
export function releasedByClient(log, keyCode) {
  const actions = [...log.matchAll(/begin keyboard packet--\s+keyAction \[(\w+)\]\s+keyCode \[(\w+)\]/g)]
    .filter(([, , code]) => code.toLowerCase() === keyCode).map(([, action]) => action);
  return new Set(actions).size === 2 && actions.at(-1) !== actions[0];
}

// A USB keyboard for Android's `hid` command, which then presses each of `keys` ([modifiers, usage]) once.
export function usbKeyboard(keys) {
  const descriptor = '05010906a101050719e029e71500250175019508810295017508810195067508150026ff00050719002aff008100c0';
  const report = (modifiers, usage) => ({ id: 1, command: 'report', report: [modifiers, 0, usage, 0, 0, 0, 0, 0] });
  const delay = (duration) => ({ id: 1, command: 'delay', duration });
  return [
    { id: 1, command: 'register', name: 'Test ABNT2 keyboard', vid: 0x1234, pid: 0x5678, bus: 'usb', descriptor: [...Buffer.from(descriptor, 'hex')] },
    delay(4000),
    ...keys.flatMap(([modifiers, usage]) => [
      ...(modifiers ? [report(modifiers, 0), delay(100)] : []), report(modifiers, usage), delay(100), report(modifiers, 0), delay(100), report(0, 0), delay(100),
    ]),
    delay(1000),
  ].map((command) => JSON.stringify(command)).join('\n');
}

const quoted = (text) => `'${text.replaceAll("'", "'\\''")}'`; // for the phone's shell

export async function checkKeyboard({ shell, tap, find, hostLog, packageName }) {
  const input = `${packageName}.test/com.limelight.remote_ultra.TestKeyboard`;
  let log = '';
  const wev = spawn('stdbuf', ['-oL', 'wev'], { stdio: ['ignore', 'pipe', 'inherit'] });
  wev.on('error', (error) => { log = `wev: ${error.message}`; });
  wev.stdout.on('data', (part) => { log += part; });

  const problems = [];
  const check = (what, ok, details) => {
    console.log(`keyboard: ${ok ? 'ok' : 'WRONG'}: ${what}`, details ?? '');
    if (!ok) problems.push(what);
  };
  // What arrives because of an action; every key of it must be up again
  const expect = async (what, wanted, action) => {
    log = '';
    await action();
    await sleep(1500);
    const got = received(log);
    check(what, got.pressed === wanted && got.down === 0, got);
  };
  const type = (...steps) => shell(`am broadcast --include-stopped-packages -n ${input}\\$Commands --es do ${quoted(steps.join('|'))}`);
  const key = (name) => tap(`the key ${name}`, 20, ({ text }) => text === name);
  const show = async () => {
    type('show');
    await find('the bar', 20, ({ text }) => text === 'Ctrl');
  };

  try {
    await until('wev has the keyboard', 20, () => /wl_keyboard\] enter/.test(log));

    await expect('keys of Android\'s own', 'a Shift_L B 1 Return', () => {
      shell('input text aB1');
      shell('input keyevent ENTER');
    });
    // HID usages of "\ |", "/ ?" and the number pad's "." on ABNT2, then Ctrl+C
    await expect('hardware ABNT2 keyboard', 'backslash slash period Control_L c', () => {
      shell(`echo ${quoted(usbKeyboard([[0, 0x64], [0, 0x87], [0, 0x85], [1, 0x06]]))} | hid -`);
    });

    shell(`settings put secure show_ime_with_hard_keyboard 1; ime enable ${input}; ime set ${input}`);
    await sleep(3000);
    await show();
    const editor = /inputType=0x([1-9a-f]\w*) imeOptions=0x(\w+)/.exec(shell('dumpsys input_method'));
    check('the keyboard may not learn from the text', editor && (parseInt(editor[2], 16) & 0x1000000) !== 0, editor?.[0]);

    await expect('a composed word, then corrected', 't e h BackSpace BackSpace h e space', () => type('compose:t', 'compose:te', 'compose:teh', 'commit:the '));
    await expect('the cursor stays with the word', 'BackSpace BackSpace BackSpace BackSpace x', () => type('delete:3', 'backspace', 'commit:x'));
    let before = texts(hostLog()).length;
    type('commit:é', 'commit:ção', 'commit:😀');
    await sleep(3000);
    const got = texts(hostLog()).slice(before);
    check('accents and emoji', got.join(' ') === 'é çã 😀', got);
    await expect('an emoji is deleted at once', 'BackSpace', () => type('backspace'));
    await expect('Enter as text and as a key', 'a Return b Return', async () => {
      type('commit:a', 'commit:\\n');
      await sleep(1000); // Android starts the text anew after each, and drops what comes meanwhile
      type('commit:b', 'enter');
      await sleep(1000);
    });
    // After an Enter, which must not have left the wrong connection behind
    await expect('after a click the text before it is left alone', 'a b c BackSpace', async () => {
      type('commit:abc');
      shell('input tap 300 200');
      await sleep(1500);
      type('delete:3');
    });

    await expect('Ctrl for one key', 'Control_L c c', async () => {
      await key('Ctrl');
      type('commit:c');
      await sleep(1000);
      type('commit:c');
    });
    await expect('a locked Ctrl', 'Control_L a c', async () => {
      await key('Ctrl');
      await key('Ctrl');
      type('commit:a');
      await sleep(1000);
      type('commit:c');
      await sleep(1000);
      await key('Ctrl');
    });
    await expect('text, then a shortcut of the hardware keyboard', 'a b Control_L c', async () => {
      type('commit:ab');
      shell(`echo ${quoted(usbKeyboard([[1, 0x06]]))} | hid -`);
    });
    await expect('Esc and arrows', 'Escape Left Down', async () => {
      await key('Esc');
      await key('←');
      await key('↓');
    });
    await expect('a locked Shift, unlocked by the third tap', 'Shift_L A B c', async () => {
      await key('Shift');
      await key('Shift');
      type('commit:ab');
      await key('Shift');
      type('commit:c');
    });

    // TEMPORARY: the emulator's real keyboard
    shell('ime set com.android.inputmethod.latin/.LatinIME');
    await sleep(8000);
    console.log(shell('dumpsys window InputMethod | grep -i -E "mFrame|touchable|frame=" | head -5'));
    console.log(shell('ime list -s -a; dumpsys input_method | grep -E "mInputShown|mCurMethodId|mCurId"'));
    log = '';
    for (const [x, y] of [[576, 520], [320, 520], [704, 520]]) { shell(`input tap ${x} ${y}`); await sleep(500); }
    await sleep(1500);
    console.log('latin', received(log), texts(hostLog()).slice(-3));
    await sleep(4000);
    shell(`ime set ${input}`);
    await sleep(3000);
    await show();
    const lock = async () => {
      log = '';
      await key('Shift');
      await key('Shift');
      await until('Shift is down on the host', 10, () => received(log).down === 1);
    };
    const released = (what) => until(what, 10, () => received(log).down === 0).then(() => true, () => false);
    await lock();
    shell('cmd statusbar expand-notifications');
    check('a locked modifier is up when the focus is lost', await released('Shift comes up'));
    shell('cmd statusbar collapse');
    await sleep(2000);
    await show();
    await lock();
    shell('input keyevent BACK');
    check('a locked modifier is up when the bar closes', await released('Shift comes up'));
    await show();
    await lock();
    shell('input keyevent HOME');
    check('a locked modifier is up when the stream ends', await released('Shift comes up') && releasedByClient(hostLog(), 'a080'),
      [...hostLog().matchAll(/keyAction[^\n]*\n[^\n]*/g)].slice(-6).map(([line]) => line)); // TEMPORARY
    const logcat = shell('logcat -d');
    check('no typed text in the phone\'s log', !/ção|teh/.test(logcat));
  } finally {
    wev.kill();
  }
  if (problems.length) throw new Error(problems.join('; '));
}
