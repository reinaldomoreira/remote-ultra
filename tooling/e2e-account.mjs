// The optional account and invitation links, real parts together on one Linux machine: our host, our client and the mailbox of mailbox/node.mjs.
//   node tooling/e2e-account.mjs --host <sunshine> --client <AppRun> --account-client <account-client>
// --published uses the published server of packaging/brand.json instead, which the programs have built in, and stops after the
// basic part: a new account, the host in it, a stream. Run it by hand only, never in the regular CI.
// On top of e2e-stream.mjs, with its rules and limits, in software. --account-client is moonlight-qt/tests/account_client:
// the client's account without its windows, on the settings that the client itself then streams with. The machine needs an
// address besides 127.0.0.1, which a client never tries for a computer of its account.
import assert from 'node:assert/strict';
import { execFileSync, spawn } from 'node:child_process';
import { X509Certificate } from 'node:crypto';
import { closeSync, existsSync, mkdirSync, openSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { createInterface } from 'node:readline';
import { fileURLToPath } from 'node:url';
import { parseArgs } from 'node:util';
import { inviteKeys, readInvite } from './account-format.mjs';
import { count, sentFrames } from './e2e-sessions.mjs';
import { hostProblems, hostReport, problems, recordProblems, settingsFile, stream, until, videoStats } from './e2e-stream.mjs';
import { awaySettings, lastRecord, portProblems, startRig, tunnelProblems, tunnelVariable } from './tunnel-rig.mjs';

const CODEC = 'H.264';
const FRAMES = 300; // 5 s of a stream
const STREAM = [
  'stream', '--resolution', '1280x720', '--fps', '60', '--display-mode', 'windowed', '--video-codec', CODEC,
  '--video-decoder', 'software', '--audio-on-host', '--no-vsync', '--no-frame-pacing', '--',
];

// The frames in the host's log that it sent in the last second before its last one
export function sentLastSecond(log) {
  const frames = sentFrames(log);
  return new Set(frames.filter(({ time }) => time > frames.at(-1).time - 1000).map(({ seq }) => seq)).size;
}

// A client with an identity of its own. Its account program and its streams share the settings, so they take turns
function newClient({ dir, startIn, gone }, program, name) {
  const home = join(dir, name);
  const settings = join(home, settingsFile(JSON.parse(readFileSync(new URL('../packaging/brand.json', import.meta.url), 'utf8')), process.platform));
  mkdirSync(join(settings, '..'), { recursive: true });
  writeFileSync(join(home, 'portable.dat'), '');
  writeFileSync(settings, '[General]\nrichpresence=false\nmdns=false\n');
  let child;
  const client = {
    home,
    settings,
    env: {}, // for what it starts from now on
    launch: (log, args) => startIn(home, log, args, undefined, client.env),
    async open({ polls = true } = {}) {
      Object.assign(client, { state: undefined, finished: undefined, sheet: undefined });
      const log = openSync(join(dir, `${name}-account.out`), 'a');
      child = spawn(program, { cwd: home, env: { ...process.env, ...client.env }, stdio: ['pipe', 'pipe', log] });
      closeSync(log);
      child.on('error', (error) => { child.failure = error; });
      child.stdin.on('error', () => {}); // it stopped, which every wait notices
      createInterface({ input: child.stdout }).on('line', (line) => Object.assign(client, JSON.parse(line)));
      await client.wait('its account program starts', () => client.state);
      if (polls) client.call('poll');
    },
    wait: (what, check, seconds = 30) => until(`${name}: ${what}`, seconds, () => {
      if (gone(child)) throw new Error(`${name}: its account program stopped (${child.failure?.message ?? child.exitCode ?? child.signalCode}) before: ${what}`);
      return check(client.state);
    }).catch((error) => { throw new Error(`${error.message}; it has ${JSON.stringify(client.state)}`); }),
    call: (...line) => child.stdin.write(`${JSON.stringify(line)}\n`),
    // How a method ended: an empty code if it worked
    async result(...line) {
      client.finished = undefined;
      client.call(...line);
      await client.wait(`${line[0]} ends`, () => client.finished !== undefined);
      return client.finished;
    },
    async run(...line) {
      assert.equal(await client.result(...line), '', `${name}: ${line[0]}`);
    },
    computer: (what, check) => client.wait(what, ({ computers }) => computers.find(check)),
    async close() {
      child.stdin.end();
      await until(`${name}: its account program ends`, 30, () => gone(child));
      assert.equal(child.exitCode, 0, `${name}: how its account program ended`);
    },
    kill: () => child?.kill('SIGKILL'),
  };
  return client;
}

function streamTools({ dir, api, gone, hostLog }) {
  const output = (log) => readFileSync(join(dir, `${log}.out`), 'utf8');
  const end = async (log, launcher) => {
    launcher.kill();
    await until(`${log} ends`, 30, () => gone(launcher));
  };
  const started = () => count(hostLog(), 'New streaming session started');
  const tools = {
    output,
    end,
    // A stream that is well under way, so the client has statistics to report when it ends
    async open({ launch }, log, computer) {
      const before = hostLog().length;
      const launcher = launch(log, [...STREAM, computer, 'Desktop']);
      await until(`the first frame of ${log}`, 60, () => {
        if (gone(launcher)) throw new Error(`${log} stopped before the first frame`);
        return output(log).includes('Received first video packet');
      });
      await until(`the host sends ${FRAMES} frames to ${log}`, 60, () => sentFrames(hostLog().slice(before)).length >= FRAMES);
      assert(!gone(launcher), `${log} stopped during the stream`);
      return launcher;
    },
    // Streams, and checks what e2e-stream.mjs checks
    async stream(client, log, computer) {
      const report = join(client.home, 'network-report.jsonl');
      const before = hostLog().length;
      rmSync(report, { force: true });
      const launcher = await tools.open(client, log, computer);
      const own = () => hostLog().slice(before);
      const sent = { ...hostReport(own()), encoderFound: hostReport(hostLog()).encoderFound };
      const last = sentLastSecond(own());
      await api('POST', 'apps/close', {});
      const stats = await until(`${log} reports its statistics`, 30, () => videoStats(output(log)));
      await until(`${log} records the stream`, 30, () => existsSync(report) && readFileSync(report, 'utf8').endsWith('\n'));
      await end(log, launcher);
      console.log(`${log}:`, { ...sent, ...stats });
      assert.deepEqual([
        ...problems(stats), ...recordProblems(readFileSync(report, 'utf8')), ...hostProblems(sent, last, { codec: CODEC, software: true }),
      ], [], log);
      return { record: lastRecord(readFileSync(report, 'utf8')), encrypted: sent.encrypted };
    },
    // Tries to stream, and must fail for this reason, which the client shows
    async refused({ launch }, log, computer, reason) {
      const before = started();
      const launcher = launch(log, [...STREAM, computer, 'Desktop']);
      await until(`${log} fails with "${reason}"`, 60, () => {
        if (output(log).includes('Received first video packet')) throw new Error(`${log} streamed`);
        if (gone(launcher)) throw new Error(`${log} stopped without a reason`);
        return output(log).includes(reason);
      });
      await end(log, launcher);
      assert.equal(started(), before, `${log}: streams that the host started`);
    },
  };
  return tools;
}

const NOT_PAIRED = 'has not been paired';
const NOT_FOUND = 'Failed to connect to'; // nobody whom the client trusts answers at the address

// Before there is an account: a link works without one
async function inviteTest({ api, dir }, streams, friend) {
  const own = new X509Certificate(readFileSync(join(dir, 'cert.pem'))).fingerprint256.replaceAll(':', '').toLowerCase();
  const paired = async () => (await api('GET', 'clients/list')).named_certs;
  const requests = async () => (await api('GET', 'pin')).pairings.filter(({ invitation }) => invitation);
  const ends = (state) => friend.wait(`the invitation is ${state}`, ({ invite }) => invite.state === state);
  const before = await paired();
  assert.equal((await api('GET', 'invite')).link, undefined, 'a link that nobody made');

  const makes = async () => {
    await api('POST', 'invite', {});
    const { link } = await until('the host waits for friends', 60, async () => {
      const status = await api('GET', 'invite');
      return status.connected && status;
    });
    return link;
  };
  const opens = async (link) => {
    friend.call('invite', link);
    await ends('ready');
  };
  const asks = async () => {
    friend.call('ask');
    const number = await friend.wait('the number for the owner', ({ invite }) => invite.state === 'asking' && invite.number);
    const [{ id }] = await until('the request is on the settings page', 30, async () => {
      const waiting = await requests();
      return waiting.length && waiting;
    });
    return { id, number };
  };
  const decide = async (id, pin) => (await api('POST', 'pin', { pairing_id: id, pin, name: 'Ana', access: 'view', expires_in: 7200 })).status;

  const first = await makes();
  await opens(first);
  assert.deepEqual(await requests(), [], 'the requests before the friend asks');
  const mistyped = await asks();
  assert.equal(await decide(mistyped.id, mistyped.number === '0000' ? '0001' : '0000'), false);
  await ends('refused');
  assert.equal((await paired()).length, before.length, 'the clients after a wrong number');

  // Before anyone is approved: after that, the host stays in the mailbox for 2 minutes, so that the friend hears of it
  await opens(first);
  await asks(); // still waits when the link ends
  await api('DELETE', 'invite'); // Node sends a body of DELETE without its length, and the host would read it as the next request
  assert.equal((await api('GET', 'invite')).link, undefined);
  assert.deepEqual(await requests(), [], 'the requests after the link');
  // The client asks only once whether anybody is there, so not before the mailbox knows
  const { topic } = inviteKeys(readInvite(first));
  await until('the host leaves the mailbox', 30, async () => {
    const { status } = await fetch(`${process.env.REMOTE_ULTRA_MAILBOX}/v1/${topic}`, { method: 'POST', body: 'x', signal: AbortSignal.timeout(30_000) });
    return status === 404;
  });
  await opens(first);
  friend.call('ask');
  await ends('offline');
  assert.equal((await paired()).length, before.length, 'the clients after the link');

  await opens(await makes());
  const right = await asks();
  assert.equal(await decide(right.id, right.number), true);
  await ends('connected');
  const added = (await paired()).find(({ uuid }) => !before.some((client) => client.uuid === uuid));
  assert.deepEqual([added.name, added.access, added.expires_at > 0], ['Ana', 'view', true]);
  const { id } = await friend.computer('the host, paired by the invitation', ({ state, paired: isPaired }) => state === 'online' && isPaired);
  assert.deepEqual(friend.state.computers.map((computer) => computer.certificate), [own], 'the certificate that the friend pinned');

  await api('POST', 'clients/unpair', { uuid: added.uuid });
  await friend.computer('the host, not paired any more', ({ state, paired: isPaired }) => state === 'online' && !isPaired);
  await api('DELETE', 'invite');
  await friend.close();
  await streams.refused(friend, 'friend-refused', id, NOT_PAIRED);
  console.log('invitation: only the right number let the friend in, and nothing is left after the removal and the link');
}

// No address of the host answers any more, so only a tunnel leads to it. `client` has just joined; `remove` takes it out.
async function tunnelTest({ api, auth, dir, crashHost }, introducer, streams, { client, id, trusts, hostListens, remove }) {
  const conf = join(dir, 'sunshine.conf');
  const listenOn = async (address) => {
    await crashHost(() => writeFileSync(conf, readFileSync(conf, 'utf8').replace(/^bind_address = .*$/m, `bind_address = ${address}`)));
    await hostListens();
  };
  const pem = readFileSync(join(dir, 'cert.pem'), 'utf8');
  await listenOn('127.0.0.1');
  introducer.hostKey = Buffer.from(JSON.parse(readFileSync(join(dir, 'account.json'), 'utf8')).private_key, 'hex');
  writeFileSync(client.settings, awaySettings(readFileSync(client.settings, 'utf8')));
  client.env = { REMOTE_ULTRA_MAILBOX: introducer.url };

  // Its account program is the main window, which stays open beside the stream, each with a tunnel of its own
  await client.open();
  await client.wait('the host through a tunnel', ({ computers }) => computers.some(trusts), 60);
  const { length } = introducer.tunnels;
  assert(length > 0, 'the client reached the host without a tunnel');
  assert.deepEqual(await portProblems(introducer.tunnels.at(-1), { auth, certificate: pem }), [], "the tunnel's local ports");
  assert.deepEqual((await api('GET', 'pin')).pairings, [], 'requests to pair that came through the tunnel');

  client.env = { ...client.env, REMOTE_ULTRA_TUNNEL: tunnelVariable(new X509Certificate(pem).raw.toString('base64')) };
  const { record, encrypted } = await streams.stream(client, 'tunnel-stream', id);
  assert(introducer.tunnels.length > length, 'the stream has no tunnel of its own');
  assert.deepEqual(tunnelProblems({ record, encrypted, introducer, connections: (await api('GET', 'connections')).connections }), [], 'the stream through the tunnel');
  assert(client.state.computers.some(trusts), 'the main window lost its tunnel');

  const removed = await streams.open(client, 'tunnel-removed', id);
  await remove();
  await until('the stream of the removed client ends', 30, () => videoStats(streams.output('tunnel-removed')));
  await streams.end('tunnel-removed', removed);
  await client.wait('the host is out of reach', ({ computers }) => !computers.some(({ state }) => state === 'online'), 60);
  await client.close();
  await listenOn('0.0.0.0');
  console.log('tunnel: it carries a stream and nothing else, and ends with the removal');
}

// introducer: undefined with the published server, which this can't control
async function accountTest(rig, introducer, program, clients) {
  const { api, dir, address, startClient, crashHost } = rig;
  const streams = streamTools(rig);
  const account = () => api('GET', 'account');
  const pairedClients = async () => (await api('GET', 'clients/list')).named_certs;
  const paired = async () => (await pairedClients()).length;
  const newest = async () => (await pairedClients()).at(-1).uuid;
  const access = async (uuid) => {
    const client = (await pairedClients()).find((client) => client.uuid === uuid);
    return client && { enabled: client.enabled, access: client.access, expires_at: client.expires_at };
  };
  const client = async (name) => {
    clients.push(newClient(rig, program, name));
    await clients.at(-1).open();
    return clients.at(-1);
  };
  const hostListens = () => until('the host reaches the mailbox', 60, async () => {
    const status = await account();
    return status.connected && status;
  });
  const showCode = async (trusted) => {
    await trusted.run('showCode');
    return (await trusted.wait('a code to join', (state) => state.join.state === 'code' && state.join)).code;
  };
  const sameDigits = async (trusted, digits, kind) => {
    const shown = await trusted.wait('the digits', (state) => state.join.state === 'compare' && state.join);
    assert.match(digits, /^\d{6}$/);
    assert.deepEqual({ digits: shown.digits, kind: shown.kind }, { digits, kind });
  };
  const hostJoins = async (trusted, words) => {
    const code = await showCode(trusted);
    const joining = (what, check) => until(what, 30, async () => {
      const status = await account();
      if (status.join?.state === 'failed') throw new Error(`the host could not join: ${status.join.reason}`);
      return check(status) && status;
    });
    await api('POST', 'account/join', { code });
    await sameDigits(trusted, (await joining('the host shows the digits', ({ join }) => join?.state === 'compare')).join.digits, 'host');
    await api('POST', 'account/join/confirm', {});
    await trusted.run('approve', words);
    await joining('the host is in the account', ({ joined }) => joined);
    return hostListens();
  };
  const trusts = ({ state, paired }) => state === 'online' && paired;
  const other = (what) => ({ devices }) => devices.find(({ kind, self }) => kind === what && !self);
  const clientJoins = async (trusted, words, name) => {
    const joining = await client(name);
    await joining.run('enterCode', await showCode(trusted));
    await sameDigits(trusted, (await joining.wait('the digits', ({ join }) => join.state === 'compare' && join)).digits, 'client');
    joining.call('confirmDigits');
    await trusted.run('approve', words);
    await joining.computer('the host, paired without a PIN', trusts);
    return joining;
  };

  assert.equal(await paired(), 1, 'the client paired by PIN');
  if (introducer) await inviteTest(rig, streams, await client('friend'));
  const one = await client('one');
  await one.run('create');
  const { words, code: firstSheet } = one.sheet;
  const certificate = (await hostJoins(one, words)).devices.find((device) => device.this).certificate_sha256;
  assert.equal(await paired(), 2);
  const uuids = { one: await newest() };
  console.log('join: the host is in the account');

  const { id, certificate: pinned } = await one.computer('the host, paired without a PIN', trusts);
  assert.equal(pinned, certificate, 'the certificate that the client pinned');
  await one.close();
  await streams.stream(one, 'one-stream', id);
  if (!introducer) return;

  await one.open();
  const two = await clientJoins(one, words, 'two');
  assert.equal(await paired(), 3);
  await two.wait('the host confirms its list', (state) => other('host')(state).confirmed);
  const joined = two.state.devices.map(({ key }) => key);
  await two.close();
  console.log('join: the second client is in the account');

  const removed = await streams.open(two, 'two-stream', id);
  assert.equal(videoStats(streams.output('two-stream')), null, 'the second client streams until it is removed');
  await one.run('remove', other('client')(one.state).key, words);
  await until('the stream of the removed client ends', 30, () => videoStats(streams.output('two-stream')));
  assert(!streams.output('two-stream').includes('Reopening the stream'), 'the removed client tries to come back');
  await streams.end('two-stream', removed);
  assert.equal(await paired(), 2);
  await streams.refused(two, 'two-refused', id, NOT_PAIRED);
  await two.open();
  two.call('refresh'); // as when its list of computers opens
  await two.wait('the state of a device that may have been removed', (state) => state.account === 'maybe_removed');
  assert.equal(await two.result('showCode'), 'maybe_removed', 'the removed client adds a device');
  assert.equal(await two.result('remove', other('host')(two.state).key, words), 'maybe_removed', 'the removed client removes a device');
  await two.close();
  await two.open(); // what it saved
  assert.deepEqual([two.state.account, two.state.devices.map(({ key }) => key)], ['member', joined], 'the removed client erases nothing');
  await two.close();
  await one.wait('the host has the newest list', ({ unconfirmed }) => !unconfirmed.length);
  const { code: sheet } = one.sheet;
  await one.close();
  await streams.stream(one, 'one-after-removal', id);
  console.log('removal: the stream ended, and only the other client can connect');

  // The host restarts with the certificate of another computer: what answers at its address is not what the list has
  const [key, cert] = ['key.pem', 'cert.pem'].map((name) => join(dir, name));
  const own = [key, cert].map((file) => readFileSync(file));
  const certify = (...how) => execFileSync('openssl', ['req', '-x509', ...how, '-out', cert, '-days', '3650', '-subj', '/CN=another'], { stdio: 'pipe' });
  await crashHost(() => certify('-newkey', 'rsa:2048', '-nodes', '-keyout', key));
  assert((await hostListens()).problems.includes('certificate'), 'the host sees that its certificate is not in the list');
  const three = await client('three');
  assert.equal(await three.result('recover', firstSheet, words), 'offline', 'the sheet from before the removal');
  await three.run('recover', sheet, words);
  await until('the host pairs the recovered client', 30, async () => await paired() === 3);
  uuids.three = await newest();
  await three.computer('the computer, not trusted', (computer) => computer.state === 'offline' && computer.certificate === certificate);
  await three.close();
  await streams.refused(three, 'three-refused', id, NOT_FOUND);
  console.log('recovery: a new client is in the account, and does not trust another certificate');

  const { list_version, devices } = await account();
  await crashHost(() => [key, cert].forEach((file, i) => writeFileSync(file, own[i])));
  const known = await hostListens();
  assert.deepEqual({ list_version: known.list_version, devices: known.devices }, { list_version, devices }, 'the list after a restart');
  await three.open();
  await three.computer('the same computer with its own certificate', trusts);
  await three.close();
  await streams.stream(three, 'three-stream', id);
  console.log('restart: the host knows the list');

  await one.open();
  const five = await clientJoins(one, words, 'five');
  const { key: fiveKey } = five.state.devices.find(({ self }) => self);
  await five.close();
  await one.close();
  await tunnelTest(rig, introducer, streams, {
    client: five, id, trusts, hostListens,
    async remove() {
      await one.open();
      await one.run('remove', fiveKey, words);
      await one.wait('the host has the newest list', ({ unconfirmed }) => !unconfirmed.length);
      await one.close();
    },
  });
  assert.equal(await paired(), 3, 'the clients after the test of the tunnel');

  await one.open();
  await (await clientJoins(one, words, 'four')).close();
  await one.close();
  uuids.four = await newest();
  await api('POST', 'clients/update', { uuid: uuids.three, access: 'view', expires_in: 24 * 60 * 60 });
  await api('POST', 'clients/update', { uuid: uuids.four, enabled: false });
  const limited = await access(uuids.three);
  assert(limited.expires_at > 0, 'the access of the limited client ends');
  await three.open();
  await three.computer('the host, still paired', trusts);
  await api('POST', 'account/leave', {});
  assert.equal((await account()).joined, false);
  assert.equal(await paired(), 3, 'the client paired by PIN, and the two that the owner limited');
  assert.deepEqual(await access(uuids.three), { ...limited, enabled: false }, 'the limited client after the host left');
  await three.computer('the host, not paired any more', ({ state, paired }) => state === 'online' && !paired);
  await three.close();
  await streams.refused(one, 'one-refused', id, NOT_PAIRED);
  await streams.stream({ home: dir, launch: startClient }, 'pin-stream', address);
  console.log('leaving: of the clients, only the one paired by PIN can connect');

  // It joins again with a new certificate for the same key, so it is the same computer. The client doesn't poll: it would
  // take a certificate that the computer itself renews, and the one here comes from the list
  await crashHost(() => certify('-key', key));
  await one.open({ polls: false });
  const renewed = (await hostJoins(one, words)).devices.find((device) => device.this).certificate_sha256;
  assert.notEqual(renewed, certificate);
  await one.wait('the notice about the other certificate', ({ devices }) => devices.some(({ otherCertificate }) => otherCertificate));
  assert.deepEqual(one.state.computers.map((computer) => [computer.id, computer.certificate]), [[id, certificate]], 'the certificate that stays pinned');
  await one.close();
  console.log('certificates: one that is pinned is not replaced');

  const full = { enabled: true, access: 'full', expires_at: 0 };
  assert.deepEqual(
    { one: await access(uuids.one), three: await access(uuids.three), four: await access(uuids.four) },
    { one: full, three: { enabled: true, access: 'view', expires_at: limited.expires_at }, four: { ...full, enabled: false } },
    'what the clients may do after the host joined again',
  );
  console.log('limits: they outlast leaving and joining again');
}

async function main() {
  const { values } = parseArgs({ options: { host: { type: 'string' }, client: { type: 'string' }, 'account-client': { type: 'string' }, published: { type: 'boolean' } } });
  const { introducer, hostUrl, close } = values.published ? {} : await startRig();
  // The host and every client inherit it, and it turns on the invitations of both
  if (values.published) delete process.env.REMOTE_ULTRA_MAILBOX;
  else process.env.REMOTE_ULTRA_MAILBOX = hostUrl;
  const clients = [];
  try {
    await stream({
      host: values.host, client: values.client, encoder: 'software',
      hostSettings: { bind_address: '0.0.0.0' }, // the account gives out the addresses of the network
      run: (rig) => accountTest(rig, introducer, resolve(values['account-client']), clients),
    });
  } finally {
    for (const client of clients) client.kill();
    close?.();
  }
  console.log('PASS');
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  main().catch((error) => {
    console.error(`FAIL: ${error.message}`);
    process.exitCode = 1;
  });
}
