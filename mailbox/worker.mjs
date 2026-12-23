// The mailbox on Cloudflare: one Durable Object per topic, with WebSockets that let it hibernate. README.md: how to publish it.
import { Topic, route, sourceOf } from './mailbox.mjs';

const SOURCE = 'x-mailbox-source'; // set here for the object, over whatever the sender wrote
const respond = ({ status, retryAfter, body }) => new Response(body ?? null, { status, headers: retryAfter ? { 'Retry-After': String(retryAfter) } : {} });
const parts = (request) => {
  const { pathname, search } = new URL(request.url);
  return { method: request.method, path: pathname + search, headers: Object.fromEntries(request.headers) };
};

export default {
  async fetch(request, env) {
    const { topic, status } = route(parts(request));
    if (status) return respond({ status });
    const source = sourceOf(request.headers.get('CF-Connecting-IP') ?? '');
    const { success } = await env.PER_SOURCE.limit({ key: source });
    if (!success) return respond({ status: 429, retryAfter: 60 });
    const passed = new Request(request);
    passed.headers.set(SOURCE, source);
    return env.TOPICS.get(env.TOPICS.idFromName(topic)).fetch(passed);
  },
};

// Its limits start again when it hibernates: keeping them would mean writing addresses to a disk
export class MailboxTopic {
  #ctx;
  #topic;
  constructor(ctx) {
    this.#ctx = ctx;
    this.#topic = new Topic({ listeners: () => this.#listeners(), now: () => Date.now() });
  }

  // The number in the attachment gives their order: the platform promises none
  #listeners() {
    return this.#ctx.getWebSockets().filter((socket) => socket.readyState === 1).sort((a, b) => a.deserializeAttachment() - b.deserializeAttachment());
  }

  async fetch(request) {
    const { method, path, headers } = parts(request);
    const { topic } = route({ method, path, headers });
    const body = (request.body ?? new Blob([]).stream())[Symbol.asyncIterator]();
    const result = await this.#topic.request({ method, headers, topic, source: headers[SOURCE], body });
    if (result.status !== 101) return respond(result);
    this.#topic.makeRoom();
    const { 0: client, 1: server } = new WebSocketPair();
    const newest = this.#listeners().at(-1)?.deserializeAttachment() ?? 0;
    this.#ctx.acceptWebSocket(server);
    server.serializeAttachment(newest + 1);
    return new Response(null, { status: 101, webSocket: client });
  }

  webSocketMessage(socket, message) {
    this.#topic.message(socket, message);
  }
}
