import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { once } from 'node:events';
import { readFileSync } from 'node:fs';
import { request } from 'node:http';
import { connect } from 'node:net';
import { test } from 'node:test';
import { fileURLToPath } from 'node:url';
import { Limits, MAX_ENVELOPE, PER_MINUTE, REPLACED, Topic, sourceOf, topicOf } from './mailbox.mjs';
import { startMailbox } from './node.mjs';
import worker, { MailboxTopic } from './worker.mjs';

const vectors = JSON.parse(readFileSync(new URL('../tooling/account-vectors/mailbox.json', import.meta.url), 'utf8'));
const { secret, topic } = vectors.topic;
const PATH = `/v1/${topic}`;
const LISTEN = { authorization: `Bearer ${secret}` };
const HANDSHAKE = { connection: 'Upgrade', 'sec-websocket-version': '13', 'sec-websocket-key': 'dGhlIHNhbXBsZSBub25jZQ==' };

async function mailbox(t, options) {
  const { server, url } = await startMailbox({ now: () => 0, ...options });
  t.after(() => {
    server.close();
    server.closeAllConnections();
  });
  return url;
}
async function listen(t, url, onMessage = () => {}) {
  const socket = new WebSocket(url.replace('http', 'ws') + PATH, { headers: LISTEN });
  socket.binaryType = 'arraybuffer';
  socket.onmessage = ({ data }) => onMessage(socket, Buffer.from(data));
  t.after(() => socket.close());
  await once(socket, 'open');
  return socket;
}
const answer = (text) => (socket, frame) => socket.send(Buffer.concat([frame.subarray(0, 16), Buffer.from(text)]));
const send = (url, body = 'request') => fetch(url + PATH, { method: 'POST', body });

// A listener below the WebSocket API, for frames that a correct one never sends
async function rawListener(t, url, head) {
  const call = request(url + PATH, { headers: { ...HANDSHAKE, ...LISTEN, upgrade: 'websocket' } });
  call.end();
  const [response, socket] = await once(call, 'upgrade');
  t.after(() => socket.destroy());
  assert.equal(response.headers['sec-websocket-accept'], 's3pPLMBiTxaQ9kYGzzhZRbK+xOo='); // the example of RFC 6455
  socket.write(Buffer.from(head, 'hex'));
  const chunks = [];
  for await (const chunk of socket) {
    chunks.push(chunk);
    if (Buffer.concat(chunks).length >= 4) break;
  }
  return Buffer.concat(chunks);
}

test('an address is the hash of its secret', async () => assert.equal(await topicOf(secret), topic));

for (const row of vectors.requests) {
  test(`request: ${row.name}`, async (t) => {
    const url = await mailbox(t);
    const { hostname, port } = new URL(url);
    const headers = row.headers.upgrade ? { ...row.headers, ...HANDSHAKE } : row.headers;
    const call = request({ hostname, port, path: row.path, method: row.method, headers });
    call.end(Buffer.alloc(row.length ?? 0));
    const status = await new Promise((resolve, reject) => {
      call.on('response', (response) => resolve(response.resume().statusCode));
      call.on('upgrade', (response, socket) => resolve(socket.destroy() && response.statusCode));
      call.on('error', reject);
    });
    assert.equal(status, row.status || (row.method === 'GET' ? 101 : 404)); // 0 passes it on, and nobody listens
  });
}

test('a listener gets the envelope behind a tag', async (t) => {
  const url = await mailbox(t);
  let got;
  await listen(t, url, (socket, frame) => {
    got = frame;
    answer('ok')(socket, frame);
  });
  await send(url, Buffer.from(vectors.frame.body, 'hex'));
  assert.equal(got.subarray(16).toString('hex'), vectors.frame.body);
  assert.equal(got.length * 2, vectors.frame.frame.length);
});

test('the largest envelope passes both ways', async (t) => {
  const url = await mailbox(t);
  await listen(t, url, (socket, frame) => socket.send(frame));
  const body = Buffer.alloc(MAX_ENVELOPE, 'x');
  const response = await send(url, body);
  assert.equal(response.status, 200);
  assert.deepEqual(Buffer.from(await response.arrayBuffer()), body);
});

test('the first of two answers counts', async (t) => {
  const url = await mailbox(t);
  let first;
  const both = new Promise((resolve) => {
    const got = [];
    const collect = (socket, frame) => got.push([socket, frame]) === 2 && resolve(got);
    first = Promise.all([listen(t, url, collect), listen(t, url, collect)]);
  });
  await first;
  const response = send(url);
  const got = await both;
  answer('one')(...got[0]);
  assert.equal(await (await response).text(), 'one');
  answer('two')(...got[1]);
  answer('three')(...got[0]); // a second one of the same listener
  const next = send(url);
  for (;;) if (got.length === 4) break; else await new Promise(setImmediate);
  answer('four')(...got[2]);
  assert.equal(await (await next).text(), 'four');
});

test('a silent listener does not hide the one that answers', async (t) => {
  const url = await mailbox(t);
  await listen(t, url);
  await listen(t, url, answer('alive'));
  assert.equal(await (await send(url)).text(), 'alive');
});

test('a listener that left is not asked', async (t) => {
  const url = await mailbox(t);
  const socket = await listen(t, url);
  socket.close();
  await once(socket, 'close');
  assert.equal((await send(url)).status, 404);
});

test('a listener that leaves during the handshake is not asked', async (t) => {
  const url = await mailbox(t);
  for (let i = 0; i < 20; i++) {
    const socket = connect(new URL(url).port, '127.0.0.1');
    const headers = Object.entries({ host: 'x', ...HANDSHAKE, ...LISTEN, upgrade: 'websocket' }).map(([name, value]) => `${name}: ${value}\r\n`);
    socket.end(`GET ${PATH} HTTP/1.1\r\n${headers.join('')}\r\n`).resume();
    await once(socket, 'close');
  }
  assert.equal((await send(url)).status, 404);
});

test('a listener that does not read gets no more', async () => {
  const stalled = { sent: 0, bufferedAmount: 0, send(bytes) { this.sent++; this.bufferedAmount += bytes.byteLength; } };
  const room = new Topic({ now: () => 0, answerMs: 1, listeners: () => [stalled] });
  const post = () => room.request({ method: 'POST', headers: {}, source: 'a', body: [new Uint8Array(MAX_ENVELOPE)].values() });
  for (let i = 0; i < 6; i++) assert.equal((await post()).status, 504);
  assert.equal((await post()).status, 404);
  assert.equal(stalled.sent, 6);
});

test('no answer in time is 504', async (t) => {
  const url = await mailbox(t, { answerMs: 20 });
  await listen(t, url);
  assert.equal((await send(url)).status, 504);
});

test('a wrong tag and a text frame are dropped', async (t) => {
  const url = await mailbox(t);
  await listen(t, url, (socket, frame) => {
    socket.send(Buffer.alloc(20));
    socket.send(Buffer.alloc(3));
    socket.send('text');
    answer('right')(socket, frame);
  });
  assert.equal(await (await send(url)).text(), 'right');
});

test('an answer to another address is dropped', async () => {
  const frames = [];
  const make = () => new Topic({ now: () => 0, answerMs: 20, listeners: () => [{ send: (frame) => frames.push(frame) }] });
  const [asked, other] = [make(), make()];
  const waiting = asked.request({ method: 'POST', headers: {}, source: 'a', body: [Buffer.from('x')].values() });
  while (!frames.length) await null;
  other.message({}, frames[0]);
  assert.equal((await waiting).status, 504);
});

test('a body without a length is refused once it is too long', async (t) => {
  const url = await mailbox(t);
  await listen(t, url);
  const call = request(url + PATH, { method: 'POST' });
  call.on('error', () => {});
  t.after(() => call.destroy());
  call.write(Buffer.alloc(MAX_ENVELOPE + 1)); // and never ends
  const [response] = await once(call, 'response');
  assert.equal(response.statusCode, 413);
});

test('a body that never ends is 504', async (t) => {
  const url = await mailbox(t, { answerMs: 20 });
  await listen(t, url);
  const call = request(url + PATH, { method: 'POST' });
  t.after(() => call.destroy());
  call.write('x');
  const [response] = await once(call, 'response');
  assert.equal(response.statusCode, 504);
});

test('bodies that wait together have a limit, and free it when they end', async () => {
  const room = new Topic({ now: () => 0, answerMs: 20, listeners: () => [{ send() {} }] });
  const post = (i) => room.request({ method: 'POST', headers: {}, source: `${i}`, body: [new Uint8Array(MAX_ENVELOPE)].values() });
  const statuses = async (from) => (await Promise.all(Array.from({ length: 400 }, (_, i) => post(from + i)))).map(({ status }) => status);
  const first = await statuses(0);
  assert.ok(first.includes(429) && first.includes(504));
  assert.equal((await post(1000)).status, 504);
});

test('the listener too many replaces the oldest', async (t) => {
  const url = await mailbox(t);
  const oldest = await listen(t, url);
  const closed = once(oldest, 'close');
  const names = [];
  for (let i = 1; i <= 32; i++) await listen(t, url, () => names.push(i));
  assert.equal((await closed)[0].code, REPLACED);
  const socket = await listen(t, url, answer('last'));
  assert.equal(await (await send(url)).text(), 'last');
  assert.equal(names.includes(1), false);
  socket.close();
});

for (const [name, head, reply] of [
  ['a ping gets a pong', '898201020304' + '6063', '8a026161'],
  ['a close is answered', '8882000000' + '0003e8', '880203e8'],
  ['a frame without a mask closes', '820161', '88'],
  ['a fragment closes', '02810000000061', '88'],
  ['a long control frame closes', '89fe00c8', '88'],
  ['a compressed frame closes', 'c281000000' + '0061', '88'],
]) {
  test(`frame: ${name}`, async (t) => {
    const got = await rawListener(t, await mailbox(t), head);
    assert.equal(got.subarray(0, reply.length / 2).toString('hex'), reply);
    if (reply === '88') assert.equal(got.readUInt16BE(2), 1002);
  });
}

test('a frame too long closes before it arrives', async (t) => {
  const length = (16 + MAX_ENVELOPE + 1).toString(16).padStart(16, '0');
  const got = await rawListener(t, await mailbox(t), `82ff${length}`);
  assert.equal(got.readUInt16BE(2), 1009);
});

test('limits: one address at one topic, and Retry-After', async (t) => {
  let now = 0;
  const url = await mailbox(t, { now: () => now });
  for (let i = 0; i < PER_MINUTE.sourceAndTopic; i++) assert.equal((await send(url)).status, 404);
  now = 20_000;
  const refused = await send(url);
  assert.equal(refused.status, 429);
  assert.equal(refused.headers.get('retry-after'), '40');
  now = 60_000;
  assert.equal((await send(url)).status, 404);
});

test('limits: one address at all topics', async (t) => {
  const url = await mailbox(t);
  const other = (i) => fetch(`${url}/v1/${i.toString(16).padStart(32, '0')}`, { method: 'POST', body: 'x' });
  for (let i = 0; i < PER_MINUTE.source; i++) assert.equal((await other(i)).status, 404);
  assert.equal((await other(999)).status, 429);
});

test('limits: one topic from all addresses, listeners included', async () => {
  const room = new Topic({ now: () => 0, listeners: () => [] });
  const post = (source) => room.request({ method: 'POST', headers: {}, source, body: [].values() });
  assert.equal((await room.request({ method: 'GET', headers: { ...LISTEN, upgrade: 'websocket' }, topic, source: 'host' })).status, 101);
  for (let i = 1; i < PER_MINUTE.topic; i++) assert.equal((await post(`${i}`)).status, 404);
  assert.equal((await post('new')).status, 429);
});

test('limits: a refused request counts for nobody', () => {
  const limits = new Limits(() => 0);
  assert.equal(limits.take(['a', 1], ['all', 2]), 0);
  assert.equal(limits.take(['a', 1], ['all', 2]), 60);
  assert.equal(limits.take(['b', 1], ['all', 2]), 0);
});

test('an IPv6 address counts with its /64', () => {
  for (const [ip, source] of [
    ['192.0.2.7', '192.0.2.7'],
    ['::ffff:192.0.2.7', '192.0.2.7'],
    ['2001:db8:1:2:3:4:5:6', '2001:db8:1:2::/64'],
    ['2001:DB8:0001:2::9', '2001:db8:1:2::/64'],
    ['2001:db8::1', '2001:db8:0:0::/64'],
    ['::1', '0:0:0:0::/64'],
  ]) assert.equal(sourceOf(ip), source, ip);
});

test('the program says where it listens, takes --answer-ms, and ends with its input', async () => {
  const child = spawn(process.execPath, [fileURLToPath(new URL('node.mjs', import.meta.url)), '--port', '0', '--answer-ms', '1'], { stdio: ['pipe', 'pipe', 'inherit'] });
  const ended = once(child, 'exit');
  const [line] = await once(child.stdout.setEncoding('utf8'), 'data');
  assert.match(line, /^listening on http:\/\/127\.0\.0\.1:\d+\n$/);
  assert.equal((await send(line.slice('listening on '.length).trim())).status, 404);
  child.stdin.end();
  assert.deepEqual(await ended, [0, null]);
});

// The Worker with small stand-ins for the platform. The real one also hibernates, and drops what a class keeps in memory
function platform(t) {
  class Socket {
    readyState = 1;
    sent = [];
    send(bytes) {
      this.sent.push(bytes);
      this.onSend?.(bytes);
    }
    close(code) {
      this.readyState = 2;
      this.code = code;
    }
    serializeAttachment(value) {
      this.attachment = value;
    }
    deserializeAttachment() {
      return this.attachment;
    }
  }
  const saved = { Response: globalThis.Response, WebSocketPair: globalThis.WebSocketPair };
  t.after(() => Object.assign(globalThis, saved));
  globalThis.WebSocketPair = class {
    0 = new Socket();
    1 = new Socket();
  };
  globalThis.Response = class extends saved.Response { // Node's refuses 101
    constructor(body, { status, ...rest }) {
      super(body, { ...rest, status: status === 101 ? 200 : status });
      Object.defineProperty(this, 'status', { value: status });
    }
  };
  const objects = new Map();
  const sockets = new Map();
  const wake = (id) => {
    if (!sockets.has(id)) sockets.set(id, []);
    objects.set(id, new MailboxTopic({ getWebSockets: () => [...sockets.get(id)].reverse(), acceptWebSocket: (socket) => sockets.get(id).push(socket) }));
  };
  const allowed = { success: true };
  const keys = [];
  const env = {
    PER_SOURCE: { limit: async ({ key }) => keys.push(key) && allowed },
    TOPICS: { idFromName: (name) => name, get: (id) => (objects.has(id) || wake(id), objects.get(id)) },
  };
  const call = (method, headers = {}, body, path = PATH) =>
    worker.fetch(new Request(`https://mailbox.test${path}`, { method, headers: { 'CF-Connecting-IP': '2001:db8::1', ...headers }, body, duplex: 'half' }), env);
  return { call, allowed, keys, objects, sockets: () => sockets.get(topic), hibernate: () => wake(topic) };
}
const UPGRADE = { ...LISTEN, upgrade: 'websocket' };

test('worker: passes a request on, also after hibernation', async (t) => {
  const { call, sockets, hibernate, objects } = platform(t);
  assert.equal((await call('GET', UPGRADE)).status, 101);
  hibernate();
  const [socket] = sockets();
  socket.onSend = ({ buffer, byteOffset }) => objects.get(topic).webSocketMessage(socket, Uint8Array.of(...new Uint8Array(buffer, byteOffset, 16), 111, 107).buffer);
  const response = await call('POST', {}, 'request');
  assert.equal(response.status, 200);
  assert.equal(await response.text(), 'ok');
});

test('worker: replaces the oldest, also after hibernation', async (t) => {
  const { call, sockets, hibernate } = platform(t);
  for (let i = 0; i < 32; i++) {
    assert.equal((await call('GET', UPGRADE)).status, 101);
    hibernate();
  }
  assert.equal((await call('GET', UPGRADE)).status, 101);
  assert.deepEqual(sockets().map((socket) => socket.code), [REPLACED, ...Array(32).fill(undefined)]);
});

test('worker: refuses before an object is asked', async (t) => {
  const { call, allowed, objects } = platform(t);
  assert.equal((await call('POST', {}, 'x', `${PATH}?x`)).status, 404);
  assert.equal((await call('POST', { origin: 'https://example.com' }, 'x')).status, 403);
  allowed.success = false;
  const refused = await call('POST', {}, 'x');
  assert.equal(refused.status, 429);
  assert.equal(refused.headers.get('retry-after'), '60');
  assert.equal(objects.size, 0);
});

test('worker: counts the address that the platform saw, not one the sender writes', async (t) => {
  const { call, keys } = platform(t);
  for (let i = 0; i < 60; i++) assert.equal((await call('POST', { 'x-mailbox-source': `${i}` }, 'x')).status, 404);
  assert.equal((await call('POST', { 'x-mailbox-source': 'other' }, 'x')).status, 429);
  assert.equal(new Set(keys).size, 1);
});

test('worker: refuses a wrong secret and a body that is too long', async (t) => {
  const { call } = platform(t);
  assert.equal((await call('GET', { ...UPGRADE, authorization: `Bearer ${'0'.repeat(64)}` })).status, 401);
  assert.equal((await call('GET', LISTEN)).status, 426);
  assert.equal((await call('POST', {}, new Uint8Array(MAX_ENVELOPE + 1))).status, 413);
  assert.equal((await call('POST')).status, 404);
});
