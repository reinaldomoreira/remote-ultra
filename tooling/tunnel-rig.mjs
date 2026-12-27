// What the tests of the tunnel share (tunnel/, docs/account-format.md, section 11): an account that both programs find ready,
// and a mailbox that puts bad-network.mjs in the middle of each tunnel that it introduces. For e2e-stream.mjs --tunnel,
// e2e-sessions.mjs reconnect --tunnel, e2e-account.mjs, e2e-android.mjs --tunnel and latency.mjs --compare-tunnel.
// Everything stays on this machine: with a mailbox on 127.0.0.1 the programs use only loopback addresses for a tunnel and
// ask no server for them. The host listens on 127.0.0.1 alone and the client knows it at a port where nobody listens, so only
// a tunnel can carry the stream. The host sees 127.0.0.2, the middle, as the other end: that is how its record tells.
import { createHash, randomBytes } from 'node:crypto';
import { once } from 'node:events';
import { createServer, request } from 'node:http';
import { request as requestTls } from 'node:https';
import { isIPv4 } from 'node:net';
import { setTimeout as sleep } from 'node:timers/promises';
import { openBetween, parse, publicOf, recoveryCheck, recoveryKey, sealBetween, sealSecret, signList, topicOf } from './account-format.mjs';
import { LISTEN, startProxy } from './bad-network.mjs';

const CLOSED_PORT = 1;
const LANES = [0x11, 0x15];
const PACKET_BYTES = [26, 1526];

// The first certificate in a text, PEM as it is or as Qt writes it to a settings file, in base64
export function certificateIn(text) {
  const found = /-----BEGIN CERTIFICATE-----([\s\S]+?)-----END CERTIFICATE-----/.exec(text);
  if (!found) throw new Error('there is no certificate');
  return found[1].replaceAll('\\n', '').replace(/\s/g, '');
}
// The client's own, not the one of its host
export const clientCertificate = (ini) => certificateIn(/^certificate=.*$/m.exec(ini)?.[0] ?? '');

// An account of one host and one client, as each of them saves it. The certificates are in base64.
export function readyAccount({ hostCertificate, clientCertificate: certificate, random = randomBytes }) {
  const [accountKey, hostKey, clientKey, addressSecret] = Array.from({ length: 4 }, () => random(32));
  const seed = random(16);
  const recovery = recoveryKey(seed);
  const hex = (bytes) => bytes.toString('hex');
  const [host, client] = [hostKey, clientKey].map((key) => publicOf('x25519', key));
  const { list, signature } = signList({
    version: 1,
    recovery_check: recoveryCheck(recovery),
    devices: [
      {
        kind: 'host', name: 'tunnel-host', certificate: hostCertificate, key: hex(host), topic: topicOf(addressSecret),
        recovery: hex(sealSecret('host-recovery', { secret: recovery, to: host, ephemeral: random(32) })),
      },
      { kind: 'client', name: 'tunnel-client', certificate, key: hex(client), seed: hex(sealSecret('seed', { secret: seed, to: client, ephemeral: random(32) })) },
    ],
    removed: [],
    links: [],
  }, accountKey);
  const signed = { list: list.toString('base64'), signature: hex(signature) };
  return {
    // account.json beside the host's state. Not `applied`: then the host pairs the client when it starts
    host: { private_key: hex(hostKey), address_secret: hex(addressSecret), ...signed, applied: false },
    // `account` in the settings of the desktop client, a file of its own on Android
    client: { device: hex(clientKey), seed: hex(seed), ...signed, confirmed: {}, leaving: [], merged: [], sheet_unsaved: false, notices: [] },
  };
}

// The settings of a paired client that has this account, if it is given, and no address where its hosts answer
export function awaySettings(ini, account) {
  const away = ini.replace(/^(\d+\\(?:local|remote|manual|ipv6)port=).*$/gm, `$1${CLOSED_PORT}`);
  if (away === ini) throw new Error('the client saved no host');
  return account ? away.replace(/^\[General\](\r?\n)/m, (line, end) => `${line}account=${JSON.stringify(JSON.stringify(account))}${end}`) : away;
}

// The id of the first host that a client saved, which names it wherever it is
export function savedHost(ini) {
  const [, id] = /^1\\uuid="?([^"\r\n]+)"?\r?$/m.exec(ini) ?? [];
  if (!id) throw new Error('the client saved no host');
  return id;
}

// REMOTE_ULTRA_TUNNEL, with which a window opens the tunnel at once that the main window already has: the computers in it, by
// the SHA-256 of their certificates
export const tunnelVariable = (certificate) => createHash('sha256').update(Buffer.from(certificate, 'base64')).digest('hex');

export const isTunnelPacket = (data) => data.length >= PACKET_BYTES[0] && data.length <= PACKET_BYTES[1] && data[0] >= LANES[0] && data[0] <= LANES[1];

// Puts other candidates into a message from `sender` to `receiver`. Null for one without a tunnel, or that can't be read.
// hostKey: the private key of the host, which reads and writes both directions. `change(tunnel)` gives the new candidates.
async function rewrite(envelope, hostKey, receiver, change) {
  let opened;
  try {
    opened = openBetween({ mine: hostKey, receiver }, envelope);
  } catch {
    return null; // of somebody else, or of another kind
  }
  const message = parse(opened.text);
  if (!message.tunnel) return null;
  message.tunnel.candidates = await change(message.tunnel);
  const sender = Buffer.from(opened.sender, 'hex');
  return sealBetween({ mine: hostKey, sender, receiver, nonce: randomBytes(12), text: JSON.stringify(message) });
}

// A mailbox for the client that stands before the one of the host. `network`: what startProxy takes. `listen`: see its relay.
// In the result `hostKey` must be set once the host is in the account. `tunnels` has the client's local ports of each tunnel
// that the host answered, `strange` counts what went through them and is no packet of a tunnel. `outage(ms)` takes the client's
// internet away, its tunnels and the mailbox, and returns once it is back.
export async function startIntroducer({ mailbox, network = {}, listen }) {
  const proxy = await startProxy({ ...network, tcp: [], udp: [] });
  const introducer = { proxy, hostKey: undefined, tunnels: [], strange: 0 };
  let closed = false;
  const seen = (data) => { introducer.strange += !isTunnelPacket(data); };

  const post = async (url, envelope) => {
    const { hostKey } = introducer;
    let relay;
    const changed = hostKey && await rewrite(envelope, hostKey, publicOf('x25519', hostKey), async ({ candidates, ports }) => {
      const own = candidates.find(({ ip }) => isIPv4(ip));
      if (!own) throw new Error(`the client has no IPv4 candidate: ${JSON.stringify(candidates)}`);
      relay = { ...await proxy.relay({ address: own.ip, port: own.port }, { listen, seen }), ports };
      return [{ ip: LISTEN, port: relay.forHost }];
    });
    const answer = await fetch(`${mailbox}${url}`, { method: 'POST', body: changed || envelope, signal: AbortSignal.timeout(30_000) });
    const body = Buffer.from(await answer.arrayBuffer());
    const wait = answer.headers.get('retry-after');
    const back = relay && answer.status === 200 && await rewrite(body, hostKey, envelope.subarray(1, 33), async () => {
      introducer.tunnels.push(relay.ports);
      return [{ ip: LISTEN, port: relay.forClient }];
    });
    return { status: answer.status, headers: wait ? { 'Retry-After': wait } : {}, body: back || body };
  };

  const server = createServer(async (incoming, response) => {
    try {
      const { status, headers, body } = await post(incoming.url, Buffer.concat(await incoming.toArray()));
      response.writeHead(status, headers).end(body);
    } catch (error) {
      console.error('introducer:', error.message);
      response.writeHead(502).end();
    }
  });
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  const { port } = server.address();
  return Object.assign(introducer, {
    url: `http://127.0.0.1:${port}`,
    async outage(ms, over = sleep(ms)) {
      proxy.outage(ms);
      // Not only without an answer: a client that could send its request must take it for one that arrived
      server.close();
      server.closeAllConnections();
      await over;
      if (closed) return;
      server.listen(port, '127.0.0.1');
      await once(server, 'listening');
    },
    close() {
      closed = true;
      server.close();
      server.closeAllConnections();
      proxy.close();
    },
  });
}

// The mailbox of a test, and the way between the two programs unless `direct`. `hostUrl` and `clientUrl`: what each gets as
// REMOTE_ULTRA_MAILBOX.
export async function startRig({ network, listen, direct = false } = {}) {
  const { startMailbox } = await import('../mailbox/node.mjs'); // here: a stream without a tunnel runs where only tooling/ is
  const { server, url } = await startMailbox();
  const introducer = direct ? undefined : await startIntroducer({ mailbox: url, network, listen });
  return {
    introducer,
    hostUrl: url,
    clientUrl: introducer?.url ?? url,
    close() {
      introducer?.close();
      server.close();
      server.closeAllConnections();
    },
  };
}

// The body of an answer over HTTP or HTTPS, or '' for none
const read = (send, port, path, options = {}) => new Promise((done) => {
  const asking = send({ host: '127.0.0.1', port, path, timeout: 5000, rejectUnauthorized: false, ...options }, (response) => {
    let text = '';
    response.on('data', (part) => { text += part; });
    response.on('end', () => done(text));
    response.on('error', () => done(''));
  });
  asking.on('timeout', () => asking.destroy());
  asking.on('error', () => done(''));
  asking.end();
});

const CLIENTS = '/api/clients/list'; // of the web page, whose answer has `named_certs`

// What a program on the client's computer gets at the tunnel's local ports and should not, as messages. `auth`: the login of
// the host's web page, `certificate`: any client's, in PEM.
export async function portProblems(ports, { auth, certificate }) {
  const out = [];
  for (const name of ['http', 'https', 'rtsp']) {
    for (const send of [request, requestTls]) {
      if ((await read(send, ports[name], CLIENTS, { auth })).includes('named_certs')) out.push(`the web page answers at the tunnel's port for ${name}`);
    }
  }
  const query = new URLSearchParams({
    uniqueid: '0123456789ABCDEF', uuid: randomBytes(16).toString('hex'), devicename: 'roth', updateState: '1',
    phrase: 'getservercert', salt: randomBytes(16).toString('hex'), clientcert: Buffer.from(certificate).toString('hex'),
  });
  const answer = await read(request, ports.http, `/pair?${query}`);
  if (!answer.includes('does not pair over the internet')) out.push(`the host does not refuse to pair through the tunnel: ${answer || 'no answer'}`);
  return out;
}

// Why a stream was not one through the tunnel, as messages. record: the last line of the client's network-report.jsonl;
// connections: the host's record; introducer: null for a tunnel without the middle, where the host's record can't tell.
export function tunnelProblems({ record, connections, encrypted, introducer }) {
  const out = [];
  if (record && record.path !== 'tunnel') out.push(`the client recorded the path "${record.path}"`);
  if (!encrypted) out.push('the stream was not encrypted');
  if (!introducer) return out;
  const { address } = connections.findLast(({ event }) => event === 'connected') ?? {};
  if (!address?.startsWith(LISTEN)) out.push(`the host recorded a connection from ${address}`);
  if (!introducer.tunnels.length) out.push('the host answered no request for a tunnel');
  if (introducer.strange) out.push(`${introducer.strange} packets on the way are not the tunnel's`);
  return out;
}

export const lastRecord = (text) => JSON.parse(text.trim().split('\n').at(-1));
