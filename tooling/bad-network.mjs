// A bad network on one machine: a TCP and UDP proxy on 127.0.0.2 in front of a host with `bind_address = 127.0.0.1`, same ports.
//   node tooling/bad-network.mjs --port 47989 [--loss 3] [--kbps 8000] [--kbps-at 10:4000] [--delay 20] [--outage 10:5] [--seed 1]
// --port: the host's base port. --loss: percent of UDP packets. --kbps: rate limit. --delay: ms each way.
// --kbps-at: seconds after the first UDP packet, then the new rate limit; repeatable.
// --outage: seconds after the first UDP packet, then its length in seconds; repeatable.
// The client must connect to 127.0.0.2. macOS needs that address first: sudo ifconfig lo0 alias 127.0.0.2
import { createSocket } from 'node:dgram';
import { once } from 'node:events';
import { connect, createServer } from 'node:net';
import { fileURLToPath } from 'node:url';
import { parseArgs } from 'node:util';

export const LISTEN = '127.0.0.2';
const HOST = '127.0.0.1';
const PIECE = 16 << 10; // TCP arrives bit by bit, not in the large blocks that this proxy reads
const QUEUE_MS = 200; // a UDP packet that would wait longer for its turn is dropped, as a full router queue does

// Offsets from the base port, as in the host's nvhttp.h, rtsp.h and stream.h
export const hostPorts = (base) => ({ tcp: [base - 5, base, base + 21], udp: [base + 9, base + 10, base + 11] });

// Mulberry32: numbers in [0, 1), always the same for a seed
export function generator(seed) {
  let state = seed;
  return () => {
    state = (state + 0x6d2b79f5) | 0;
    let t = Math.imul(state ^ (state >>> 15), state | 1);
    t = (t + Math.imul(t ^ (t >>> 7), t | 61)) ^ t;
    return ((t ^ (t >>> 14)) >>> 0) / 2 ** 32;
  };
}

// One direction of the network. `admit` returns when a packet arrives, in ms, or null when it is lost.
// TCP would resend what the network lost, so `reliable` traffic is only ever late.
export function link(conditions, seed) {
  const random = generator(seed);
  let busyUntil = 0;
  let outageEnd = 0;
  return {
    outage(now, ms) {
      outageEnd = now + ms;
    },
    admit(bytes, now, { reliable = false } = {}) {
      if (!reliable) {
        // Drawn for every packet, so the seed alone decides which ones are lost
        if (random() < (conditions.loss ?? 0) / 100) return null;
        if (now < outageEnd || busyUntil - now > QUEUE_MS) return null;
      }
      const start = Math.max(now, busyUntil, outageEnd);
      busyUntil = start + (bytes * 8) / (conditions.kbps ?? Infinity);
      return busyUntil + (conditions.delay ?? 0);
    },
  };
}

// Delivers in order what a link lets through; `send` returns how many ms the packet takes, Infinity when it is lost. Timers can be a system tick late (16 ms on Windows).
const timed = [];
export function timing() {
  const all = timed.splice(0).filter(({ bytes }) => bytes > 16384);
  const q = (key) => { const v = all.map((one) => one[key]).filter(Number.isFinite).sort((a, b) => a - b); return [0.1, 0.5, 0.9].map((p) => v[Math.floor(p * (v.length - 1))]?.toFixed(1)).join('/'); };
  console.log(`TIMING ${all.length} requests:`, ...['bytes', 'arriving', 'longestGap', 'link', 'host', 'next'].map((key) => `${key} ${q(key)},`));
  for (const one of all.slice(100, 104)) console.log('TIMING request', JSON.stringify(one));
}

function pipe(way) {
  const waiting = [];
  let timer;
  const pump = () => {
    timer = undefined;
    while (waiting.length && waiting[0].at <= performance.now()) waiting.shift().deliver();
    if (waiting.length) timer = setTimeout(pump, Math.max(0, waiting[0].at - performance.now()));
  };
  return {
    send(bytes, deliver, options) {
      const now = performance.now();
      const at = way.admit(bytes, now, options);
      if (at === null) return Infinity;
      waiting.push({ at, deliver });
      if (!timer) pump();
      return at - now;
    },
    stop() {
      clearTimeout(timer);
      waiting.length = 0;
    },
  };
}

// Starts the proxy. `conditions` ({ loss, kbps, delay }) may be changed while it runs.
// `outages`: [{ after, length }] and `changes`: [{ after, kbps }], in ms from the first UDP packet, when a stream starts.
// The result's `udpFromHost` has the ms that each UDP packet of the host took through the proxy, Infinity for a lost one.
export async function startProxy({ tcp, udp, conditions = {}, outages = [], changes = [], seed = 1 }) {
  const links = [link(conditions, seed), link(conditions, seed + 1)];
  const [toHost, toClient] = links.map(pipe);
  const outage = (ms) => links.forEach((way) => way.outage(performance.now(), ms));
  const closers = [toHost.stop, toClient.stop];
  let timers;
  const udpFromHost = [];

  const listenTcp = async (port) => {
    const sockets = new Set();
    // Without noDelay a small piece can wait 40 ms on Linux for the receiver to confirm the one before
    const server = createServer({ allowHalfOpen: true, noDelay: true }, (client) => {
      const host = connect({ host: HOST, port, allowHalfOpen: true, noDelay: true });
      let one;
      const join = (from, to, way) => {
        sockets.add(from);
        from.on('data', (data) => {
          const now = performance.now();
          if (port === tcp[0] && from === client) {
            if (!one || one.answered) {
              if (one) one.next = now - one.answered;
              one = { start: now, last: now, bytes: 0, longestGap: 0, pieces: [] };
              timed.push(one);
            }
            one.longestGap = Math.max(one.longestGap, now - one.last);
            one.last = now;
            one.bytes += data.length;
            one.arriving = now - one.start;
            one.pieces.push([Math.round(one.arriving * 10) / 10, data.length]);
          } else if (one && !one.answered) {
            one.answered = now;
            one.link = one.delivered - one.last;
            one.host = now - one.delivered;
          }
          for (let i = 0; i < data.length; i += PIECE) {
            const piece = data.subarray(i, i + PIECE);
            way.send(piece.length, () => { if (one && from === client) one.delivered = performance.now(); return to.destroyed || to.write(piece); }, { reliable: true });
          }
        });
        from.on('end', () => way.send(0, () => to.end(), { reliable: true }));
        from.on('error', () => to.destroy());
        from.on('close', () => sockets.delete(from));
      };
      join(client, host, toHost);
      join(host, client, toClient);
    });
    closers.push(() => {
      server.close();
      for (const socket of sockets) socket.destroy();
    });
    server.listen(port, LISTEN);
    await once(server, 'listening');
  };

  const listenUdp = async (port) => {
    const socket = (onMessage) => {
      // The default buffer overflows at video rates, which would add losses the seed does not decide
      const made = createSocket({ type: 'udp4', recvBufferSize: 4 << 20 }, onMessage);
      closers.push(() => made.close());
      return made;
    };
    const flows = new Map(); // the host tells clients apart by their port, so each gets its own
    const server = socket((data, from) => {
      timers ??= [
        ...outages.map(({ after, length }) => setTimeout(outage, after, length)),
        ...changes.map(({ after, kbps }) => setTimeout(() => { conditions.kbps = kbps; }, after)),
      ];
      const key = `${from.address}:${from.port}`;
      let flow = flows.get(key);
      if (!flow) {
        flow = socket((reply) => {
          udpFromHost.push(toClient.send(reply.length, () => server.send(reply, from.port, from.address)));
        });
        flow.on('error', () => {}); // the host is not listening yet: the packet is lost, as on a real network
        flow.bind(0, HOST);
        flows.set(key, flow);
      }
      toHost.send(data.length, () => flow.send(data, port, HOST));
    });
    server.bind(port, LISTEN);
    await once(server, 'listening');
    server.on('error', () => {}); // the client closed its port
  };

  const close = () => {
    timers?.forEach(clearTimeout);
    for (const closer of closers) closer();
  };
  try {
    await Promise.all([...tcp.map(listenTcp), ...udp.map(listenUdp)]);
  } catch (error) {
    close();
    throw error;
  }
  return { conditions, outage, close, udpFromHost };
}

// The options of startProxy from the command line.
export function options(args) {
  const { values } = parseArgs({
    args,
    options: {
      port: { type: 'string' },
      loss: { type: 'string', default: '0' },
      kbps: { type: 'string', default: 'Infinity' },
      'kbps-at': { type: 'string', multiple: true, default: [] },
      delay: { type: 'string', default: '0' },
      outage: { type: 'string', multiple: true, default: [] },
      seed: { type: 'string', default: '1' },
    },
  });
  const number = (name, text, min, max) => {
    const value = Number(text || NaN);
    if (!(value >= min && value <= max)) throw new Error(`--${name}: expected a number from ${min} to ${max}, got ${text}`);
    return value;
  };
  // "<seconds>:<value>" as [ms, value]
  const timed = (name, text, min, max) => {
    const [after, value] = text.split(':');
    if (value === undefined) throw new Error(`--${name}: expected <seconds after the start>:<value>, got ${text}`);
    return [number(name, after, 0, 86_400) * 1000, number(name, value, min, max)];
  };
  return {
    ...hostPorts(number('port', values.port, 6, 65535 - 21)),
    conditions: {
      loss: number('loss', values.loss, 0, 100),
      kbps: number('kbps', values.kbps, 1, Infinity),
      delay: number('delay', values.delay, 0, 60_000),
    },
    outages: values.outage.map((text) => {
      const [after, seconds] = timed('outage', text, 0, 86_400);
      return { after, length: seconds * 1000 };
    }),
    changes: values['kbps-at'].map((text) => {
      const [after, kbps] = timed('kbps-at', text, 1, Infinity);
      return { after, kbps };
    }),
    seed: number('seed', values.seed, 0, 2 ** 31),
  };
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  try {
    const chosen = options(process.argv.slice(2));
    await startProxy(chosen);
    console.log(`${LISTEN} -> ${HOST}, TCP ${chosen.tcp.join(' ')}, UDP ${chosen.udp.join(' ')}`, chosen.conditions);
  } catch (error) {
    console.error(error.message);
    process.exitCode = 1;
  }
}
