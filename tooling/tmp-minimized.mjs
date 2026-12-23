import { execFile } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { setTimeout as sleep } from 'node:timers/promises';
import { promisify } from 'node:util';
import { stream, until } from './e2e-stream.mjs';

const [host, client] = process.argv.slice(2);
const SW = { minimize: 6, maximize: 3, restore: 9, look: -1 };
let failed = false;
for (const [mode, maximize] of [['windowed', false], ['windowed', true], ['borderless', false]]) {
  const what = `${mode}${maximize ? ' maximized' : ''}`;
  console.log('==', what);
  await stream({
    host, client, stockHost: true, encoder: 'software', network: '--outage 20:12',
    run: async ({ dir, address, startClient, hostLog, gone }) => {
      const launcher = startClient('min', ['stream', '--resolution', '1280x720', '--fps', '60', '--display-mode', mode, '--video-codec', 'H.264',
        '--video-decoder', 'software', '--audio-on-host', '--no-vsync', '--no-frame-pacing', '--', address, 'Desktop']);
      // Not spawnSync: the proxy between host and client runs in this process
      const powershell = async (...args) => {
        const { stdout, stderr } = await promisify(execFile)('powershell', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', ...args], { encoding: 'utf8' });
        return stdout + stderr;
      };
      const window = async (command) => {
        const output = (await powershell('tooling/window-hidden.ps1', String(launcher.pid), String(SW[command]))).trim();
        console.log(command, output);
        return output;
      };
      await until('the first frame', 60, () => readFileSync(join(dir, 'min.out'), 'utf8').includes('Received first video packet'));
      const sessions = () => hostLog().split('New streaming session started').length - 1;
      await sleep(3000);
      const before = await window('look');
      if (maximize) await window('maximize');
      await window('minimize');
      await until('it comes back', 100, () => { if (gone(launcher)) throw new Error('gave up'); return sessions() === 2; });
      await sleep(8000);
      const after = await window('look');
      const keyFrames = () => hostLog().split('IDR Keyframe').length - 1;
      const keyBefore = keyFrames();
      await sleep(5000);
      const asked = keyFrames() - keyBefore;
      const restored = await window('restore');
      await sleep(5000);
      await window('look');
      const wrong = [];
      if (!after.includes('minimized')) wrong.push('it did not open minimized');
      if (!restored || restored.includes('minimized')) wrong.push('it did not restore');
      if (maximize && !restored.includes('maximized')) wrong.push('it forgot that it was maximized');
      if (mode === 'borderless' && restored.trim().split(' ').at(-1) !== before.trim().split(' ').at(-1)) wrong.push('it is no longer full screen');
      if (asked > 2) wrong.push(`it asked for ${asked} key frames in 5 s while minimized`);
      if (gone(launcher)) wrong.push('the client ended');
      await powershell('tooling/close-hidden.ps1', String(launcher.pid));
      await until('it ends', 30, () => gone(launcher)).catch((error) => wrong.push(error.message));
      // The log of a client that reopens a stream is lost here, its record is not
      const records = readFileSync(join(dir, 'network-report.jsonl'), 'utf8').trim().split('\n').map((line) => JSON.parse(line));
      const second = records.at(-1);
      console.log({ asked, records });
      if (!(second.continued && second.success && second.firstFrameMs < 8000)) wrong.push('it decoded nothing while minimized');
      console.log(what, wrong.length ? 'WRONG: ' + wrong.join('; ') : 'RIGHT');
      if (wrong.length) failed = true;
    },
  }).catch((error) => { failed = true; console.log(what, 'FAILED', error.message); });
}
process.exitCode = failed ? 1 : 0;
