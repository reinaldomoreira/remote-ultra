// The clipboard part of e2e-android.mjs: copies on both sides while the stream runs and reads the other one. Needs the
// Wayland session of the host, wl-clipboard, and the peer app (moonlight-android/app/src/androidTest) on the phone.
import { execFileSync, spawnSync } from 'node:child_process';
import { setTimeout as sleep } from 'node:timers/promises';
import { crc32, deflateSync } from 'node:zlib';
import { until } from './e2e-stream.mjs';

const PEER = 'com.limelight.remote_ultra.ClipboardPeer';

// A PNG of one color.
export function png(width, height, rgb) {
  const chunk = (type, data) => {
    const body = Buffer.concat([Buffer.from(type), data]);
    const [length, crc] = [Buffer.alloc(4), Buffer.alloc(4)];
    length.writeUInt32BE(data.length);
    crc.writeUInt32BE(crc32(body));
    return Buffer.concat([length, body, crc]);
  };
  const header = Buffer.alloc(13);
  header.writeUInt32BE(width, 0);
  header.writeUInt32BE(height, 4);
  header.set([8, 2], 8); // 8 bits per channel, RGB
  const row = Buffer.concat([Buffer.alloc(1), ...Array(width).fill(Buffer.from(rgb))]);
  return Buffer.concat([
    Buffer.from('\x89PNG\r\n\x1a\n', 'latin1'), chunk('IHDR', header),
    chunk('IDAT', deflateSync(Buffer.concat(Array(height).fill(row)))), chunk('IEND', Buffer.alloc(0)),
  ]);
}

export function pngSize(bytes) {
  return bytes.subarray(1, 4).toString() === 'PNG' ? [bytes.readUInt32BE(16), bytes.readUInt32BE(20)] : null;
}

// Single quotes for the phone's shell.
const quoted = (text) => `'${text.replaceAll("'", "'\\''")}'`;

// Returns a short check for another stream of the same run, such as the one after a change of monitor.
export async function checkClipboard({ shell, packageName }) {
  const peer = `${packageName}.test`;
  const onPc = (...args) => spawnSync('wl-paste', args, { timeout: 10_000, maxBuffer: 64 << 20 }).stdout;
  const pcText = () => onPc('--no-newline').toString();
  const copyOnPc = (content, ...args) => execFileSync('wl-copy', args, { input: content, stdio: ['pipe', 'ignore', 'ignore'], timeout: 10_000 });
  // The stream keeps the focus
  const copyOnPhone = (extras) => shell(`am broadcast --include-stopped-packages -n ${peer}/${PEER}\\$Copier ${extras}`);
  // Not as if the user left the stream, which would put it into picture-in-picture
  const openPeer = (extras) => shell(`am start -W --activity-no-user-action -n ${peer}/${PEER} ${extras}`);
  const focus = () => /mCurrentFocus=(.*)/.exec(shell('dumpsys window'))?.[1] ?? '';
  const streamHasFocus = () => until('the stream has the focus', 20, () => focus().includes('com.limelight.Game'));
  let reads = 0;
  // Takes the focus from the stream for a moment, which goes on behind it
  const readPhone = async () => {
    const id = `read${++reads}`;
    openPeer(`--es id ${id}`);
    const line = await until('the other app reads the clipboard', 20, () => (
      new RegExp(`ClipboardPeer: ${id} (\\d+) (.*)`).exec(shell('logcat -d -s ClipboardPeer:I'))));
    await streamHasFocus();
    return { at: Number(line[1]), content: line[2].trim() };
  };
  const phoneShows = async (what, content) => {
    let last;
    await until(`the phone gets ${what}`, 30, async () => {
      last = await readPhone();
      return last.content === content;
    }).catch((error) => { throw new Error(`${error.message}, it has: ${last?.content}`); });
    console.log(`clipboard: PC to phone, ${what}`);
    return last;
  };
  const pcShows = async (what, text) => {
    await until(`the PC gets ${what}`, 30, () => pcText() === text);
    console.log(`clipboard: phone to PC, ${what}`);
  };
  const pcKeeps = async (what, text) => {
    await sleep(5000);
    if (pcText() !== text) throw new Error(`the PC got ${what}`);
    console.log(`clipboard: stays on the phone, ${what}`);
  };

  await until('the app shares the clipboard', 30, () => shell('logcat -d -s com.limelight.LimeLog').includes('Sharing the clipboard'));
  await streamHasFocus();

  const first = "It's olá, 你好 👍";
  copyOnPhone(`--es text ${quoted(first)}`);
  await pcShows('text', first);

  copyOnPhone('--es text hunter2 --ez sensitive true');
  await pcKeeps('a sensitive text', first);
  if ((await readPhone()).content !== 'hunter2') throw new Error('the phone did not copy the sensitive text');

  openPeer('--es text unfocused --ez stay true');
  await until('the other app has the focus', 20, () => focus().includes(PEER));
  await pcKeeps('a text copied without the focus', first);
  shell('input keyevent BACK');
  await pcShows('that text once the focus is back', 'unfocused');

  copyOnPhone('--es image small');
  await until('the PC gets the photo as PNG', 30, () => String(pngSize(onPc('--type', 'image/png'))) === '64,48');
  console.log('clipboard: phone to PC, a photo');

  // 12 megapixels of noise, over the 16 MB limit as PNG
  copyOnPhone('--es image large');
  const [width, height] = await until('the PC gets the large photo', 90, () => {
    const size = pngSize(onPc('--type', 'image/png'));
    return size?.[0] > 1000 && size;
  });
  if (width >= 4000 || Math.abs(width / height - 4 / 3) > 0.01) throw new Error(`the large photo is ${width}x${height}`);
  console.log(`clipboard: phone to PC, a large photo as ${width}x${height}`);

  copyOnPc('do PC: ação 你好');
  await phoneShows('text', 'do PC: ação 你好');

  // Android would let us write while another app has the focus, where the user may be about to paste something
  openPeer('--es id hold --ez stay true');
  await until('the other app has the focus', 20, () => focus().includes(PEER));
  copyOnPc('from the PC, unfocused');
  await sleep(5000);
  const returned = Number(shell('date +%s')) * 1000;
  shell('input keyevent BACK');
  await streamHasFocus();
  const { at } = await phoneShows('text that came without the focus', 'from the PC, unfocused');
  if (at < returned) throw new Error('the clipboard changed while another app had the focus');

  copyOnPc(png(40, 30, [0x20, 0x60, 0xc0]), '--type', 'image/png');
  await phoneShows('an image', 'image 40x30 ff2060c0');
  const left = shell(`ls /data/data/${packageName}/cache`);
  if (left.includes('clipboard')) throw new Error(`the image is still on the phone's disk: ${left}`);

  // Nothing of it may have come back or been logged
  await sleep(5000);
  // The host marks what it writes, which would replace this
  if (onPc('--list-types').toString().includes('application/x-remote-ultra')) throw new Error('the phone sent the image back');
  const log = shell('logcat -d -s com.limelight.LimeLog');
  const logged = /.*(olá|hunter2|unfocused|ação).*/.exec(log);
  if (logged) throw new Error(`the app logged what was copied: ${logged[0]}`);

  return async () => {
    await streamHasFocus();
    copyOnPhone('--es text again-from-phone');
    await pcShows('text in the next stream', 'again-from-phone');
    copyOnPc('again from the PC');
    await phoneShows('text in the next stream', 'again from the PC');
  };
}
