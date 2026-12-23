// TEMPORARY. Starts, stops and interrupts host and client in many ways, for a build with sanitizers.
import { spawnSync } from 'node:child_process';
import { join } from 'node:path';
import { setTimeout as sleep } from 'node:timers/promises';
import { stream, until } from './e2e-stream.mjs';

const [, , what, host, client, rounds = '6'] = process.argv;
const N = Number(rounds);
const base = { host, client, encoder: 'software', decoder: 'software', codec: 'H.264', clientEnv: { DISPLAY: process.env.CLIENT_DISPLAY ?? process.env.DISPLAY } };
const all = { keyboard: 'enabled', mouse: 'enabled', system_tray: 'enabled' };
const term = (signal, name) => spawnSync('pkill', [`-${signal}`, '-x', name]);
const args = (address, codec, ...rest) => ['stream', '--resolution', '1280x720', '--fps', '60', '--display-mode', 'windowed',
  '--video-codec', codec, '--video-decoder', 'software', '--no-vsync', '--no-frame-pacing', ...rest, '--', address, 'Desktop'];
let failed = 0;
const step = async (name, run) => {
  const start = Date.now();
  try {
    await run();
    console.log(`ok   ${name} ${Math.round((Date.now() - start) / 1000)} s`);
  } catch (error) {
    failed++;
    console.log(`FAIL ${name}: ${error.message}`);
  }
};

const count = (text, part) => text.split(part).length - 1;
const opened = (rig) => count(rig.hostLog(), 'New streaming session started');
async function open(rig, name, codec = 'H.264', start = rig.startClient) {
  const before = opened(rig);
  const child = start(name, args(rig.address, codec));
  await until(`${name} streams`, 120, () => {
    if (rig.gone(child)) throw new Error(`${name} stopped`);
    return opened(rig) > before;
  });
  return child;
}

const tests = {
  // The host alone: stopped once it answers, after nothing, and after settings were saved
  async hosts() {
    for (let i = 0; i < N; i++) {
      await step(`host ${i}`, () => stream({ ...base, client: undefined, hostSettings: i % 2 ? all : {}, run: async ({ api }) => {
        if (i % 3 === 1) await api('POST', 'config', { encoder: 'software' }).catch((e) => console.log(e.message));
        if (i % 3 === 2) await Promise.all(Array.from({ length: 20 }, () => api('GET', 'config').catch(() => {})));
        await sleep(i * 300);
      } }));
    }
  },
  // Every way a client leaves
  async clients() {
    await step('clients', () => stream({ ...base, hostSettings: all, run: async (rig) => {
      for (let i = 0; i < N; i++) {
        for (const [way, leave] of Object.entries({
          SIGKILL: (child) => child.kill('SIGKILL'),
          SIGTERM: (child) => child.kill(),
          close: () => rig.api('POST', 'apps/close', {}),
        })) {
          await step(`client ${way} ${i}`, async () => {
            const child = await open(rig, `c-${way}-${i}`, ['H.264', 'HEVC', 'AV1'][i % 3]);
            await sleep([0, 300, 1500, 5000][i % 4]);
            await leave(child);
            await until('the client is gone', 60, () => rig.gone(child));
          });
        }
      }
    } }));
  },
  // Two at once, one disappears, the other goes on; access changes while they stream
  async two() {
    await step('two', () => stream({ ...base, hostSettings: all, run: async (rig) => {
      const guest = await rig.pairClient('guest', join(rig.dir, 'guest'), { access: 'view' });
      for (let i = 0; i < N; i++) {
        await step(`two ${i}`, async () => {
          const a = await open(rig, `a${i}`);
          const b = await open(rig, `b${i}`, 'H.264', guest);
          await sleep(3000);
          const list = (await rig.api('GET', 'clients/list')).named_certs;
          for (const { uuid } of list) await rig.api('POST', 'clients/update', { uuid, access: i % 2 ? 'full' : 'view' }).catch((e) => console.log(e.message));
          const [first, last] = i % 2 ? [a, b] : [b, a];
          first.kill(i % 3 ? 'SIGKILL' : 'SIGTERM');
          await sleep(4000);
          if (rig.gone(last)) throw new Error('the other client stopped too');
          await rig.api('POST', 'apps/close', {});
          await until('both are gone', 60, () => rig.gone(a) && rig.gone(b));
        });
      }
    } }));
  },
  // The host is asked to stop in the middle of a stream, or of its start
  async stop() {
    for (let i = 0; i < N; i++) {
      await step(`stop ${i}`, () => stream({ ...base, hostSettings: all, run: async (rig) => {
        await open(rig, 'stream');
        await sleep(i * 400);
        term('TERM', 'sunshine');
        await until('the host stops', 60, () => spawnSync('pgrep', ['-x', 'sunshine']).status !== 0);
      } }).catch((error) => {
        if (error.message !== 'the host stopped with code 0') throw error;
      }));
    }
  },
};
await tests[what]();
console.log(failed ? `FAIL: ${failed}` : 'PASS');
