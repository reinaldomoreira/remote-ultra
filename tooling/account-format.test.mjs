// The reference of docs/account-format.md against the shared vectors, read from the files as host, client and mailbox do.
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import * as account from './account-format.mjs';
import { vectorFile, vectors } from './account-vectors.mjs';

const files = Object.fromEntries(Object.keys(vectors).map((name) => [name, JSON.parse(readFileSync(vectorFile(name), 'utf8'))]));
const hex = (text) => Buffer.from(text, 'hex');
const envelopeOf = (row) => Buffer.concat([hex(row.envelope), Buffer.alloc(row.zeros ?? 0)]);
// Every row: its expected value, or the refusal it names
const each = (rows, run) => {
  assert.ok(rows.length > 0);
  for (const row of rows) {
    const name = row.name ?? row.input;
    if (row.error) assert.throws(() => run(row), { message: row.error }, name);
    else run(row, name);
  }
};
const memberOf = ({ key, list }) => ({ key, list: list === null ? null : Buffer.from(list) });

test('the vector files are what the generator makes', () => {
  assert.deepEqual(files, JSON.parse(JSON.stringify(vectors)), 'run: node tooling/account-vectors.mjs');
});

test('the word lists are the English and Portuguese ones of BIP 39', () => {
  const hash = (words) => createHash('sha256').update(`${words.join('\n')}\n`).digest('hex');
  assert.equal(hash(account.WORDS.slice(0, 2048)), '2f5eed53a4727b4bf8880d8f3f199efc90e58503646d9ff8eff3a2ed3b24dbda');
  assert.equal(hash(account.WORDS.slice(2048)), '2685e9c194c82ae67e10ba59d9ea5345a23dc093e92276fc5361f6667d79cd3f');
  assert.equal(new Set(account.WORDS).size, 4096);
});

test('words, codes and the account key', () => {
  each(files.codes.words, ({ input, expect }) => assert.equal(account.normalizeWords(input), expect));
  each(files.codes.account, ({ words, seed, private: key, key: shown }) => {
    assert.equal(account.accountKey(words, hex(seed)).toString('hex'), key);
    assert.equal(account.publicOf('ed25519', hex(key)).toString('hex'), shown);
  });
  each(files.codes.recovery, ({ input, printed, seed }) => {
    assert.equal(account.readRecoveryCode(input).toString('hex'), seed);
    assert.equal(account.recoveryCode(hex(seed)), printed);
  });
  each(files.codes.join, ({ input, expect }) => assert.equal(account.normalizeCode(input, 20), expect));
});

test('the recovery code notices every wrong or swapped character', () => {
  const [{ printed }] = files.codes.recovery;
  const code = printed.replaceAll('-', '');
  for (let i = 0; i < code.length; i++) {
    const wrong = code.slice(0, i) + (code[i] === '0' ? '2' : '0') + code.slice(i + 1);
    assert.throws(() => account.readRecoveryCode(wrong), { message: 'bad_code' }, wrong);
  }
});

test('the mailbox', () => {
  assert.equal(account.topicOf(hex(files.mailbox.topic.secret)), files.mailbox.topic.topic);
  each(files.mailbox.requests, (row, name) => assert.equal(account.mailboxRefusal(row), row.status, name));
});

test('envelopes', () => {
  each(files.envelope.seal, ({ from, to, nonce, text, envelope }) =>
    assert.equal(account.sealDevice({ from: hex(from), to: hex(to), nonce: hex(nonce), text }).toString('hex'), envelope));
  each(files.envelope.open, (row) => {
    const { sender, text } = account.openDevice(hex(row.private), envelopeOf(row));
    assert.deepEqual([sender, text.toString()], [row.sender, row.text]);
  });
  each(files.envelope.answer, (row) => assert.equal(account.readAnswer({ privateKey: hex(row.private), host: row.host, id: row.id }, hex(row.envelope)), row.expect));
  each(files.envelope.secret, (row) => assert.equal(account.openSecret(row.type, hex(row.private), hex(row.sealed)).toString('hex'), row.secret));
  const { given, usable } = files.envelope.addresses;
  assert.deepEqual(account.usableAddresses(given), given.slice(0, usable));
  assert.equal(account.usableAddresses(Array(17).fill(given[0])).length, account.MAX.addresses);
});

test('lists', () => {
  each(files.list.judge, ({ mine, list, list_hex: raw, spaces = 0, signature, expect }, name) => {
    const run = () => account.judgeList(memberOf({ key: mine.key, list: mine.list && files.list.lists[mine.list] }), raw ? hex(raw) : Buffer.from(list + ' '.repeat(spaces)), hex(signature));
    if (['malformed', 'too_large', 'newer_format'].includes(expect)) assert.throws(run, { message: expect }, name);
    else assert.equal(run(), expect, name);
  });
  each(files.list.changes, ({ before, after, pair, unpair }, name) =>
    assert.deepEqual(account.hostChanges(before === null ? null : account.readList(Buffer.from(before)), account.readList(Buffer.from(after))), { pair, unpair }, name));
  each(files.list.may_merge, (row, name) => assert.equal(account.mayMerge({ key: row.key, privateKey: hex(row.private), words: row.words }, Buffer.from(row.list), hex(row.signature)), row.expect, name));
  each(files.list.merge, ({ mine, theirs, ask, stays, expect }, name) => {
    const both = [mine, theirs].map((list) => account.readList(Buffer.from(list)));
    assert.deepEqual(account.mergeAsks(...both), ask, name);
    if (!expect) return;
    const merge = () => account.mergeLists(...both, stays);
    if (expect.error) return assert.throws(merge, { message: expect.error }, name);
    const merged = merge();
    const keys = (entries) => entries.map((entry) => entry.key).sort();
    assert.deepEqual({ ...merged, devices: keys(merged.devices), removed: keys(merged.removed), links: merged.links.length },
      { version: expect.version, signer: expect.signer, links: expect.links, devices: expect.devices.toSorted(), removed: expect.removed.toSorted() }, name);
    const own = both[0].devices.filter((device) => expect.devices.includes(device.key));
    assert.deepEqual(merged.devices.filter((device) => own.some((entry) => entry.key === device.key)), own, name);
    assert.ok(!expect.first_link || merged.links[0].from === expect.first_link, name);
  });
});

test('what a host answers', () => {
  each(files.host, (run, title) => {
    const host = { privateKey: hex(run.private), ...memberOf(run), seen: new Map() };
    each(run.steps, (row) => {
      const { code, attach = false, left = false } = account.hostReceive(host, row.now, hex(row.envelope));
      assert.deepEqual([code, attach, left], [row.code, row.attach ?? false, row.left ?? false], `${title}: ${row.name}`);
      if (row.version) assert.equal(account.readList(host.list).version, row.version, `${title}: ${row.name}`);
      if (row.key) assert.equal(host.key, row.key);
    });
  });
});

test('joining', () => {
  const { keys, commit, check, receive, answer } = files.join;
  const made = account.joinKeys(keys.code);
  assert.deepEqual([made.listen, made.request, made.answer].map((key) => key.toString('hex')), [keys.listen, keys.request, keys.answer]);
  assert.equal(account.topicOf(made.listen), keys.topic);
  assert.equal(account.joinCommit(hex(commit.nonce)), commit.commit);
  assert.equal(account.joinCheck(Buffer.from(check.join), Buffer.from(check.waiting), hex(check.nonce)), check.check);
  each(receive, (run, title) => {
    const session = { code: run.code, waiting: Buffer.from(run.waiting), startedAt: 0 };
    each(run.steps, (row) => {
      session.approvedAt = row.approved_at;
      const { code, check: number } = account.joinReceive(session, row.at, hex(row.envelope));
      assert.deepEqual([code, number], [row.expect, row.check], `${title}: ${row.name}`);
    });
  });
  each(answer, (run, title) => {
    const session = { code: run.code, join: Buffer.from(run.join), nonce: hex(run.nonce), privateKey: hex(run.private) };
    each(run.steps, (row) => {
      const { code, check: number } = account.joinAnswer(session, hex(row.envelope));
      assert.deepEqual([code, number], [row.expect, row.check], `${title}: ${row.name}`);
    });
  });
});

test('recovery', () => {
  const { keys, receive, answer } = files.recovery;
  assert.equal(account.recoveryKey(hex(keys.seed)).toString('hex'), keys.recovery);
  assert.equal(account.recoveryCheck(hex(keys.recovery)), keys.check);
  const made = account.recoveryKeys(hex(keys.recovery));
  assert.deepEqual([made.listen, made.request].map((key) => key.toString('hex')), [keys.listen, keys.request]);
  assert.equal(account.topicOf(made.listen), keys.topic);
  each(receive, (row, name) => assert.equal(account.recoveryReceive({ privateKey: hex(row.private), ...memberOf(row) }, envelopeOf(row)).code, row.expect, name));
  each(answer, (row, name) => assert.equal(account.recoveryAnswer({ privateKey: hex(row.private), key: row.key, id: row.id }, hex(row.envelope)), row.expect, name));
});

test('invitations', () => {
  const { keys, links, seal, open, commit, certificate, check, host, friend } = files.invite;
  const bytes = account.readInvite(keys.code);
  const made = account.inviteKeys(bytes);
  assert.equal(account.inviteCode({ topic: account.topicOf(hex(keys.secret)), key: hex(keys.key) }), keys.code);
  assert.deepEqual([made.topic, made.request.toString('hex'), made.answer.toString('hex')], [keys.topic, keys.request, keys.answer]);
  each(links, ({ input, code }) => assert.equal(account.readInvite(input).toString('base64url'), code));
  each(seal, ({ key, nonce, text, envelope }) => assert.equal(account.sealShared({ kind: 4, key: hex(key), nonce: hex(nonce), text }).toString('hex'), envelope));
  each(open, (row) => assert.equal(account.openInvite(hex(row.key), envelopeOf(row)).toString(), row.text));
  assert.equal(account.inviteCommit(hex(commit.nonce)), commit.commit);
  assert.equal(account.inviteHost(hex(certificate.salt), Buffer.from(certificate.certificate, 'base64')), certificate.host);
  each(check, (row) => assert.equal(account.inviteCheck(Buffer.from(row.ask), Buffer.from(row.waiting), hex(row.nonce)), row.check));
  each(host, (run, title) => {
    const invite = { bytes: account.readInvite(run.code), startedAt: 0, waiting: run.waiting, requests: new Map() };
    each(run.steps, (row) => {
      if (row.cancel) invite.cancelledAt = row.at;
      else if (row.id) assert.equal(account.inviteDecide(invite, row.at, row.id, row.number), row.expect, `${title}: ${row.name}`);
      else {
        const { code, check: number } = account.inviteReceive(invite, row.at, hex(row.envelope));
        assert.deepEqual([code, number], [row.expect, row.check], `${title}: ${row.name}`);
      }
    });
  });
  each(friend, (run, title) => {
    const session = { bytes: account.readInvite(run.code), ask: Buffer.from(run.ask), nonce: hex(run.nonce) };
    each(run.steps, (row) => {
      const { code, check: number, ...shown } = account.inviteAnswer(session, hex(row.envelope));
      assert.deepEqual([code, number, shown], [row.expect, row.check, row.host ?? {}], `${title}: ${row.name}`);
    });
  });
});

test('tunnels', () => {
  const { keys, ring, answer, packets, bad } = files.tunnel;
  const context = { client: hex(keys.client_public), host: hex(keys.host_public), clientDevice: hex(keys.client_device), hostDevice: hex(keys.host_device) };
  for (const [mine, theirs] of [[keys.client, keys.host_public], [keys.host, keys.client_public]]) {
    const made = account.tunnelKeys({ mine: hex(mine), theirs: hex(theirs), ...context });
    assert.deepEqual([made.secret, made.client, made.host].map((key) => key.toString('hex')), [keys.secret, keys.from_client, keys.from_host]);
  }
  for (const row of [ring, answer]) {
    const { sender, text } = account.openDevice(hex(row.private), hex(row.envelope));
    assert.deepEqual([sender, text.toString()], [row.sender, row.text]);
  }
  const opener = { key: hex(keys.from_client), newest: 0n, seen: new Set() };
  each(packets, ({ lane, flow, counter, payload, packet }) => {
    assert.equal(account.sealTunnel({ key: opener.key, lane, flow, counter, payload: hex(payload) }).toString('hex'), packet);
    assert.deepEqual(account.openTunnel(opener, hex(packet)), { lane, flow, payload: hex(payload) });
  });
  each(bad, (row) => account.openTunnel(opener, hex(row.packet)));
});
