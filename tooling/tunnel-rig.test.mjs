import assert from 'node:assert/strict';
import { createSocket } from 'node:dgram';
import { once } from 'node:events';
import { createServer } from 'node:http';
import { test } from 'node:test';
import { judgeList, openDevice, openSecret, publicOf, readList, recoveryCheck, recoveryKey, sealDevice, topicOf } from './account-format.mjs';
import { awaySettings, certificateIn, clientCertificate, isTunnelPacket, portProblems, readyAccount, savedHost, startIntroducer, tunnelProblems } from './tunnel-rig.mjs';

const hex = (text) => Buffer.from(text, 'hex');
const PEM = '-----BEGIN CERTIFICATE-----\nAAEC\nAwQF\n-----END CERTIFICATE-----\n';
const INI = [
  '[General]', `certificate="@ByteArray(${PEM.replaceAll('\n', '\\n')})"`, 'key=K', '', '[hosts]',
  '1\\localaddress=192.0.2.1', '1\\localport=47989', '1\\manualport=47989', '1\\srvcert="@ByteArray(-----BEGIN CERTIFICATE-----\\nBBBB\\n-----END CERTIFICATE-----\\n)"',
  '1\\uuid=0A-1B', 'size=1', '',
].join('\n');

// Every "random" value another one, always the same
function counter() {
  let next = 0;
  return (length) => Buffer.alloc(length, ++next);
}
const account = () => readyAccount({ hostCertificate: 'AAEC', clientCertificate: 'AwQF', random: counter() });

test('certificateIn reads PEM and what Qt makes of it', () => {
  assert.equal(certificateIn(PEM), 'AAECAwQF');
  assert.equal(certificateIn(PEM.replaceAll('\n', '\\n')), 'AAECAwQF');
});

test('certificateIn refuses a text without one', () => {
  assert.throws(() => certificateIn('key=K'), /no certificate/);
});

test('clientCertificate takes the client\'s own, not its host\'s', () => {
  const [head, ...rest] = INI.split('\n[hosts]');
  assert.equal(clientCertificate(`[hosts]${rest[0]}${head}`), 'AAECAwQF');
});

test('readyAccount signs one list that both sides accept', () => {
  const { host, client } = account();
  assert.equal(host.list, client.list);
  const list = Buffer.from(host.list, 'base64');
  assert.equal(judgeList({ key: readList(list).key, list: null }, list, hex(client.signature)), 'accepted');
});

test('readyAccount gives each side its own entry', () => {
  const { host, client } = account();
  const { devices } = readList(Buffer.from(host.list, 'base64'));
  const keys = [host.private_key, client.device].map((key) => publicOf('x25519', hex(key)).toString('hex'));
  assert.deepEqual(devices.map(({ kind, key }) => [kind, key]), [['host', keys[0]], ['client', keys[1]]]);
  assert.equal(devices[0].topic, topicOf(hex(host.address_secret)));
});

test('readyAccount seals secrets that each side can open', () => {
  const { host, client } = account();
  const { devices, recovery_check: check } = readList(Buffer.from(host.list, 'base64'));
  assert.equal(recoveryCheck(openSecret('host-recovery', hex(host.private_key), hex(devices[0].recovery))), check);
  assert.equal(openSecret('seed', hex(client.device), hex(devices[1].seed)).toString('hex'), client.seed);
  assert.equal(recoveryCheck(recoveryKey(hex(client.seed))), check);
});

test('awaySettings closes every address and adds the account', () => {
  const ini = awaySettings(INI, { list: 'a"\\b' });
  assert.deepEqual(ini.match(/port=.*/g), ['port=1', 'port=1']);
  assert.match(ini, /^\[General\]\naccount=/);
  assert.deepEqual(JSON.parse(JSON.parse(/^account=(.*)$/m.exec(ini)[1])), { list: 'a"\\b' });
});

test('awaySettings leaves the account of a client that has one', () => {
  assert.doesNotMatch(awaySettings(INI), /account=/);
});

test('awaySettings refuses settings without a host', () => {
  assert.throws(() => awaySettings('[General]\nkey=K\n'), /no host/);
});

test('savedHost names the first host', () => {
  assert.equal(savedHost(INI), '0A-1B');
  assert.equal(savedHost(INI.replaceAll('\n', '\r\n')), '0A-1B');
});

test('isTunnelPacket knows the lanes and the sizes', () => {
  const packet = (lane, length) => Buffer.alloc(length, lane);
  assert.deepEqual([packet(0x11, 26), packet(0x15, 1526)].map(isTunnelPacket), [true, true]);
  assert.deepEqual([packet(0x10, 26), packet(0x16, 26), packet(0x11, 25), packet(0x11, 1527), Buffer.from('GET /serverinfo HTTP/1.1\r\n\r\n')].map(isTunnelPacket), [false, false, false, false, false]);
});

const GOOD = {
  record: { path: 'tunnel' }, encrypted: true, introducer: { tunnels: [{}], strange: 0 },
  connections: [{ event: 'connected', address: '127.0.0.1' }, { event: 'connected', address: '127.0.0.2' }, { event: 'ended', address: '' }],
};
test('tunnelProblems accepts a stream through the tunnel', () => {
  assert.deepEqual(tunnelProblems(GOOD), []);
});
for (const [what, change] of Object.entries({
  'a client that recorded another path': { record: { path: 'local' } },
  'a stream in the clear': { encrypted: false },
  'a host that recorded a direct connection': { connections: GOOD.connections.slice(0, 1) },
  'a host without a record': { connections: [] },
  'a run without a tunnel': { introducer: { tunnels: [], strange: 0 } },
  'packets in the clear': { introducer: { tunnels: [{}], strange: 3 } },
})) {
  test(`tunnelProblems rejects ${what}`, () => {
    assert.equal(tunnelProblems({ ...GOOD, ...change }).length, 1);
  });
}
test('tunnelProblems asks nothing of the host when no middle tells the two apart', () => {
  assert.deepEqual(tunnelProblems({ ...GOOD, introducer: undefined, connections: [] }), []);
});

async function udp(t) {
  const socket = createSocket('udp4').on('error', () => {});
  t.after(() => socket.close());
  socket.bind(0, '127.0.0.1');
  await once(socket, 'listening');
  return socket;
}
async function httpServer(t, answer) {
  const server = createServer(async (request, response) => {
    const { status = 200, body } = await answer(Buffer.concat(await request.toArray()), request);
    response.writeHead(status).end(body);
  });
  t.after(() => server.close());
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  return server.address().port;
}

// A mailbox with one host behind it, which answers with its candidate
async function introduced(t, answerOf) {
  const { host, client } = account();
  const [hostKey, clientKey] = [hex(host.private_key), hex(client.device)];
  const rung = [];
  const port = await httpServer(t, (envelope) => {
    const { sender, text } = openDevice(hostKey, envelope);
    rung.push(JSON.parse(text));
    return { body: sealDevice({ from: hostKey, to: hex(sender), nonce: Buffer.alloc(12), text: JSON.stringify(answerOf(rung.at(-1))) }) };
  });
  const introducer = await startIntroducer({ mailbox: `http://127.0.0.1:${port}` });
  t.after(introducer.close);
  introducer.hostKey = hostKey;
  const ring = async (message) => {
    const body = sealDevice({ from: clientKey, to: publicOf('x25519', hostKey), nonce: Buffer.alloc(12, 1), text: JSON.stringify(message) });
    const answer = await fetch(`${introducer.url}/v1/topic`, { method: 'POST', body });
    return JSON.parse(openDevice(clientKey, Buffer.from(await answer.arrayBuffer())).text);
  };
  return { introducer, ring, rung };
}

test('the introducer stands in the middle of a tunnel', { timeout: 30_000 }, async (t) => {
  const [client, host] = [await udp(t), await udp(t)];
  const candidate = (socket) => [{ ip: '127.0.0.1', port: socket.address().port }];
  const { introducer, ring, rung } = await introduced(t, () => ({ code: 'ring_ok', tunnel: { key: 'h', candidates: candidate(host) } }));
  const { tunnel } = await ring({ type: 'ring', tunnel: { key: 'c', candidates: candidate(client), ports: { http: 5 } } });
  assert.deepEqual([rung[0].tunnel.key, tunnel.key], ['c', 'h']);
  assert.deepEqual(introducer.tunnels, [{ http: 5 }]);

  const send = async (from, [{ ip, port }], to, data) => {
    const arrives = once(to, 'message');
    from.send(data, port, ip);
    const [bytes, { address, port: source }] = await arrives;
    return { bytes, from: [{ ip: address, port: source }] };
  };
  const packet = Buffer.alloc(26, 0x15);
  const atClient = await send(host, rung[0].tunnel.candidates, client, packet);
  assert.deepEqual(atClient, { bytes: packet, from: tunnel.candidates });
  const atHost = await send(client, tunnel.candidates, host, Buffer.from('in the clear'));
  assert.deepEqual(atHost.from, rung[0].tunnel.candidates);
  assert.equal(introducer.strange, 1);
  assert.equal(introducer.proxy.udpFromHost.length, 1);
});

test('the introducer passes a message without a tunnel on as it is', { timeout: 30_000 }, async (t) => {
  const { introducer, ring, rung } = await introduced(t, () => ({ code: 'ring_ok', addresses: [] }));
  assert.deepEqual(await ring({ type: 'ring' }), { code: 'ring_ok', addresses: [] });
  assert.deepEqual(rung, [{ type: 'ring' }]);
  assert.deepEqual(introducer.tunnels, []);
});

test('the introducer takes no connection during an outage', { timeout: 30_000 }, async (t) => {
  const { introducer, ring, rung } = await introduced(t, () => ({ code: 'ring_ok' }));
  const { promise: over, resolve: end } = Promise.withResolvers();
  const outage = introducer.outage(0, over);
  await assert.rejects(ring({ type: 'ring' }), ({ cause }) => cause.code === 'ECONNREFUSED');
  assert.deepEqual(rung, []);
  end();
  await outage;
  assert.deepEqual(await ring({ type: 'ring' }), { code: 'ring_ok' });
});

test('the introducer counts no tunnel that the host refused', { timeout: 30_000 }, async (t) => {
  const { introducer, ring } = await introduced(t, () => ({ code: 'ring_ok' }));
  await ring({ type: 'ring', tunnel: { key: 'c', candidates: [{ ip: '127.0.0.1', port: 9 }], ports: {} } });
  assert.deepEqual(introducer.tunnels, []);
});

const REFUSED = '<root status_message="This computer does not pair over the internet."/>';
const ports = async (t, answer) => {
  const port = await httpServer(t, (body, request) => ({ body: answer(request) }));
  return { http: port, https: port, rtsp: port };
};
test('portProblems accepts ports that refuse to pair and have no web page', { timeout: 30_000 }, async (t) => {
  assert.deepEqual(await portProblems(await ports(t, () => REFUSED), { auth: 'a:b', certificate: PEM }), []);
});
test('portProblems reports a web page', { timeout: 30_000 }, async (t) => {
  const page = await ports(t, ({ url }) => (url.startsWith('/api') ? '{"named_certs":[]}' : REFUSED));
  assert.equal((await portProblems(page, { auth: 'a:b', certificate: PEM })).length, 3);
});
test('portProblems reports a host that pairs', { timeout: 30_000 }, async (t) => {
  assert.equal((await portProblems(await ports(t, () => '<root status_code="200"/>'), { auth: 'a:b', certificate: PEM })).length, 1);
});
