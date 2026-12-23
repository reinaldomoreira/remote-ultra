// TEMPORARY: `moonlight quit` must end while an app runs (issue 10).
import { readFileSync, readdirSync } from 'node:fs';
import { join } from 'node:path';
import { stream, until } from './e2e-stream.mjs';

const [host, client] = process.argv.slice(2);
await stream({
  host, client, encoder: 'software',
  run: async ({ dir, address, startClient, gone, hostLog }) => {
    const logs = () => readdirSync(dir).filter((f) => /^(Moonlight-.*\.log|(stream|quit)\.out)$/.test(f))
      .map((f) => readFileSync(join(dir, f), 'utf8')).join('\n');
    const streaming = startClient('stream', ['stream', address, 'Desktop', '--resolution', '1280x720', '--display-mode', 'windowed',
      '--video-codec', 'H.264', '--video-decoder', 'software', '--audio-on-host']);
    await until('the first frame', 60, () => /Received first video packet/.test(logs()));
    streaming.kill('SIGKILL');
    await until('the client is gone', 20, () => gone(streaming));
    const start = Date.now();
    const quit = startClient('quit', ['quit', address]);
    await until('quit ends', 60, () => gone(quit)).catch((e) => { console.log(logs().slice(-6000)); throw e; });
    console.log(`quit ended after ${Date.now() - start} ms with code ${quit.exitCode}; host saw cancel: ${/\/cancel/.test(hostLog())}`);
    if (quit.exitCode !== 0) throw new Error('quit failed');
  },
});
