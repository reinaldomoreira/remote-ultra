import assert from 'node:assert/strict';
import { createSocket } from 'node:dgram';
import { once } from 'node:events';
import { connect, createServer } from 'node:net';
import { test } from 'node:test';
import { generator, hostPorts, link, options, startProxy } from './bad-network.mjs';

const admitAll = (way, count, now = 0) => Array.from({ length: count }, () => way.admit(1000, now));

test('hostPorts gives the three TCP and three UDP ports of a host', () => {
  assert.deepEqual(hostPorts(47989), { tcp: [47984, 47989, 48010], udp: [47998, 47999, 48000] });
});

test('link delivers at once without conditions', () => {
  assert.equal(link({}, 1).admit(1000, 50), 50);
});

test('link loses the same packets for the same seed', () => {
  assert.deepEqual(admitAll(link({ loss: 30 }, 7), 100), admitAll(link({ loss: 30 }, 7), 100));
});

test('link loses other packets for another seed', () => {
  assert.notDeepEqual(admitAll(link({ loss: 30 }, 7), 100), admitAll(link({ loss: 30 }, 8), 100));
});

test('link loses close to the share asked for', () => {
  const lost = admitAll(link({ loss: 3 }, 1), 10_000).filter((at) => at === null).length;
  assert.ok(lost > 240 && lost < 360, `${lost} of 10000`);
});

test('link adds the delay', () => {
  assert.equal(link({ delay: 20 }, 1).admit(1000, 50), 70);
});

test('link sends one packet after another at the rate limit', () => {
  assert.deepEqual(admitAll(link({ kbps: 8000 }, 1), 3), [1, 2, 3]);
});

test('link drops what would wait too long in the queue', () => {
  const admitted = admitAll(link({ kbps: 8000 }, 1), 1000).filter((at) => at !== null);
  assert.equal(admitted.length, 201);
});

test('link follows conditions that change', () => {
  const conditions = { kbps: 8000 };
  const way = link(conditions, 1);
  way.admit(1000, 0);
  conditions.kbps = 800;
  assert.equal(way.admit(1000, 1), 11);
});

test('link loses packets during an outage', () => {
  const way = link({}, 1);
  way.outage(100, 5000);
  assert.deepEqual([5099, 5100].map((now) => way.admit(1000, now)), [null, 5100]);
});

test('link holds reliable traffic until the outage ends', () => {
  const way = link({ loss: 100 }, 1);
  way.outage(100, 5000);
  assert.equal(way.admit(1000, 200, { reliable: true }), 5100);
});

test('options reads the command line', () => {
  assert.deepEqual(options(['--port', '47989', '--loss', '3', '--kbps', '8000', '--kbps-at', '12:4000', '--delay', '20', '--outage', '10:5', '--seed', '9']), {
    ...hostPorts(47989),
    conditions: { loss: 3, kbps: 8000, delay: 20 },
    outages: [{ after: 10_000, length: 5000 }],
    changes: [{ after: 12_000, kbps: 4000 }],
    seed: 9,
  });
});

for (const args of [[], ['--port', 'x'], ['--port', '47989', '--loss', '101'], ['--port', '47989', '--outage', '5'], ['--port', '47989', '--kbps-at', '5:0']]) {
  test(`options rejects "${args.join(' ')}"`, () => {
    assert.throws(() => options(args));
  });
}

// A UDP socket on 127.0.0.1, closed with the test
async function udpSocket(t) {
  const socket = createSocket('udp4');
  t.after(() => socket.close());
  socket.bind(0, '127.0.0.1');
  await once(socket, 'listening');
  return socket;
}

async function proxy(t, settings) {
  const running = await startProxy({ tcp: [], udp: [], ...settings });
  t.after(running.close);
  return running;
}

async function echoTcp(t) {
  const server = createServer({ allowHalfOpen: true }, (socket) => socket.pipe(socket));
  t.after(() => server.close());
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  return server.address().port;
}

async function tcpRoundTrip(port, data) {
  const socket = connect({ host: '127.0.0.2', port });
  socket.end(data);
  const parts = [];
  for await (const part of socket) parts.push(part);
  return Buffer.concat(parts);
}

test('the proxy carries a TCP connection both ways and closes it', { timeout: 30_000 }, async (t) => {
  const port = await echoTcp(t);
  await proxy(t, { tcp: [port] });
  const data = Buffer.from(Array.from({ length: 300_000 }, (_, i) => i % 251));
  assert.ok((await tcpRoundTrip(port, data)).equals(data));
});

test('the proxy keeps TCP whole and in order on a slow, lossy link', { timeout: 30_000 }, async (t) => {
  const port = await echoTcp(t);
  await proxy(t, { tcp: [port], conditions: { loss: 50, kbps: 100_000, delay: 3 } });
  const data = Buffer.from(Array.from({ length: 300_000 }, (_, i) => i % 251));
  assert.ok((await tcpRoundTrip(port, data)).equals(data));
});

test('the proxy leads to another port when it is told one', { timeout: 30_000 }, async (t) => {
  const port = await echoTcp(t);
  const free = createServer().listen(0, '127.0.0.2');
  await once(free, 'listening');
  const own = free.address().port;
  free.close();
  await once(free, 'close');
  await proxy(t, { tcp: [own], to: () => port });
  assert.equal(String(await tcpRoundTrip(own, Buffer.from('hello'))), 'hello');
});

test('the proxy closes the client when the host refuses the connection', { timeout: 30_000 }, async (t) => {
  const server = createServer();
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  const { port } = server.address();
  server.close();
  await once(server, 'close');
  await proxy(t, { tcp: [port] });
  const socket = connect({ host: '127.0.0.2', port });
  socket.on('error', () => {});
  await new Promise((done) => socket.on('close', done));
});

test('the proxy answers each UDP client from the address it used', { timeout: 30_000 }, async (t) => {
  const host = await udpSocket(t);
  const { port } = host.address();
  host.on('message', (data, from) => host.send(`echo ${data}`, from.port, from.address));
  const running = await proxy(t, { udp: [port] });
  const answers = await Promise.all(['a', 'b'].map(async (name) => {
    const client = await udpSocket(t);
    const answer = once(client, 'message');
    client.send(name, port, '127.0.0.2');
    const [data, from] = await answer;
    return `${data} from ${from.address}:${from.port}`;
  }));
  assert.deepEqual(answers, ['a', 'b'].map((name) => `echo ${name} from 127.0.0.2:${port}`));
  assert.equal(running.udpFromHost.length, 2);
});

test('the proxy changes the rate limit after the first UDP packet', { timeout: 30_000 }, async (t) => {
  const host = await udpSocket(t);
  const { port } = host.address();
  const conditions = {};
  await proxy(t, { udp: [port], conditions, changes: [{ after: 0, kbps: 8000 }] });
  assert.equal(conditions.kbps, undefined);
  const changed = new Promise((done) => {
    Object.defineProperty(conditions, 'kbps', { set: done, configurable: true });
  });
  (await udpSocket(t)).send('a', port, '127.0.0.2');
  assert.equal(await changed, 8000);
});

test('the proxy loses exactly the UDP packets the seed decides', { timeout: 30_000 }, async (t) => {
  const host = await udpSocket(t);
  const { port } = host.address();
  await proxy(t, { udp: [port], conditions: { loss: 30 }, seed: 5 });
  const random = generator(5);
  const expected = Array.from({ length: 100 }, (_, i) => i).filter(() => random() >= 0.3);
  const arrived = [];
  const done = new Promise((finish) => {
    host.on('message', (data) => {
      arrived.push(Number(data));
      if (arrived.at(-1) === expected.at(-1)) finish();
    });
  });
  const client = await udpSocket(t);
  for (let i = 0; i < 100; i++) client.send(String(i), port, '127.0.0.2');
  await done;
  assert.deepEqual(arrived, expected);
});

test('startProxy fails when a port is taken', { timeout: 30_000 }, async (t) => {
  const { port } = (await udpSocket(t)).address();
  await proxy(t, { udp: [port] });
  await assert.rejects(startProxy({ tcp: [], udp: [port] }), { code: 'EADDRINUSE' });
});
