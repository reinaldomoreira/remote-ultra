import assert from 'node:assert/strict';
import { test } from 'node:test';
import { NoWay, askedVideo, endReport, maskedPort, meet, services, startLine } from './e2e-internet.mjs';
import { publicOf } from './account-format.mjs';

const key = (byte) => Buffer.alloc(32, byte);

test('services gives the ports of a host in the order of tunnel::Service', () => {
  assert.deepEqual(services(47989), [47989, 47984, 48010, 47998, 47999, 48000]);
});

test('endReport reads the words of each line', () => {
  assert.deepEqual(endReport('ports 1 2\ncandidates 1.2.3.4:5\nopen 5.6.7.8:9\nended 5\n'), {
    ports: ['1', '2'], candidates: ['1.2.3.4:5'], open: ['5.6.7.8:9'], ended: ['5'],
  });
});

test('endReport gives no candidates when the server gave none', () => {
  assert.deepEqual(endReport('candidates\n').candidates, []);
});

test('endReport waits for the end of a line', () => {
  assert.deepEqual(endReport('ports 1 2\ncandidates 1.2.3'), { ports: ['1', '2'] });
});

test('startLine gives each side what the other one sends with', () => {
  const [client, host] = [key(1), key(2)];
  const of = (role, mine, theirs) => startLine({ role, mine, theirs: publicOf('x25519', theirs), candidates: ['1.2.3.4:5'] }).trim().split(' ');
  const [clientSends, clientReceives, address] = of('client', client, host);
  const [hostSends, hostReceives] = of('host', host, client);
  assert.deepEqual([clientSends, clientReceives, address], [hostReceives, hostSends, '1.2.3.4:5']);
  assert.notEqual(clientSends, hostSends);
});

test('askedVideo takes the last stream of the log', () => {
  const asked = (width, height) => `a=x-nv-video[0].clientViewportWd:${width}\na=x-nv-video[0].clientViewportHt:${height}\na=x-nv-video[0].maxFPS:60\n`;
  assert.equal(askedVideo(asked(1920, 1080) + asked(1280, 720)), '1280x720 at 60 fps');
});

// Both sides with a board in memory, and ends that open at the try `opensAt`
async function bothSides(opensAt, closed) {
  const posted = new Map();
  const waiting = new Map();
  const board = {
    async post(name, text) {
      posted.set(name, text);
      waiting.get(name)?.(text);
    },
    read: async (name) => posted.get(name) ?? new Promise((done) => { waiting.set(name, done); }),
  };
  const lines = { client: [], host: [] };
  const order = [];
  const side = (role, address) => meet({
    role, board, log() {}, closed: role === closed,
    startEnd() {
      let output = `candidates ${address}\n`;
      return {
        report: () => endReport(output),
        start(line) {
          order.push(role);
          lines[role].push(line.trim().split(' '));
          output += lines[role].length === opensAt ? 'open 9.9.9.9:9\n' : 'ended 1\n';
        },
        stop() {},
      };
    },
  });
  const ends = await Promise.allSettled([side('client', '1.1.1.1:1'), side('host', '2.2.2.2:2')]);
  return { ends, lines, order, posted };
}

test('meet gives both ends the same keys and the address of the other', async () => {
  const { ends, lines } = await bothSides(1);
  assert.ok(ends.every(({ status }) => status === 'fulfilled'));
  const [[clientSends, clientReceives, host]] = lines.client;
  assert.deepEqual(lines.host, [[clientReceives, clientSends, '1.1.1.1:1']]);
  assert.equal(host, '2.2.2.2:2');
});

test('meet publishes no key of the tunnel', async () => {
  const { lines, posted } = await bothSides(1);
  const secrets = lines.client[0].slice(0, 2);
  assert.ok(![...posted.values()].some((text) => secrets.some((secret) => text.includes(secret))));
});

test('meet tries again with new keys when there is no way through', async () => {
  const { ends, lines } = await bothSides(2);
  assert.ok(ends.every(({ status }) => status === 'fulfilled'));
  assert.notEqual(lines.client[0][0], lines.client[1][0]);
});

test('meet gives up after four tries', async () => {
  const { ends, lines } = await bothSides(5);
  assert.deepEqual(ends.map(({ reason }) => reason.message), Array(2).fill('the two networks let no tunnel through in 4 tries'));
  assert.equal(lines.host.length, 4);
});

test('meet lets the host send first, then the client', async () => {
  const { order } = await bothSides(2);
  assert.deepEqual(order, ['host', 'client', 'client', 'host']);
});

test('meet tells both sides when the network of one is closed', async () => {
  const { ends, lines } = await bothSides(1, 'client');
  assert.ok(ends.every(({ reason }) => reason instanceof NoWay));
  assert.deepEqual(lines, { client: [], host: [] });
});

test('maskedPort finds the address behind another attribute', () => {
  const head = Buffer.alloc(20);
  assert.equal(maskedPort(Buffer.concat([head, Buffer.from('80220003616263000020000800011234aabbccdd', 'hex')])), 0x1234);
});

test('maskedPort finds nothing in a short answer', () => {
  assert.equal(maskedPort(Buffer.alloc(20)), undefined);
});
