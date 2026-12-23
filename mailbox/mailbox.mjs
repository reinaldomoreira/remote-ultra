// The mailbox of docs/account-format.md, section 7: what node.mjs and worker.mjs share. Only web standards here, no Node.
// It never logs or stores anything: addresses, secrets and messages live in memory while a request waits.
export const MAX_ENVELOPE = 196608;
const MAX_LISTENERS = 32;
export const REPLACED = 4000;
export const PER_MINUTE = { source: 120, sourceAndTopic: 60, topic: 600 };
const TAG = 16;
export const MAX_FRAME = TAG + MAX_ENVELOPE;
const MAX_HELD = 64 * 2 ** 20; // bytes of all waiting requests of one topic: a Durable Object dies at 128 MiB, with all its listeners
const MAX_UNREAD = 2 ** 20; // bytes queued for one listener: a dead or hostile one would collect every request

const hex = (bytes) => Array.from(bytes, (byte) => byte.toString(16).padStart(2, '0')).join('');

export async function topicOf(secret) {
  const label = new TextEncoder().encode('remote-ultra-topic-v1\0');
  const bytes = new Uint8Array([...label, ...secret.match(/../g).map((byte) => parseInt(byte, 16))]);
  return hex(new Uint8Array(await crypto.subtle.digest('SHA-256', bytes)).subarray(0, 16));
}

// What a request is refused with before any limit counts it, or its topic. path: with the query
export function route({ method, path, headers }) {
  const [, topic] = path.match(/^\/v1\/([^/?]+)$/) ?? [];
  if (topic === undefined) return { status: 404 };
  if (method !== 'GET' && method !== 'POST') return { status: 405 };
  if (headers.origin !== undefined) return { status: 403 };
  return /^[0-9a-f]{32}$/.test(topic) ? { topic } : { status: 400 };
}

// Whom a request counts for: an IPv4 address, or the /64 of an IPv6 one
export function sourceOf(ip) {
  const [, v4] = ip.match(/^(?:::ffff:)?(\d+\.\d+\.\d+\.\d+)$/i) ?? [];
  if (v4 || !ip.includes(':')) return v4 ?? ip;
  const [head, tail] = ip.split('::').map((half) => half.split(':').filter(Boolean));
  const groups = tail ? [...head, ...Array(Math.max(0, 8 - head.length - tail.length)).fill('0'), ...tail] : head;
  return `${groups.slice(0, 4).map((group) => parseInt(group, 16).toString(16)).join(':')}::/64`;
}

// Counts requests a minute. now: a clock in ms
export class Limits {
  #now;
  #ends = -Infinity;
  #counts = new Map();
  constructor(now) {
    this.#now = now;
  }
  // rules: [key, most a minute]. Returns 0, or the seconds to wait; a refused request counts for no rule
  take(...rules) {
    const now = this.#now();
    if (now >= this.#ends) {
      this.#ends = now + 60_000;
      this.#counts.clear();
    }
    if (rules.some(([key, most]) => (this.#counts.get(key) ?? 0) >= most)) return Math.ceil((this.#ends - now) / 1000);
    for (const [key] of rules) this.#counts.set(key, (this.#counts.get(key) ?? 0) + 1);
    return 0;
  }
}

const LATE = Symbol('late');
async function within(ms, promise) {
  let timer;
  try {
    return await Promise.race([promise, new Promise((resolve) => (timer = setTimeout(resolve, ms, LATE)))]);
  } finally {
    clearTimeout(timer);
  }
}

// One address. listeners: returns its open WebSockets, oldest first, each with send(bytes), close(code, reason) and bufferedAmount
export class Topic {
  #listeners;
  #answerMs;
  #limits;
  #waiting = new Map(); // tag -> who waits for the answer
  #held = 0;
  constructor({ listeners, now, answerMs = 10_000 }) {
    this.#listeners = listeners;
    this.#answerMs = answerMs;
    this.#limits = new Limits(now);
  }

  // topic: from route(). body: async iterator of bytes. Returns {status, body, retryAfter}; after 101 the caller calls
  // makeRoom() and adds the listener, with nothing in between
  async request({ method, headers, topic, source, body }) {
    const retryAfter = this.#limits.take([source, PER_MINUTE.sourceAndTopic], ['topic', PER_MINUTE.topic]);
    if (retryAfter) return { status: 429, retryAfter };
    if (method === 'POST') return this.#post(headers, body);
    if (headers.upgrade?.toLowerCase() !== 'websocket') return { status: 426 };
    const [, secret] = headers.authorization?.match(/^Bearer ([0-9a-f]{64})$/) ?? [];
    // The time this takes tells nothing: both sides of the comparison are hashes, and the sender knows the right one
    return { status: secret && (await topicOf(secret)) === topic ? 101 : 401 };
  }

  makeRoom() {
    const listeners = this.#listeners();
    for (const old of listeners.slice(0, Math.max(0, listeners.length - MAX_LISTENERS + 1))) old.close(REPLACED, 'replaced');
  }

  // A listener sent something. bytes: a string for a text frame
  message(listener, bytes) {
    if ((bytes.byteLength ?? bytes.length) > MAX_FRAME) listener.close(1009, 'too long');
    else if (typeof bytes !== 'string') this.#waiting.get(hex(new Uint8Array(bytes.slice(0, TAG))))?.(bytes.slice(TAG));
  }

  async #post(headers, body) {
    if (Number(headers['content-length']) > MAX_ENVELOPE) return { status: 413 };
    const tag = crypto.getRandomValues(new Uint8Array(TAG));
    const request = { frame: new Uint8Array(0), length: 0, over: false };
    try {
      // Reading has a deadline of its own, or slow senders would pile up
      const refused = await within(this.#answerMs, this.#read(request, tag, body));
      if (refused === LATE) return { status: 504 };
      if (refused) return refused;
      const answer = new Promise((resolve) => this.#waiting.set(hex(tag), resolve));
      if (!this.#send(request.frame.subarray(0, request.length))) return { status: 404 };
      const first = await within(this.#answerMs, answer);
      return first === LATE ? { status: 504 } : { status: 200, body: first };
    } catch {
      return { status: 400 }; // the sender broke off
    } finally {
      request.over = true;
      this.#waiting.delete(hex(tag));
      this.#held -= request.frame.byteLength;
    }
  }

  async #read(request, tag, body) {
    for (let value = tag; ; ) {
      if (request.length + value.byteLength > MAX_FRAME) return { status: 413 };
      if (!this.#append(request, value)) return { status: 429, retryAfter: Math.ceil(this.#answerMs / 1000) };
      const step = await body.next();
      if (step.done || request.over) return undefined;
      value = step.value;
    }
  }

  // One buffer that grows: a list of parts would cost far more than it holds when they come byte by byte
  #append(request, bytes) {
    const length = request.length + bytes.byteLength;
    if (length > request.frame.byteLength) {
      const size = Math.min(MAX_FRAME, Math.max(1024, 2 * length));
      if (this.#held + size - request.frame.byteLength > MAX_HELD) return false;
      this.#held += size - request.frame.byteLength;
      const frame = new Uint8Array(size);
      frame.set(request.frame.subarray(0, request.length));
      request.frame = frame;
    }
    request.frame.set(bytes, request.length);
    request.length = length;
    return true;
  }

  #send(frame) {
    let sent = 0;
    for (const listener of this.#listeners()) {
      if (listener.bufferedAmount > MAX_UNREAD) continue;
      try {
        listener.send(frame);
        sent++;
      } catch {} // it closed just now
    }
    return sent;
  }
}
