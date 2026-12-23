import { spawnSync } from 'node:child_process';
import { readdirSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import { setTimeout as sleep } from 'node:timers/promises';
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
      const window = (command) => {
        const { stdout, stderr } = spawnSync('powershell', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', 'tooling/window-hidden.ps1', String(launcher.pid), String(SW[command])], { encoding: 'utf8' });
        console.log(command, stdout.trim(), stderr);
        return stdout;
      };
      const logs = () => readdirSync(dir).filter((file) => file.endsWith('.log') && !file.startsWith('sunshine')).map((file) => [file, readFileSync(join(dir, file), 'utf8')]);
      await until('the first frame', 60, () => readFileSync(join(dir, 'min.out'), 'utf8').includes('Received first video packet'));
      const sessions = () => hostLog().split('New streaming session started').length - 1;
      await sleep(3000);
      const before = window('look');
      if (maximize) window('maximize');
      window('minimize');
      await until('it comes back', 100, () => { if (gone(launcher)) throw new Error('gave up'); return sessions() === 2; });
      await sleep(8000);
      const after = window('look');
      console.log('logs:', logs().map(([file, text]) => [file, text.length]));
      const second = () => logs().at(-1)?.[1] ?? '';
      const interesting = () => second().split('\n').filter((line) => /decoder|renderer|Recreat|window event|first video|terminated|Connection/i.test(line)).slice(-25).join('\n');
      console.log('-- second client, minimized\n' + interesting());
      const restored = window('restore');
      await sleep(5000);
      console.log('-- second client, restored\n' + interesting());
      window('look');
      const wrong = [];
      if (!after.includes('minimized')) wrong.push('it did not open minimized');
      if (!restored || restored.includes('minimized')) wrong.push('it did not restore');
      if (maximize && !restored.includes('maximized')) wrong.push('it forgot that it was maximized');
      if (mode === 'borderless' && restored.trim().split(' ').at(-1) !== before.trim().split(' ').at(-1)) wrong.push('it is no longer full screen');
      if (/queue overflow/i.test(second())) wrong.push('nothing took the frames while it was minimized');
      if (gone(launcher)) wrong.push('the client ended');
      spawnSync('powershell', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', 'tooling/close-hidden.ps1', String(launcher.pid)], { encoding: 'utf8' });
      await until('it ends', 30, () => gone(launcher)).catch((error) => wrong.push(error.message));
      const shown = second().split('\n').filter((line) => /frame rate|Global video stats|dropped/i.test(line)).join('\n');
      console.log('-- statistics\n' + shown);
      if (!(Number(/Rendering frame rate: ([\d.]+)/.exec(shown)?.[1]) > 5)) wrong.push('it shows no frames');
      console.log(what, wrong.length ? 'WRONG: ' + wrong.join('; ') : 'RIGHT');
      if (wrong.length) failed = true;
    },
  }).catch((error) => { failed = true; console.log(what, 'FAILED', error.message); });
}
process.exitCode = failed ? 1 : 0;
