// The mailbox on plain Node, for tests only: it listens on 127.0.0.1, without TLS.
//   node mailbox/node.mjs --port 0 [--answer-ms 200]
// Prints `listening on http://127.0.0.1:<port>` and runs until its input closes.
import { createHash } from 'node:crypto';
import { once } from 'node:events';
import { ServerResponse, createServer } from 'node:http';
import { fileURLToPath } from 'node:url';
import { parseArgs } from 'node:util';
import { Limits, MAX_ENVELOPE, PER_MINUTE, Topic, route, sourceOf } from './mailbox.mjs';

const MAX_FRAME = 16 + MAX_ENVELOPE;
const [BINARY, CLOSE, PING, PONG] = [2, 8, 9, 10];

function frame(opcode, bytes) {
  const { length } = bytes;
  const head = Buffer.alloc(length < 126 ? 2 : length < 65536 ? 4 : 10);
  head[0] = 0x80 | opcode;
  head[1] = length < 126 ? length : length < 65536 ? 126 : 127;
  if (head.length === 4) head.writeUInt16BE(length, 2);
  if (head.length === 10) head.writeBigUInt64BE(BigInt(length), 2);
  return Buffer.concat([head, bytes]);
}

// The server's side of RFC 6455, as far as our programs use it: a message in several fragments is refused
class Listener {
  #socket;
  #buffer = Buffer.alloc(0);
  #events;
  #closed = false;
  constructor(socket, head, events) {
    this.#socket = socket;
    this.#events = events;
    socket.unshift(head); // read later, when the caller knows this listener
    socket.on('data', (bytes) => this.#receive(bytes)).on('close', () => this.#gone());
    socket.on('end', () => this.#end(Buffer.alloc(0)));
  }
  send(bytes) {
    this.#socket.write(frame(BINARY, bytes));
  }
  get bufferedAmount() {
    return this.#socket.writableLength;
  }
  close(code, reason) {
    this.#end(Buffer.concat([Buffer.of(code >> 8, code & 255), Buffer.from(reason)]));
  }
  #end(payload) {
    if (this.#closed) return;
    this.#gone();
    this.#socket.end(frame(CLOSE, payload));
    setTimeout(() => this.#socket.destroy(), 1000).unref(); // the other side may never close
  }
  #gone() {
    this.#closed = true;
    this.#buffer = Buffer.alloc(0);
    this.#events.gone(this);
  }
  #receive(bytes) {
    if (this.#closed) return;
    this.#buffer = Buffer.concat([this.#buffer, bytes]);
    while (!this.#closed && this.#next());
  }
  // Takes one frame from the buffer; false when it isn't complete yet
  #next() {
    const buffer = this.#buffer;
    if (buffer.length < 2) return false;
    const opcode = buffer[0] & 15;
    const short = buffer[1] & 127;
    if (!(buffer[0] & 0x80) || opcode === 0) return this.close(1002, 'fragments are not supported');
    if (buffer[0] & 0x70 || !(buffer[1] & 0x80) || ![1, BINARY, CLOSE, PING, PONG].includes(opcode) || (opcode >= CLOSE && short > 125)) return this.close(1002, 'wrong frame');
    const start = short < 126 ? 2 : short === 126 ? 4 : 10;
    if (buffer.length < start) return false;
    const length = short < 126 ? short : short === 126 ? buffer.readUInt16BE(2) : Number(buffer.readBigUInt64BE(2));
    if (length > MAX_FRAME) return this.close(1009, 'too long');
    const end = start + 4 + length;
    if (buffer.length < end) return false;
    const mask = buffer.subarray(start, start + 4);
    const payload = Buffer.from(buffer.subarray(start + 4, end));
    for (let i = 0; i < length; i++) payload[i] ^= mask[i & 3];
    this.#buffer = buffer.subarray(end);
    if (opcode === PING) this.#socket.write(frame(PONG, payload));
    else if (opcode === CLOSE) this.#end(payload.subarray(0, 2));
    else if (opcode !== PONG) this.#events.message(this, opcode === BINARY ? payload : payload.toString());
    return true;
  }
}

export async function startMailbox({ port = 0, answerMs, now = () => performance.now() } = {}) {
  const limits = new Limits(now);
  const topics = new Map(); // shortcut: never emptied, for a run of tests; a server that stays up must drop idle ones

  async function handle(request) {
    const { method, headers } = request;
    const { topic, status } = route({ method, path: request.url, headers });
    if (status) return { status };
    const source = sourceOf(request.socket.remoteAddress ?? '');
    const retryAfter = limits.take([source, PER_MINUTE.source]);
    if (retryAfter) return { status: 429, retryAfter };
    if (!topics.has(topic)) {
      const sockets = [];
      topics.set(topic, { sockets, mailbox: new Topic({ listeners: () => [...sockets], now, answerMs }) });
    }
    const entry = topics.get(topic);
    // Without destroyOnReturn a refusal would also destroy the socket that carries the answer
    const body = request.iterator({ destroyOnReturn: false });
    return { ...(await entry.mailbox.request({ method, headers, topic, source, body })), entry };
  }
  function respond(response, { status, retryAfter, body }) {
    response.writeHead(status, retryAfter ? { 'Retry-After': retryAfter } : {}).end(body);
    response.req.resume(); // the rest of a refused body is dropped
  }

  // On a Node without shouldUpgradeCallback, a POST that offers an upgrade would come to 'upgrade' instead
  const websocket = (request) => request.method === 'GET' && request.headers.upgrade?.toLowerCase() === 'websocket';
  const server = createServer({ shouldUpgradeCallback: websocket }, async (request, response) => respond(response, await handle(request)));
  server.on('upgrade', async (request, socket, head) => {
    socket.on('error', () => {});
    const { entry, ...result } = await handle(request);
    if (socket.destroyed || socket.readableEnded) return socket.destroy(); // it left meanwhile
    const key = request.headers['sec-websocket-key'];
    if (result.status !== 101 || !key || request.headers['sec-websocket-version'] !== '13') {
      const response = new ServerResponse(request);
      response.shouldKeepAlive = false;
      response.assignSocket(socket);
      response.on('finish', () => socket.end());
      respond(response, result.status === 101 ? { status: 426 } : result);
      return;
    }
    const accept = createHash('sha1').update(`${key}258EAFA5-E914-47DA-95CA-C5AB0DC85B11`).digest('base64');
    socket.write(`HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: ${accept}\r\n\r\n`);
    const { sockets, mailbox } = entry;
    mailbox.makeRoom();
    const gone = (listener) => sockets.includes(listener) && sockets.splice(sockets.indexOf(listener), 1);
    sockets.push(new Listener(socket, head, { gone, message: (listener, bytes) => mailbox.message(listener, bytes) }));
  });
  server.listen(port, '127.0.0.1');
  await once(server, 'listening');
  return { server, url: `http://127.0.0.1:${server.address().port}` };
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  const { values } = parseArgs({ options: { port: { type: 'string', default: '0' }, 'answer-ms': { type: 'string', default: '10000' } } });
  const { url } = await startMailbox({ port: Number(values.port), answerMs: Number(values['answer-ms']) });
  console.log(`listening on ${url}`);
  process.stdin.on('close', () => process.exit()).on('error', () => process.exit()).resume();
}
