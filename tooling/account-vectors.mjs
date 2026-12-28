// Makes the shared vectors of docs/account-format.md with fixed keys, nonces and times:
//   node tooling/account-vectors.mjs
// `expect` and `error` are written here by hand; account-format.test.mjs checks that the reference agrees.
import { createHash } from 'node:crypto';
import { writeFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import * as account from './account-format.mjs';

const fixed = (name, bytes = 32) => createHash('sha256').update(`fixed ${name}`).digest().subarray(0, bytes);
const id = (name) => fixed(`id ${name}`, 16).toString('hex');
const nonce = (name) => fixed(`nonce ${name}`, 12);
const NOW = 1_800_000_000;
const WORDS = 'river candy oxygen salute jungle';
const PORTUGUESE = 'alicate englobar madrinha pilastra vetorial';

// Only the certificates: their private keys were thrown away
const CERTIFICATES = {
  laptop: 'MIIBODCB66ADAgECAhQWM0XumoSk06veKSF3uU7My6rpAzAFBgMrZXAwETEPMA0GA1UEAwwGbGFwdG9wMCAXDTI2MTIyMzE2MjExN1oYDzIxMjYxMTI5MTYyMTE3WjARMQ8wDQYDVQQDDAZsYXB0b3AwKjAFBgMrZXADIQDdKjCH51L3NT/ZhBXyZIq9rKVFGNwJBCJyWRUko9tUxKNTMFEwHQYDVR0OBBYEFK0WCMGRsmgrcls9m/qHP+kXYYhKMB8GA1UdIwQYMBaAFK0WCMGRsmgrcls9m/qHP+kXYYhKMA8GA1UdEwEB/wQFMAMBAf8wBQYDK2VwA0EAUtwSp2g/cxY1BStkBo9xnCPlSIcZg1XqxQFte1dYEPdlO89eeHVRpu9/gKnJB4BL9gaV31kwIoUktCUV0cCUAg==',
  phone: 'MIIBNjCB6aADAgECAhR7xheHGvfl9zAdiwfrwGYCufkguDAFBgMrZXAwEDEOMAwGA1UEAwwFcGhvbmUwIBcNMjYxMjIzMTYyMTE3WhgPMjEyNjExMjkxNjIxMTdaMBAxDjAMBgNVBAMMBXBob25lMCowBQYDK2VwAyEAac0xn3LzqZrhXU6qA+fwtn6RUsEvTlZWBsT6i3PmzeujUzBRMB0GA1UdDgQWBBSZ02nxqR7W46zgfa5dhmCk4EudgDAfBgNVHSMEGDAWgBSZ02nxqR7W46zgfa5dhmCk4EudgDAPBgNVHRMBAf8EBTADAQH/MAUGAytlcANBAODJOUckveOQ6dPkK5d8X6dKj9aZ1TbJZ+Qi1njEcQjZGyE/DfFACoHAglx9sNNxBmmK5SChJc7B/EOdke3JOwA=',
  desk: 'MIIBNDCB56ADAgECAhQjInz6uVAbGFbt0fa3kZcWyotwxDAFBgMrZXAwDzENMAsGA1UEAwwEZGVzazAgFw0yNjEyMjMxNjIxMTdaGA8yMTI2MTEyOTE2MjExN1owDzENMAsGA1UEAwwEZGVzazAqMAUGAytlcAMhAD5plKpvtR5/gjW5KpqE5bNN9LRmU9It4XyqjIUxfpEHo1MwUTAdBgNVHQ4EFgQUnw/jFL4N0tSiucHtCQZnC+0ZXZowHwYDVR0jBBgwFoAUnw/jFL4N0tSiucHtCQZnC+0ZXZowDwYDVR0TAQH/BAUwAwEB/zAFBgMrZXADQQCHpmxYpXfmV+w04qhQ7mh2gwSn9lMDKgaeOKjG+TT7JBq0sPC3cq5UNmOKKa5EGkul0DJhCMw9Pr42oK9pUUsC',
  attic: 'MIIBNjCB6aADAgECAhReMSYHEQ2lRtZoxZaUllozCmnXUTAFBgMrZXAwEDEOMAwGA1UEAwwFYXR0aWMwIBcNMjYxMjIzMTYyMTE3WhgPMjEyNjExMjkxNjIxMTdaMBAxDjAMBgNVBAMMBWF0dGljMCowBQYDK2VwAyEAZ5rF0kYqleLYVz8MsfSRiMyJbjI45yL4SJKp2FME2nejUzBRMB0GA1UdDgQWBBSiZ2g3NgMxLhUSY8AixxodN1+gCjAfBgNVHSMEGDAWgBSiZ2g3NgMxLhUSY8AixxodN1+gCjAPBgNVHRMBAf8EBTADAQH/MAUGAytlcANBAOaQadqgorRI0DCuaYMjTKH6bYhLdvwVxiJWYaqdBTfSlbHxfmAfcy4Bb10+jgem5OsS9t0NacGEdV8B0KSgxwo=',
  tablet: 'MIIBODCB66ADAgECAhR/JpEhDbDzUX+fPsfZ9yT7eP//DjAFBgMrZXAwETEPMA0GA1UEAwwGdGFibGV0MCAXDTI2MTIyMzE2MjExN1oYDzIxMjYxMTI5MTYyMTE3WjARMQ8wDQYDVQQDDAZ0YWJsZXQwKjAFBgMrZXADIQCWSPh+ozyqqR0TIEdo7948O22YolrdWu+RPoXh8orBgKNTMFEwHQYDVR0OBBYEFAKNpQsqrY6aesrpnkzO5XWWfvjYMB8GA1UdIwQYMBaAFAKNpQsqrY6aesrpnkzO5XWWfvjYMA8GA1UdEwEB/wQFMAMBAf8wBQYDK2VwA0EA7RqqqyoWpEUbbn+PerqTh7X+iudIDBXGEidG6XdHCFAbd4ByUl0/Eihlqt3f70lC1uEP8v2OYCh+GEMMvB3BCw==',
};
const fingerprint = (name) => createHash('sha256').update(Buffer.from(CERTIFICATES[name], 'base64')).digest('hex');
const secretOf = (name) => fixed(`device ${name}`);
const keyOf = (name) => account.publicOf('x25519', secretOf(name)).toString('hex');
const listenOf = (name) => fixed(`listen ${name}`);

// Account keys: K1 is the first; K2A and K2B replaced it on two computers at once; K3 joins both again; NEW has new words
const SEEDS = Object.fromEntries(['K1', 'K2A', 'K2B', 'K3', 'NEW'].map((name) => [name, fixed(`seed ${name}`, 16)]));
const wordsOf = (name) => (name === 'NEW' ? PORTUGUESE : WORDS);
const KEYS = Object.fromEntries(Object.entries(SEEDS).map(([name, seed]) => [name, account.accountKey(wordsOf(name), seed)]));
KEYS.STRANGER = fixed('stranger');
const publicKey = (name) => account.publicOf('ed25519', KEYS[name]);
const link = (from, to) => account.signLink(KEYS[from], publicKey(to));

const client = (name, seed, extra) => ({
  kind: 'client', name, certificate: CERTIFICATES[name], key: keyOf(name),
  seed: account.sealSecret('seed', { secret: SEEDS[seed], to: Buffer.from(keyOf(name), 'hex'), ephemeral: fixed(`ephemeral ${name} ${seed}`) }).toString('hex'), ...extra,
});
const recoveryFor = (name, seed) => account.sealSecret('host-recovery', { secret: account.recoveryKey(SEEDS[seed]), to: Buffer.from(keyOf(name), 'hex'), ephemeral: fixed(`ephemeral ${name} ${seed}`) }).toString('hex');
const host = (name, seed, extra) => ({ kind: 'host', name, certificate: CERTIFICATES[name], key: keyOf(name), topic: account.topicOf(listenOf(name)), recovery: recoveryFor(name, seed), ...extra });
const gone = (name) => ({ key: keyOf(name), certificate: fingerprint(name.replace(' again', '')) });
const content = (version, seed, devices, extra) => ({ version, recovery_check: account.recoveryCheck(account.recoveryKey(SEEDS[seed] ?? SEEDS.K1)), devices, removed: [], links: [], ...extra });
const make = (key, unsigned) => account.signList(unsigned, KEYS[key]);
const signText = (key, text) => ({ list: Buffer.from(text), signature: account.signBytes(KEYS[key], Buffer.from(text)) });

const everyone = (seed) => [client('laptop', seed), client('phone', seed), host('desk', seed), host('attic', seed)];
const V5 = make('K1', content(5, 'K1', everyone('K1')));
const V6 = make('K1', content(6, 'K1', [...everyone('K1'), client('tablet', 'K1')]));
const V6_OTHER = make('K1', content(6, 'K1', everyone('K1').slice(0, 3), { removed: [gone('attic')] }));
const without = (name, seed) => everyone(seed).filter((device) => device.name !== name);
const V6A = make('K2A', content(6, 'K2A', without('phone', 'K2A'), { removed: [gone('phone')], links: [link('K1', 'K2A')] }));
const V6B = make('K2B', content(6, 'K2B', [...without('laptop', 'K2B'), client('tablet', 'K2B')], { removed: [gone('laptop')], links: [link('K1', 'K2B')] }));
const V8 = make('K3', content(8, 'K3', [client('tablet', 'K3'), host('attic', 'K3')], { removed: [gone('laptop'), gone('phone'), gone('desk')], links: [link('K1', 'K2A'), link('K2A', 'K3')] })); // without this host
const V7 = make('K3', content(7, 'K3', [client('tablet', 'K3'), host('desk', 'K3'), host('attic', 'K3')], {
  removed: [gone('laptop'), gone('phone')], links: [link('K1', 'K2A'), link('K1', 'K2B'), link('K2A', 'K3'), link('K2B', 'K3')],
}));

const V6N = make('NEW', content(6, 'NEW', everyone('NEW'), { links: [link('K1', 'NEW')] }));

const text = (signed) => signed.list.toString();
const LISTS = { V5, V6, V6A, V6B };
const member = (key, name) => ({ key: publicKey(key).toString('hex'), list: name });
const judge = (name, mine, signed, expect, extra) => ({ name, mine, list: text(signed), signature: signed.signature.toString('hex'), ...extra, expect });
const edited = (name, change, expect = 'malformed') => {
  const list = JSON.parse(text(V6));
  return judge(name, member('K1', 'V5'), signText('K1', JSON.stringify(change(list) ?? list)), expect);
};
const flip = (bytes, at) => {
  const copy = Buffer.from(bytes);
  copy[at < 0 ? copy.length + at : at] ^= 1;
  return copy;
};
const signedBy = (signed, key) => ({ list: signed.list, signature: account.signBytes(KEYS[key], signed.list) });
const many = (count, make) => Array.from({ length: count }, (_, i) => make(i));

function lists() {
  const chain = [link('K1', 'K2A'), link('K2A', 'K2B'), link('K2B', 'NEW'), link('NEW', 'STRANGER'), link('STRANGER', 'K3')];
  const invalid = Buffer.from(text(V6).replace('"name":"phone"', '"name":"ph\u00ff\u00ffe"'), 'latin1');
  const forged = make('K1', content(9, 'K1', [client('laptop', 'K1'), host('desk', 'K1')]));
  return {
    lists: Object.fromEntries(Object.entries(LISTS).map(([name, signed]) => [name, text(signed)])), // the lists that `mine` names
    judge: [
      judge('first list after joining', member('K1', null), V5, 'accepted'),
      judge('next version', member('K1', 'V5'), V6, 'accepted'),
      judge('same bytes again', member('K1', 'V6'), V6, 'same'),
      judge('lower version', member('K1', 'V6'), V5, 'older'),
      judge('same version with other content', member('K1', 'V6'), V6_OTHER, 'conflict'),
      judge('changed byte', member('K1', 'V5'), { list: Buffer.from(text(V6).replace('"name":"phone"', '"name":"phony"')), signature: V6.signature }, 'bad_signature'),
      judge('changed signature', member('K1', 'V5'), { list: V6.list, signature: flip(V6.signature, 5) }, 'bad_signature'),
      judge('short signature', member('K1', 'V5'), { list: V6.list, signature: V6.signature.subarray(0, 63) }, 'bad_signature'),
      judge('signature by another key than the one named', member('K1', 'V5'), signedBy(V6, 'STRANGER'), 'bad_signature'),
      judge('signature of a link used for a list', member('K1', 'V5'), { list: V6.list, signature: Buffer.from(link('K1', 'K2A').signature, 'hex') }, 'bad_signature'),
      judge('another account', member('K1', 'V5'), make('STRANGER', content(9, 'K1', everyone('K1'))), 'unknown_key'),
      judge('the account key was replaced', member('K1', 'V5'), V6A, 'accepted'),
      judge('new words, nobody removed', member('K1', 'V5'), V6N, 'accepted'),
      judge('a host that missed two replacements', member('K1', 'V5'), V7, 'accepted'),
      judge('a replaced key signs a higher version', member('K2A', 'V6A'), forged, 'unknown_key'),
      judge('the other of two replacements made at once', member('K2B', 'V6B'), V6A, 'unknown_key'),
      judge('the repair seen from one side', member('K2A', 'V6A'), V7, 'accepted'),
      judge('the repair seen from the other side', member('K2B', 'V6B'), V7, 'accepted'),
      judge('a link with a wrong signature', member('K1', 'V5'), make('K2A', content(6, 'K2A', everyone('K2A'), { links: [{ ...link('K1', 'K2A'), signature: link('K1', 'K2B').signature }] })), 'unknown_key'),
      judge('a link signed by the new key itself', member('K1', 'V5'), make('STRANGER', content(6, 'K1', everyone('K1'), { links: [{ ...link('STRANGER', 'STRANGER'), from: publicKey('K1').toString('hex') }] })), 'unknown_key'),
      judge('a chain of five links', member('K1', 'V5'), make('K3', content(6, 'K3', everyone('K3'), { links: chain.toReversed() })), 'accepted'),
      judge('a forged link after a good one', member('K1', 'V5'), make('STRANGER', content(9, 'K1', everyone('K1'), { links: [link('K1', 'K2A'), { ...link('STRANGER', 'STRANGER'), from: publicKey('K2A').toString('hex') }] })), 'unknown_key'),
      judge('links in a circle', member('K1', 'V5'), make('K3', content(6, 'K3', everyone('K3'), { links: [link('K1', 'K2A'), link('K2A', 'K1')] })), 'unknown_key'),
      edited('unknown fields are ignored', (list) => { list.color = { deep: [1] }; list.devices[0].icon = 'x'; }, 'accepted'),
      edited('half a surrogate pair in an unknown field', (list) => { list.color = { deep: ['\ud800'] }; }),
      edited('half a surrogate pair in the name of an unknown field', (list) => { list['\udc00'] = 1; }),
      edited('a whole surrogate pair in an unknown field', (list) => { list.color = '\ud83d\ude00'; }, 'accepted'),
      judge('a number that overflows in an unknown field', member('K1', 'V5'), signText('K1', text(V6).replace('{', '{"color":[1e999],')), 'malformed'),
      edited('unknown kind of device', (list) => { list.devices.push({ kind: 'watch', key: keyOf('watch') }); }, 'accepted'),
      edited('no device at all', (list) => { list.devices = []; }, 'accepted'),
      edited('newer format', (list) => { list.format = 2; }, 'newer_format'),
      edited('newer format with other fields', () => ({ format: 2 }), 'newer_format'),
      edited('format as text', (list) => { list.format = '1'; }),
      edited('version zero', (list) => { list.version = 0; }),
      edited('version too high', (list) => { list.version = 2 ** 31; }),
      edited('version with a fraction', (list) => { list.version = 6.5; }),
      edited('version as text', (list) => { list.version = '6'; }),
      edited('missing check of the recovery key', (list) => { delete list.recovery_check; }),
      edited('missing links', (list) => { delete list.links; }),
      edited('key in capitals', (list) => { list.devices[0].key = list.devices[0].key.toUpperCase(); }),
      edited('short key', (list) => { list.devices[0].key = list.devices[0].key.slice(2); }),
      edited('certificate without padding', (list) => { list.devices[0].certificate = list.devices[0].certificate.replace(/=+$/, ''); }),
      edited('certificate with a line break', (list) => { list.devices[0].certificate = `${list.devices[0].certificate}\n`; }),
      edited('certificate too long', (list) => { list.devices[0].certificate = Buffer.alloc(2049, 1).toString('base64'); }),
      edited('host without an address', (list) => { delete list.devices[2].topic; }),
      edited('host without a recovery key', (list) => { delete list.devices[2].recovery; }),
      edited('client without a seed', (list) => { delete list.devices[0].seed; }),
      edited('empty name', (list) => { list.devices[0].name = ''; }),
      edited('name of 65 bytes', (list) => { list.devices[0].name = 'x'.repeat(65); }),
      edited('name of 64 bytes', (list) => { list.devices[0].name = 'é'.repeat(32); }, 'accepted'),
      edited('name with a line break', (list) => { list.devices[0].name = 'a\nb'; }),
      edited('name that reverses the text', (list) => { list.devices[0].name = 'a\u202eb'; }),
      edited('two devices with one key', (list) => { list.devices[1].key = list.devices[0].key; }),
      edited('two devices with one certificate', (list) => { list.devices[2].certificate = list.devices[0].certificate; }),
      edited('two hosts with one address', (list) => { list.devices[3].topic = list.devices[2].topic; }),
      edited('33 devices', (list) => { list.devices = many(33, (i) => ({ kind: 'watch', key: keyOf(`watch ${i}`) })); }),
      edited('32 devices', (list) => { list.devices = many(32, (i) => ({ kind: 'watch', key: keyOf(`watch ${i}`) })); }, 'accepted'),
      edited('65 removed devices', (list) => { list.removed = many(65, (i) => ({ key: keyOf(`gone ${i}`), certificate: fixed(`gone ${i}`).toString('hex') })); }),
      edited('64 removed devices', (list) => { list.removed = many(64, (i) => ({ key: keyOf(`gone ${i}`), certificate: fixed(`gone ${i}`).toString('hex') })); }, 'accepted'),
      edited('removed device without its certificate', (list) => { list.removed = [{ key: keyOf('gone') }]; }),
      edited('removed device with a short key', (list) => { list.removed = [{ ...gone('phone'), key: '00' }]; }),
      edited('33 links', (list) => { list.links = many(33, () => link('K1', 'K2A')); }),
      edited('32 links', (list) => { list.links = many(32, () => link('K1', 'K2A')); }, 'accepted'),
      edited('link with a short signature', (list) => { list.links = [{ ...link('K1', 'K2A'), signature: '00' }]; }),
      edited('certificate with spare bits', (list) => { list.devices[0].certificate = 'AAB='; }),
      edited('one certificate under a removed and a new key', (list) => { list.devices[1].certificate = list.devices[0].certificate; list.removed = [gone('laptop')]; }),
      ...['\u0000', '\u007f', '\u009f', '\u200b', '\u200f', '\u2028', '\u2060', '\u206f', '\ufeff', '\ud800'].map((letter) =>
        edited(`name with U+${letter.charCodeAt(0).toString(16).toUpperCase().padStart(4, '0')}`, (list) => { list.devices[0].name = `a${letter}b`; })),
      { ...judge('bytes that are not UTF-8', member('K1', 'V5'), { list: invalid, signature: account.signBytes(KEYS.K1, invalid) }, 'malformed'), list: undefined, list_hex: invalid.toString('hex') },
      judge('not an object', member('K1', 'V5'), signText('K1', '[]'), 'malformed'),
      judge('not JSON', member('K1', 'V5'), signText('K1', '{"format":1,'), 'malformed'),
      judge('byte order mark', member('K1', 'V5'), signText('K1', `\ufeff${text(V6)}`), 'malformed'),
      judge('131072 bytes', member('K1', 'V5'), signText('K1', text(V6).padEnd(131072)), 'accepted', { list: text(V6), spaces: 131072 - V6.list.length }),
      judge('131073 bytes', member('K1', 'V5'), signText('K1', text(V6).padEnd(131073)), 'too_large', { list: text(V6), spaces: 131073 - V6.list.length }),
    ],
    changes: changes(),
    may_merge: [
      ['signed with the key one trusts', 'K1', V6_OTHER, true],
      ['signed with another key that the words give', 'K2B', V6A, true],
      ['words changed there', 'K2B', V6N, true, PORTUGUESE],
      ['words changed there, but the old ones typed', 'K2B', V6N, false],
      ['signed by a stranger, with a seed that fits nothing', 'K2B', make('STRANGER', content(6, 'K1', [client('laptop', 'K1'), client('tablet', 'K1')])), false],
      ['seed that does not open', 'K2B', make('STRANGER', content(6, 'K1', [client('laptop', 'K1', { seed: 'ab'.repeat(64) })])), false],
      ['seed under a key of low order', 'K2B', make('STRANGER', content(6, 'K1', [client('laptop', 'K1', { seed: '00'.repeat(64) })])), false],
      ['signed by a stranger, without this device', 'K2B', make('STRANGER', content(6, 'K1', [client('tablet', 'K1')])), false],
      ['this device is present and removed', 'K2B', make('K2A', content(6, 'K2A', everyone('K2A'), { removed: [gone('laptop')] })), false],
      ['signed with the key one trusts, without this device', 'K1', make('K1', content(6, 'K1', [client('tablet', 'K1')])), true],
      ['wrong signature', 'K1', { list: V6_OTHER.list, signature: V6.signature }, false],
    ].map(([name, key, signed, expect, words = WORDS]) => ({ name, words, private: secretOf('laptop').toString('hex'), key: publicKey(key).toString('hex'), list: text(signed), signature: signed.signature.toString('hex'), expect })),
    merge: merges(),
  };
}

// ask: what the app must ask first. drop: whom the person then sends away. No expect: nothing to merge.
function merges() {
  const none = { added: [], removed: [] };
  const keys = (names) => names.map((name) => keyOf(name));
  const row = (name, mine, theirs, ask, drop, expect) => ({
    name, mine: text(mine), theirs: text(theirs), ask: { added: keys(ask.added), removed: keys(ask.removed), nothing: expect === undefined },
    stays: Object.fromEntries([...keys([...ask.added, ...ask.removed]).map((key) => [key, true]), ...keys(drop).map((key) => [key, false])]),
    expect: expect && (expect.error ? expect : { ...expect, devices: keys(expect.devices), removed: keys(expect.removed) }),
  });
  const twice = make('K1', content(6, 'K1', [...everyone('K1'), client('tablet', 'K1', { key: keyOf('tablet again') })]));
  const stolen = make('K1', content(9, 'K1', [client('laptop', 'K1'), client('attic', 'K1', { key: keyOf('stranger') })], { removed: [gone('attic')] }));
  const lonely = (version) => make('K1', content(version, 'K1', [client('laptop', 'K1')], { removed: [gone('phone'), gone('attic'), gone('desk')] }));
  const full = (side, more = []) => make('K1', content(6, 'K1', [...everyone('K1'), ...more], {
    removed: many(64, (i) => ({ key: keyOf(`${side} ${i}`), certificate: fixed(side).toString('hex') })), links: many(32, (i) => ({ ...link('K1', 'K3'), from: fixed(`${side} ${i}`).toString('hex') })),
  }));
  return [
    row('a list that is only behind', V6A, V5, none, []),
    row('behind, after new words', V6N, V5, none, []),
    row('behind, but with the same version', V6A, make('K1', content(6, 'K1', everyone('K1'))), none, [], { version: 7, devices: ['laptop', 'desk', 'attic'], removed: ['phone'], links: 1, signer: 'mine' }),
    row('behind, but with a higher version', V6A, make('K1', content(99, 'K1', everyone('K1'))), none, [], { version: 100, devices: ['laptop', 'desk', 'attic'], removed: ['phone'], links: 1, signer: 'mine' }),
    row('a device added there', V6A, V6, { added: ['tablet'], removed: [] }, [], { version: 7, devices: ['laptop', 'desk', 'attic', 'tablet'], removed: ['phone'], links: 1, signer: 'mine' }),
    { ...row('a device added there, not shown', V6A, V6, { added: ['tablet'], removed: [] }, [], { error: 'undecided' }), stays: {} },
    row('a removal of a device that is unknown here', V6, make('K1', content(5, 'K1', everyone('K1'), { removed: [gone('tablet again')] })), none, [], { version: 7, devices: ['laptop', 'phone', 'desk', 'attic', 'tablet'], removed: ['tablet again'], links: 0, signer: 'mine' }),
    row('the same, seen from there', V6, V6A, { added: [], removed: ['phone'] }, ['phone'], { version: 7, devices: ['laptop', 'desk', 'attic', 'tablet'], removed: ['phone'], links: 1, signer: 'theirs' }),
    row('a device added there, not wanted', V6A, V6, { added: ['tablet'], removed: [] }, ['tablet'], { version: 7, devices: ['laptop', 'desk', 'attic'], removed: ['phone', 'tablet'], links: 1, signer: 'mine' }),
    row('two changes under one key', V6, V6_OTHER, { added: [], removed: ['attic'] }, ['attic'], { version: 7, devices: ['laptop', 'phone', 'desk', 'tablet'], removed: ['attic'], links: 0, signer: 'new' }),
    row('the same, seen from there', V6_OTHER, V6, { added: ['tablet'], removed: [] }, [], { version: 7, devices: ['laptop', 'phone', 'desk', 'tablet'], removed: ['attic'], links: 0, signer: 'new' }),
    row('a removal there that the person refuses', V6, V6_OTHER, { added: [], removed: ['attic'] }, [], { version: 7, devices: ['laptop', 'phone', 'desk', 'attic', 'tablet'], removed: [], links: 0, signer: 'mine' }),
    row('two replacements of the key', V6A, V6B, { added: ['tablet'], removed: ['laptop'] }, ['laptop'], { version: 7, devices: ['desk', 'attic', 'tablet'], removed: ['laptop', 'phone'], links: 2, signer: 'new' }),
    row('a new key there, with a device that is not wanted', V5, V6B, { added: ['tablet'], removed: ['laptop'] }, ['tablet', 'laptop'], { version: 7, devices: ['phone', 'desk', 'attic'], removed: ['laptop', 'tablet'], links: 1, signer: 'new' }),
    row('two replacements that removed the same device', V6A, make('K2B', content(5, 'K2B', without('phone', 'K2B'), { removed: [gone('phone')], links: [link('K1', 'K2B')] })), none, [],
      { version: 7, devices: ['laptop', 'desk', 'attic'], removed: ['phone'], links: 2, signer: 'new' }),
    row('joined again there, the new key stays', V6, twice, { added: ['tablet again'], removed: [] }, ['tablet'], { version: 7, devices: ['laptop', 'phone', 'desk', 'attic', 'tablet again'], removed: ['tablet'], links: 0, signer: 'mine' }),
    row('joined again there, the old key stays', V6, twice, { added: ['tablet again'], removed: [] }, ['tablet again'], { version: 7, devices: ['laptop', 'phone', 'desk', 'attic', 'tablet'], removed: ['tablet again'], links: 0, signer: 'new' }),
    row('joined again there, both keys', V6, twice, { added: ['tablet again'], removed: [] }, [], { error: 'undecided' }),
    row('a stranger behind the certificate of a removed host', V6A, stolen, { added: ['stranger'], removed: ['attic'] }, ['stranger'], { version: 10, devices: ['laptop', 'desk', 'attic'], removed: ['phone', 'stranger'], links: 1, signer: 'mine' }),
    { ...row('the same, but the new key was not shown', V6A, stolen, { added: ['stranger'], removed: ['attic'] }, [], { error: 'undecided' }), stays: { [keyOf('attic')]: true } },
    row('an old key that removes everybody else', V6A, lonely(9), { added: [], removed: ['desk', 'attic'] }, [], { version: 10, devices: ['laptop', 'desk', 'attic'], removed: ['phone'], links: 1, signer: 'mine' }),
    row('a version 2^20 higher', V6A, lonely(6 + 2 ** 20), { added: [], removed: ['desk', 'attic'] }, [], { version: 7 + 2 ** 20, devices: ['laptop', 'desk', 'attic'], removed: ['phone'], links: 1, signer: 'mine' }),
    row('a version more than 2^20 higher', V6A, lonely(7 + 2 ** 20), { added: [], removed: ['desk', 'attic'] }, [], { error: 'version_limit' }),
    row('no version left', make('K1', content(2 ** 31 - 2, 'K1', everyone('K1'))), lonely(2 ** 31 - 1), { added: [], removed: ['phone', 'desk', 'attic'] }, [], { error: 'version_limit' }),
    row('more removed devices and links than fit', full('ours'), full('theirs', [client('tablet', 'K1')]), { added: ['tablet'], removed: [] }, ['tablet'], {
      version: 7, devices: ['laptop', 'phone', 'desk', 'attic'], removed: [...many(63, (i) => `ours ${i + 1}`), 'tablet'], links: 32, first_link: fixed('ours 0').toString('hex'), signer: 'new',
    }),
  ];
}
const HOST_AS_CLIENT = make('K1', content(6, 'K1', [client('laptop', 'K1'), client('phone', 'K1'), client('desk', 'K1')]));
function changes() {
  const row = (name, before, after, pair, unpair) => ({ name, before: before && text(before), after: text(after), pair: pair.map(fingerprint), unpair: unpair.map(fingerprint) });
  const again = make('K1', content(7, 'K1', [client('laptop', 'K1'), client('phone', 'K1', { key: keyOf('phone again') }), host('desk', 'K1')], { removed: [gone('phone')] }));
  return [
    row('a host that just joined pairs clients only', null, V5, ['laptop', 'phone'], []),
    row('a new client', V5, V6, ['tablet'], []),
    row('a removed client', V5, V6A, [], ['phone']),
    row('a host that joined later still removes it', null, V6A, ['laptop'], ['phone']),
    row('a removed host loses a pairing it may also have', V5, V6_OTHER, [], ['attic']),
    row('one removed and one new', V5, V6B, ['tablet'], ['laptop']),
    row('missing without being listed as removed', V5, make('K1', content(6, 'K1', without('phone', 'K1'))), [], ['phone']),
    row('both present and removed', V5, make('K1', content(6, 'K1', everyone('K1'), { removed: [gone('phone')] })), [], ['phone']),
    row('added and removed in the same change', V5, make('K1', content(6, 'K1', [...everyone('K1'), client('tablet', 'K1')], { removed: [gone('tablet')] })), [], ['tablet']),
    row('came back with a new key', V5, again, ['phone'], []),
    row('a removal acts once', V6A, make('K2A', content(8, 'K2A', without('phone', 'K2A'), { removed: [gone('phone')] })), [], []),
    row('a client that became a host', V5, make('K1', content(6, 'K1', [client('laptop', 'K1'), { ...host('desk', 'K1'), name: 'phone', certificate: CERTIFICATES.phone }])), [], ['phone']),
    row('new words, nobody removed', V5, V6N, [], []),
    row('a host that became a client under the same key', V5, HOST_AS_CLIENT, [], []),
  ];
}

const TAKEOVER = make('STRANGER', content(9, 'K1', everyone('K1')));
const request = (type, name, extra) => ({ type, id: id(name), ts: NOW, ...extra });
const carry = (signed) => ({ list: signed.list.toString('base64'), signature: signed.signature.toString('hex') });
const seal = (from, to, message, name = `${from} ${to} ${message.id ?? message.reply_to}`) =>
  account.sealDevice({ from: secretOf(from), to: Buffer.from(keyOf(to), 'hex'), nonce: nonce(name), text: typeof message === 'string' ? message : JSON.stringify(message) }).toString('hex');

function envelopes() {
  const ring = request('ring', 'ring', { list_version: 5 });
  const good = seal('laptop', 'desk', ring);
  const bytes = Buffer.from(good, 'hex');
  const open = (name, envelope, expect, extra) => ({ name, private: secretOf('desk').toString('hex'), envelope, ...extra, ...expect });
  const unreadable = { error: 'unreadable' };
  const at = (index) => ({ envelope: flip(bytes, index).toString('hex') });
  const lowOrder = Buffer.concat([Buffer.of(1), Buffer.alloc(32), bytes.subarray(33)]).toString('hex');
  const answer = { reply_to: id('ring'), code: 'ring_ok', list_version: 5, network: '1;v4=mapped;v6=none', addresses: [{ ip: '203.0.113.7', port: 47989 }] };
  const read = (name, envelope, expect, extra) => ({ name, private: secretOf('laptop').toString('hex'), host: keyOf('desk'), id: id('ring'), envelope, ...extra, ...expect });
  const sealed = client('laptop', 'K1').seed;
  const forHost = recoveryFor('desk', 'K1');
  return {
    seal: [{ from: secretOf('laptop').toString('hex'), to: keyOf('desk'), nonce: nonce(`laptop desk ${ring.id}`).toString('hex'), text: JSON.stringify(ring), envelope: good }],
    open: [
      open('good', good, { sender: keyOf('laptop'), text: JSON.stringify(ring) }),
      open('for another host', good, unreadable, { private: secretOf('attic').toString('hex') }),
      open('sent back to its sender', good, unreadable, { private: secretOf('laptop').toString('hex') }),
      open('changed version', '', unreadable, at(0)),
      open('changed sender', '', unreadable, at(1)),
      open('changed nonce', '', unreadable, at(33)),
      open('changed text', '', unreadable, at(45)),
      open('changed tag', '', unreadable, at(-1)),
      open('cut short', bytes.subarray(0, -1).toString('hex'), unreadable),
      open('shorter than its header', bytes.subarray(0, 60).toString('hex'), unreadable),
      open('empty', '', unreadable),
      open('sender key of low order', lowOrder, unreadable),
      open('196609 bytes', '01', { error: 'too_large' }, { zeros: 196608 }),
      open('196608 bytes of nothing', '01', unreadable, { zeros: 196607 }),
    ],
    answer: [
      read('good', seal('desk', 'laptop', answer), { expect: 'ring_ok' }),
      read('answer to another request', seal('desk', 'laptop', { ...answer, reply_to: id('older') }), { error: 'wrong_answer' }),
      read('answer from another host', seal('attic', 'laptop', answer), { error: 'wrong_sender' }),
      read('the request itself', good, unreadable),
      read('a request instead of an answer', seal('desk', 'laptop', ring), { error: 'wrong_answer' }),
    ],
    secret: [
      { name: 'seed', type: 'seed', private: secretOf('laptop').toString('hex'), sealed, ephemeral: fixed('ephemeral laptop K1').toString('hex'), secret: SEEDS.K1.toString('hex') },
      { name: 'recovery key', type: 'host-recovery', private: secretOf('desk').toString('hex'), sealed: forHost, ephemeral: fixed('ephemeral desk K1').toString('hex'), secret: account.recoveryKey(SEEDS.K1).toString('hex') },
      { name: 'one opened as the other', type: 'seed', private: secretOf('desk').toString('hex'), sealed: forHost, error: 'unreadable' },
      { name: 'of another device', type: 'seed', private: secretOf('phone').toString('hex'), sealed, error: 'unreadable' },
      { name: 'recovery key of another host', type: 'host-recovery', private: secretOf('attic').toString('hex'), sealed: forHost, error: 'unreadable' },
      { name: 'changed byte', type: 'seed', private: secretOf('laptop').toString('hex'), sealed: flip(Buffer.from(sealed, 'hex'), 40).toString('hex'), error: 'unreadable' },
      { name: 'key of low order', type: 'seed', private: secretOf('laptop').toString('hex'), sealed: '00'.repeat(64), error: 'unreadable' },
    ],
    addresses: {
      given: [
        { ip: '203.0.113.7', port: 47989 }, { ip: '192.168.1.5', port: 1 }, { ip: '100.64.0.9', port: 65535 }, { ip: '2001:db8::7', port: 47989 }, { ip: 'fd00::7', port: 47989 },
        { ip: '127.0.0.1', port: 47989 }, { ip: '0.0.0.0', port: 47989 }, { ip: '169.254.1.1', port: 47989 }, { ip: '224.0.0.251', port: 47989 }, { ip: '255.255.255.255', port: 47989 },
        { ip: '::1', port: 47989 }, { ip: '::', port: 47989 }, { ip: '::ffff:127.0.0.1', port: 47989 }, { ip: 'fe80::1', port: 47989 }, { ip: 'fe80::1%eth0', port: 47989 }, { ip: 'ff02::1', port: 47989 },
        { ip: 'example.com', port: 47989 }, { ip: '203.0.113.8', port: 0 }, { ip: '203.0.113.8', port: 65536 }, { ip: '203.0.113.8', port: '47989' }, { ip: '203.0.113.08', port: 47989 }, { port: 47989 }, null,
      ],
      usable: 5,
    },
  };
}

const WITH_WATCH = make('K1', content(5, 'K1', [...everyone('K1'), { kind: 'watch', key: keyOf('watch') }]));
function hosts() {
  const step = (name, from, message, code, extra) => ({ name, now: NOW, envelope: seal(from, 'desk', message, name), code, ...extra });
  const run = (name, key, list, steps) => ({ name, private: secretOf('desk').toString('hex'), key: publicKey(key).toString('hex'), list: text(list), steps });
  const ring = request('ring', 'one', { list_version: 5 });
  return [
    run('requests', 'K1', WITH_WATCH, [
      step('a client rings', 'laptop', ring, 'ring_ok'),
      step('the same request again', 'laptop', ring, 'replay'),
      step('the same id from another client', 'phone', ring, 'ring_ok'),
      step('a host rings', 'attic', request('ring', 'two'), 'not_allowed'),
      step('a host sends a list', 'attic', request('list', 'three', carry(V6)), 'not_allowed'),
      step('a device of an unknown kind rings', 'watch', request('ring', 'watch'), 'not_allowed'),
      step('a stranger rings', 'tablet', request('ring', 'four'), 'unknown_sender'),
      step('a stranger asks for the list', 'tablet', request('list', 'five'), 'unknown_sender'),
      step('a client asks for the list', 'laptop', request('list', 'six'), 'current', { attach: true }),
      step('unknown type', 'laptop', request('dance', 'seven'), 'unknown_type'),
      step('clock 600 s behind', 'laptop', { ...ring, id: id('eight'), ts: NOW - 600 }, 'ring_ok'),
      step('clock 601 s behind', 'laptop', { ...ring, id: id('nine'), ts: NOW - 601 }, 'clock'),
      step('clock 601 s ahead', 'laptop', { ...ring, id: id('ten'), ts: NOW + 601 }, 'clock'),
      step('no id', 'laptop', { type: 'ring', ts: NOW }, null, { error: 'malformed' }),
      step('time as text', 'laptop', { ...ring, id: id('eleven'), ts: `${NOW}` }, null, { error: 'malformed' }),
      step('an answer instead of a request', 'laptop', { reply_to: id('one'), code: 'ring_ok' }, null, { error: 'malformed' }),
      step('not JSON', 'laptop', '\u0000', null, { error: 'malformed' }),
    ]),
    run('a request from the future is remembered as long as it is valid', 'K1', V5, [
      step('sent 600 s ahead', 'laptop', { ...ring, ts: NOW + 600 }, 'ring_ok'),
      step('again after 1200 s', 'laptop', { ...ring, ts: NOW + 600 }, 'replay', { now: NOW + 1200 }),
      step('again after 1201 s', 'laptop', { ...ring, ts: NOW + 600 }, 'clock', { now: NOW + 1201 }),
    ]),
    run('too many requests of one client', 'K1', V5, [
      ...many(64, (i) => step(`request ${i}`, 'laptop', { ...ring, id: id(`many ${i}`) }, 'ring_ok')),
      step('request 65', 'laptop', { ...ring, id: id('many 64') }, 'busy'),
      step('another client is not affected', 'phone', ring, 'ring_ok'),
      step('later', 'laptop', { ...ring, id: id('many 65'), ts: NOW + 601 }, 'ring_ok', { now: NOW + 601 }),
    ]),
    run('lists', 'K1', V5, [
      step('a new client brings the list that adds it', 'tablet', request('list', 'one', carry(V6)), 'accepted', { version: 6 }),
      step('now it may ring', 'tablet', request('ring', 'two'), 'ring_ok'),
      step('an older list is answered with the newer', 'laptop', request('list', 'three', carry(V5)), 'older', { attach: true, version: 6 }),
      step('another list of the same version', 'laptop', request('list', 'four', carry(V6_OTHER)), 'conflict', { attach: true, version: 6 }),
      step('the same list', 'laptop', request('list', 'five', carry(V6)), 'same', { version: 6 }),
      step('wrong signature', 'laptop', request('list', 'six', { ...carry(V7), signature: carry(V6).signature }), 'bad_signature', { attach: true, version: 6 }),
      step('newer format', 'laptop', request('list', 'seven', carry(signText('K1', '{"format":2}'))), 'newer_format', { attach: true, version: 6 }),
      step('a higher list signed by a stranger', 'laptop', request('list', 'fifteen', carry(TAKEOVER)), 'unknown_key', { attach: true, version: 6, key: publicKey('K1').toString('hex') }),
      step('the same from a stranger', 'stranger', request('list', 'sixteen', carry(TAKEOVER)), 'unknown_sender', { version: 6, key: publicKey('K1').toString('hex') }),
      step('list without a signature', 'laptop', request('list', 'eight', { list: carry(V7).list }), null, { error: 'malformed', version: 6 }),
      step('two replacements of the key later', 'tablet', request('list', 'nine', carry(V7)), 'accepted', { version: 7, key: publicKey('K3').toString('hex') }),
      step('a removed client rings', 'laptop', request('ring', 'ten'), 'unknown_sender'),
      step('a removed client brings an old list and learns nothing', 'laptop', request('list', 'eleven', carry(V6)), 'unknown_sender', { version: 7 }),
      step('it brings another list of this version', 'laptop', request('list', 'twelve', carry(make('K3', content(7, 'K3', [client('laptop', 'K3')])))), 'unknown_sender', { version: 7 }),
      step('it brings a list that is wrong', 'laptop', request('list', 'thirteen', carry(signText('K1', '{}'))), 'unknown_sender', { version: 7 }),
      step('it brings a newer list without itself', 'phone', request('list', 'fourteen', carry(V8)), 'accepted', { version: 8, left: true }),
    ]),
    run('the clock of a stranger counts too', 'K1', V5, [
      step('a good list, 601 s late', 'tablet', request('list', 'late', { ...carry(V6), ts: NOW - 601 }), 'clock', { version: 5 }),
      step('the id of a stranger is not remembered', 'tablet', request('list', 'late', carry(V5)), 'unknown_sender'),
      step('so it may come again', 'tablet', request('list', 'late', carry(V6)), 'accepted', { version: 6 }),
    ]),
    run('a host that is no host any more', 'K1', V5, [step('its key as a client', 'laptop', request('list', 'client', carry(HOST_AS_CLIENT)), 'accepted', { version: 6, left: true })]),
    run('a client removed at another computer is not known here yet', 'K2B', V6B, [
      step('the list of the other side', 'laptop', request('list', 'one', carry(V6A)), 'unknown_sender', { version: 6 }),
      step('the repaired list', 'tablet', request('list', 'two', carry(V7)), 'accepted', { version: 7 }),
    ]),
  ];
}

// The same certificate, but encoding it again gives other bytes
const LONG_LENGTH = ((der) => Buffer.concat([Buffer.of(0x30, 0x83, 0), der.subarray(2)]))(Buffer.from(CERTIFICATES.tablet, 'base64')).toString('base64');
const CODE = '7KQM-4XWT-9RBC-2HNP-VD5E';
function joins() {
  const keys = account.joinKeys(CODE);
  const device = (name, kind = 'client') => ({ kind, name, certificate: CERTIFICATES[name], key: keyOf(name), ...(kind === 'host' && { topic: account.topicOf(listenOf(name)) }) });
  const join = (name, who = device(name)) => JSON.stringify({ type: 'join', id: id(name), commit: account.joinCommit(fixed(`open ${name}`)), device: who });
  const open = (name, secret = name) => JSON.stringify({ type: 'open', id: id(name), nonce: fixed(`open ${secret}`).toString('hex') });
  const waiting = JSON.stringify({ reply_to: id('tablet'), code: 'waiting', nonce: fixed('waiting').toString('hex'), account: publicKey('K1').toString('hex') });
  const sealTo = (key, message, name) => account.sealShared({ kind: 2, key, nonce: nonce(name), text: message }).toString('hex');
  const step = (name, message, expect, extra) => ({ name, at: 30, envelope: sealTo(keys.request, message, name), ...extra, ...expect });
  const run = (name, steps) => ({ name, code: CODE, waiting, steps: steps.map((entry, i) => ({ ...entry, name: entry.name ?? `step ${i}` })) });
  const number = account.joinCheck(Buffer.from(join('tablet')), Buffer.from(waiting), fixed('open tablet'));
  const refused = { expect: 'refused' };
  const [first, second] = [step('join', join('tablet'), { expect: 'waiting' }), step('open', open('tablet'), { expect: 'waiting', check: number })];
  // The side of the new device. Its answers are sealed with the other key.
  const answer = (code, extra) => JSON.stringify({ reply_to: id('tablet'), code, ...extra });
  const got = (name, message, expect) => ({ name, envelope: sealTo(keys.answer, message, `answer ${name}`), ...expect });
  const side = (name, steps, who = device('tablet')) => ({
    name, code: CODE, join: join('tablet', who), nonce: fixed('open tablet').toString('hex'), private: secretOf(who.name).toString('hex'), steps,
  });
  const ended = { expect: 'ended' };
  const wait = got('waiting', waiting, { expect: 'waiting', check: number });
  const finish = (name, signed, expect, who) => side(name, [who ? { ...wait, check: joinNumber(who) } : wait, got('joined', answer('joined', carry(signed)), { expect })], who);
  const joinNumber = (who) => account.joinCheck(Buffer.from(join('tablet', who)), Buffer.from(waiting), fixed('open tablet'));
  const withTablet = (seed, extra) => content(6, seed, [client('tablet', 'K1')], extra);
  return {
    keys: { code: CODE, listen: keys.listen.toString('hex'), topic: account.topicOf(keys.listen), request: keys.request.toString('hex'), answer: keys.answer.toString('hex') },
    commit: { nonce: fixed('open tablet').toString('hex'), commit: account.joinCommit(fixed('open tablet')) },
    check: { join: join('tablet'), waiting, nonce: fixed('open tablet').toString('hex'), check: number },
    receive: [
      run('approved', [first, step('join again with another nonce', join('tablet'), { expect: 'waiting' }), second, step('after the approval', open('tablet'), { expect: 'joined', check: number }, { approved_at: 30 })]),
      run('approved in the last second', [first, second, step('110 s later', open('tablet'), { expect: 'joined', check: number }, { at: 700, approved_at: 590 }), step('120 s later', open('tablet'), refused, { at: 710, approved_at: 590 })]),
      run('approved early', [first, second, step('119 s later', open('tablet'), { expect: 'joined', check: number }, { at: 149, approved_at: 30 }), step('120 s later', open('tablet'), refused, { at: 150, approved_at: 30 })]),
      run('another message after the approval', [first, step('another device', join('phone'), refused, { approved_at: 30 }), step('the right one is too late', open('tablet'), refused, { approved_at: 30 })]),
      run('a host joins', [step('join', join('desk', device('desk', 'host')), { expect: 'waiting' })]),
      run('a second device with the same code', [first, step('another device', join('phone'), refused), step('the first one, afterwards', open('tablet'), refused)]),
      run('the same id with another key', [first, step('changed', join('tablet', { ...device('tablet'), key: keyOf('phone') }), refused)]),
      run('opened with another number than promised', [first, step('open', open('tablet', 'phone'), refused), step('the right one is too late', open('tablet'), refused)]),
      run('opened under another id', [first, step('open', open('tablet').replace(id('tablet'), id('phone')), refused)]),
      run('promise that is none', [step('join', join('tablet').replace(/"commit":"../, '"commit":"'), refused)]),
      run('key of low order', [step('join', join('tablet', { ...device('tablet'), key: '00'.repeat(32) }), refused)]),
      run('name of 65 bytes', [step('join', join('tablet', { ...device('tablet'), name: 'x'.repeat(65) }), refused)]),
      run('not JSON does nothing', [step('text', 'hello', { error: 'malformed' }), first]),
      run('opened before joining', [step('open', open('tablet'), refused), step('join', join('tablet'), refused)]),
      run('in the last second', [{ ...first, at: 599 }, { ...second, at: 600, expect: 'refused', check: undefined }]),
      run('without the code', [step('wrong key', join('tablet'), { error: 'unreadable' }, { envelope: sealTo(account.joinKeys('7KQM-4XWT-9RBC-2HNP-VD5F').request, join('tablet'), 'wrong') }), first]),
      run('an answer sent back as a request', [step('reflected', waiting, { error: 'unreadable' }, { envelope: sealTo(keys.answer, waiting, 'reflected') })]),
      run('a recovery message at the address of a join', [step('kind 3', '', { error: 'unreadable' }, { envelope: account.sealShared({ kind: 3, key: keys.request, nonce: nonce('kind'), text: join('tablet') }).toString('hex') })]),
      run('unknown kind of device', [step('join', join('tablet', { ...device('tablet'), kind: 'watch' }), refused)]),
      run('host without an address', [step('join', join('desk', device('desk')).replace('"kind":"client"', '"kind":"host"'), refused)]),
      run('certificate that is none', [step('join', join('tablet', { ...device('tablet'), certificate: 'AAAA' }), refused)]),
      run('certificate with a longer length field than needed', [step('join', join('tablet', { ...device('tablet'), certificate: LONG_LENGTH }), refused)]),
      run('certificate followed by other bytes', [step('join', join('tablet', { ...device('tablet'), certificate: Buffer.concat([Buffer.from(CERTIFICATES.tablet, 'base64'), Buffer.alloc(3)]).toString('base64') }), refused)]),
    ],
    answer: [
      finish('good', V6, 'accepted'),
      finish('a host', V5, 'accepted', device('desk', 'host')),
      side('waiting twice', [wait, wait, got('joined', answer('joined', carry(V6)), { expect: 'accepted' })]),
      side('another waiting, made to give a number of its choice', [wait, got('second', waiting.replace(fixed('waiting').toString('hex'), fixed('chosen').toString('hex')), ended), { ...wait, ...ended, check: undefined }]),
      side('another waiting, of another account', [wait, got('second', waiting.replace(publicKey('K1').toString('hex'), publicKey('STRANGER').toString('hex')), ended)]),
      side('joined without waiting', [got('joined', answer('joined', carry(V6)), ended)]),
      side('waiting without a number', [got('waiting', answer('waiting', { account: publicKey('K1').toString('hex') }), ended), { ...wait, ...ended, check: undefined }]),
      side('a wrong list, then the right one', [wait, got('wrong', answer('joined', carry(V5)), ended), got('joined', answer('joined', carry(V6)), ended)]),
      side('refused', [wait, got('refused', answer('refused'), ended), { ...wait, ...ended, check: undefined }]),
      side('answer to another join', [got('waiting', waiting.replace(id('tablet'), id('phone')), { error: 'wrong_answer' }), wait]),
      side('its own request sent back', [{ name: 'join', envelope: sealTo(keys.request, join('tablet'), 'back'), error: 'unreadable' }, wait]),
      finish('wrong signature', { list: V6.list, signature: V5.signature }, 'ended'),
      finish('list of another account', make('STRANGER', withTablet('K1')), 'ended'),
      finish('list that leads to another account', make('STRANGER', withTablet('K1', { links: [link('K1', 'STRANGER')] })), 'ended'),
      finish('list without the new device', V5, 'ended'),
      finish('list with another certificate for it', make('K1', content(6, 'K1', [client('tablet', 'K1', { certificate: CERTIFICATES.phone })])), 'ended'),
      finish('list with another kind for it', make('K1', content(6, 'K1', [{ ...host('desk', 'K1'), key: keyOf('tablet'), certificate: CERTIFICATES.tablet }])), 'ended'),
      finish('a host recorded as a client', make('K1', content(6, 'K1', [client('desk', 'K1', { topic: account.topicOf(listenOf('desk')), recovery: recoveryFor('desk', 'K1') })])), 'ended', device('desk', 'host')),
      finish('list with another address for it', make('K1', content(6, 'K1', [host('desk', 'K1', { topic: account.topicOf(listenOf('attic')) })])), 'ended', device('desk', 'host')),
      finish('list that also removes it', make('K1', withTablet('K1', { removed: [gone('tablet')] })), 'ended'),
      finish('recovery key that is not of this account', make('K1', content(6, 'K1', [host('desk', 'K3')])), 'ended', device('desk', 'host')),
      finish('seed that is not of this account', make('K1', content(6, 'K1', [client('tablet', 'K3')])), 'ended'),
    ],
  };
}

function recoveries() {
  const { request: key, listen } = account.recoveryKeys(account.recoveryKey(SEEDS.K1));
  const deviceKey = Buffer.from(keyOf('tablet'), 'hex');
  const message = (signer, extra) => JSON.stringify({
    type: 'recover', id: id('recover'), key: keyOf('tablet'), signature: account.signRecovery(signer, Buffer.from(id('recover'), 'hex'), deviceKey), ...extra,
  });
  const seal3 = (text, name, shared = { kind: 3, key }) => account.sealShared({ ...shared, nonce: nonce(name), text }).toString('hex');
  const row = (name, envelope, expect) => ({ name, private: secretOf('desk').toString('hex'), key: publicKey('K1').toString('hex'), list: text(V5), envelope, ...expect });
  const good = message(KEYS.K1);
  const reply = (name, from, signed, expect, extra) => ({
    name, private: secretOf('tablet').toString('hex'), key: publicKey('K1').toString('hex'), id: id('recover'),
    envelope: seal(from, 'tablet', { reply_to: id('recover'), code: 'recovered', ...carry(signed), ...extra }, `recovered ${name}`), ...expect,
  });
  return {
    keys: { seed: SEEDS.K1.toString('hex'), recovery: account.recoveryKey(SEEDS.K1).toString('hex'), check: account.recoveryCheck(account.recoveryKey(SEEDS.K1)), listen: listen.toString('hex'), topic: account.topicOf(listen), request: key.toString('hex') },
    receive: [
      row('good', seal3(good, 'good'), { expect: 'recovered' }),
      row('wrong words', seal3(message(account.accountKey('river candy oxygen salute jacket', SEEDS.K1)), 'words'), { expect: 'wrong_words' }),
      row('signature for another key', seal3(message(KEYS.K1, { key: keyOf('phone') }), 'other'), { expect: 'wrong_words' }),
      row('signature for another request', seal3(message(KEYS.K1, { id: id('other') }), 'id'), { expect: 'wrong_words' }),
      row('wrong code', seal3(good, 'code', { kind: 3, key: account.recoveryKeys(account.recoveryKey(SEEDS.K3)).request }), { error: 'unreadable' }),
      row('sent as a join', seal3(good, 'join', { kind: 2, key }), { error: 'unreadable' }),
      row('no signature', seal3(message(KEYS.K1, { signature: undefined }), 'none'), { error: 'malformed' }),
      row('196609 bytes', '03', { zeros: 196608, error: 'too_large' }),
    ],
    answer: [
      reply('good', 'desk', V5, { expect: 'recovered' }),
      reply('wrong words', 'desk', V5, { expect: 'wrong_words' }, { code: 'wrong_words' }),
      reply('answer to another request', 'desk', V5, { error: 'wrong_answer' }, { reply_to: id('other') }),
      reply('wrong signature', 'desk', V5, { error: 'bad_signature' }, { signature: '00'.repeat(64) }),
      reply('list of another account', 'desk', make('STRANGER', content(5, 'K1', everyone('K1'))), { error: 'bad_signature' }),
      reply('list that leads to another account', 'desk', make('STRANGER', content(5, 'K1', everyone('K1'), { links: [link('K1', 'STRANGER')] })), { error: 'bad_signature' }),
      reply('from a client of the list', 'phone', V5, { error: 'wrong_sender' }),
      reply('from a stranger', 'stranger', V5, { error: 'wrong_sender' }),
      reply('from a device of an unknown kind', 'watch', WITH_WATCH, { error: 'wrong_sender' }),
    ],
  };
}

function codes() {
  const seed = SEEDS.K1;
  const sheet = account.recoveryCode(seed);
  const typo = `${sheet.slice(0, 10)}${sheet[10] === 'X' ? 'Y' : 'X'}${sheet.slice(11)}`;
  const zero = account.recoveryCode(Buffer.alloc(16));
  const badWords = { error: 'bad_words' };
  const badCode = { error: 'bad_code' };
  return {
    words: [
      { input: WORDS, expect: WORDS },
      { input: '  River, CANDY\n oxygen-salute   jungle ', expect: WORDS },
      { input: 'Alicate englobar MADRINHA pilastra vetorial', expect: PORTUGUESE },
      { input: 'river candy oxygen salute', ...badWords },
      { input: `${WORDS} river`, ...badWords },
      { input: 'river candy oxygen salute jungl', ...badWords },
      { input: '', ...badWords },
    ],
    account: Object.entries(SEEDS).map(([name, value]) => ({ words: wordsOf(name), seed: value.toString('hex'), private: KEYS[name].toString('hex'), key: publicKey(name).toString('hex') })),
    recovery: [
      { input: sheet, printed: sheet, seed: seed.toString('hex') },
      { input: zero.toLowerCase().replaceAll('0', 'o').replaceAll('1', 'l').replaceAll('-', ' '), printed: zero, seed: '00'.repeat(16) },
      { input: typo, ...badCode },
      { input: sheet.slice(0, -1), ...badCode },
      { input: `${sheet}0`, ...badCode },
      { input: `U${sheet.slice(1)}`, ...badCode },
      { input: CODE, ...badCode },
    ],
    join: [
      { input: '7kqm 4xwt 9rbc 2hnp vd5e', expect: CODE.replaceAll('-', '') },
      { input: 'OIL0-1111-1111-1111-1111', expect: '01101111111111111111' },
      { input: '7KQM-4XWT-9RBC-2HNP-VD5U', ...badCode },
      { input: '7KQM-4XWT-9RBC-2HNP-VD5', ...badCode },
      { input: sheet, ...badCode },
    ],
  };
}

function mailbox() {
  const secret = listenOf('desk').toString('hex');
  const topic = account.topicOf(listenOf('desk'));
  const upgrade = { upgrade: 'websocket', authorization: `Bearer ${secret}` };
  const listen = (name, status, headers, path = `/v1/${topic}`) => ({ name, method: 'GET', path, headers: { ...upgrade, ...headers }, status });
  const post = (name, status, extra) => ({ name, method: 'POST', path: `/v1/${topic}`, headers: {}, length: 61, status, ...extra });
  return {
    topic: { secret, topic },
    // status 0: not refused yet. A listener then gets 101; a sender 200, 404 or 504, as listeners there are
    requests: [
      listen('listen', 0),
      listen('listen with the secret of another address', 401, { authorization: `Bearer ${listenOf('attic').toString('hex')}` }),
      listen('listen without a secret', 401, { authorization: undefined }),
      listen('listen with a short secret', 401, { authorization: `Bearer ${secret.slice(2)}` }),
      listen('listen with a secret in capitals', 401, { authorization: `Bearer ${secret.toUpperCase()}` }),
      listen('listen without a WebSocket', 426, { upgrade: undefined }),
      listen('address in capitals', 400, {}, `/v1/${topic.toUpperCase()}`),
      listen('short address', 400, {}, `/v1/${topic.slice(1)}`),
      listen('from a web page', 403, { origin: 'https://example.com' }),
      listen('other path', 404, {}, `/v2/${topic}`),
      listen('path below', 404, {}, `/v1/${topic}/x`),
      post('send', 0),
      post('send 196608 bytes', 0, { length: 196608 }),
      post('send 196609 bytes', 413, { length: 196609 }),
      post('send from a web page', 403, { headers: { origin: 'null' } }),
      post('other method', 405, { method: 'PUT' }),
    ],
    frame: { tag: id('frame'), body: '0102', frame: `${id('frame')}0102` },
  };
}

function invites() {
  const topic = account.topicOf(fixed('listen invite'));
  const code = account.inviteCode({ topic, key: fixed('key invite', 16) });
  const bytes = Buffer.from(code, 'base64url');
  const { request, answer } = account.inviteKeys(bytes);
  const other = account.inviteKeys(Buffer.from(account.inviteCode({ topic, key: fixed('key other', 16) }), 'base64url'));
  const seal4 = (key, message, name) => account.sealShared({ kind: 4, key, nonce: nonce(`invite ${name}`), text: message }).toString('hex');
  const link = (name, input, expect) => ({ name, input, ...expect });
  const good = { code };
  const bad = { error: 'bad_code' };

  // Of the friend `name`: what it sends, and what the host answers first
  const secret = (name) => fixed(`invite open ${name}`);
  const ask = (name, extra) => JSON.stringify({ type: 'ask', id: id(`invite ${name}`), commit: account.inviteCommit(secret(name)), name, certificate: CERTIFICATES[name], ...extra });
  const open = (name, extra) => JSON.stringify({ type: 'open', id: id(`invite ${name}`), nonce: secret(name).toString('hex'), ...extra });
  const salt = (name) => fixed(`invite salt ${name}`);
  const hostOf = (name, certificate = CERTIFICATES.desk) => account.inviteHost(salt(name), Buffer.from(certificate, 'base64'));
  const waiting = (name, extra) => JSON.stringify({ reply_to: id(`invite ${name}`), code: 'waiting', nonce: fixed(`invite waiting ${name}`).toString('hex'), host: hostOf(name), ...extra });
  const number = (name, text = ask(name)) => account.inviteCheck(Buffer.from(text), Buffer.from(waiting(name)), secret(name));
  const names = Object.keys(CERTIFICATES);

  // Host. at: seconds since it made the link. A step is a message, a number typed for a request (null: rejected), or the cancelling
  const refused = { expect: 'refused' };
  const wait = { expect: 'waiting' };
  const got = (name, at, message, expect, key = request) => ({ name, at, envelope: seal4(key, message, name), ...expect });
  const typed = (name, at, who, value, expect) => ({ name, at, id: id(`invite ${who}`), number: value, expect });
  const cancel = (at) => ({ name: 'cancel', at, cancel: true });
  const run = (name, steps, answers = names) => ({ name, code, waiting: Object.fromEntries(answers.map((who) => [id(`invite ${who}`), waiting(who)])), steps });
  const asks = (who, at = 0) => got(`${who} asks`, at, ask(who), wait);
  const opens = (who, at = 1) => got(`${who} opens`, at, open(who), { ...wait, check: number(who) });
  const wrongAsk = (name, extra) => run(name, [got('ask', 0, ask('tablet', extra), refused), asks('tablet')]);
  // Another device that gets the number of the tablet
  let twin = 0;
  const twinSecret = () => fixed(`invite twin ${twin}`);
  const twinAsk = () => ask('phone', { commit: account.inviteCommit(twinSecret()) });
  while (account.inviteCheck(Buffer.from(twinAsk()), Buffer.from(waiting('phone')), twinSecret()) !== number('tablet')) twin++;
  const wrongNumber = String((Number(number('tablet')) + 1) % 1e4).padStart(4, '0');
  const DER = Buffer.from(CERTIFICATES.tablet, 'base64');

  // Friend
  const reply = (codeName, extra) => JSON.stringify({ reply_to: id('invite tablet'), code: codeName, ...extra });
  const approval = { name: 'desk', salt: salt('tablet').toString('hex'), certificate: CERTIFICATES.desk, network: '1;v4=mapped;v6=none', addresses: [{ ip: '203.0.113.7', port: 47989 }, { ip: '2001:db8::7', port: 47989 }, { ip: '127.0.0.1', port: 47989 }] };
  const usable = { name: 'desk', certificate: CERTIFICATES.desk, addresses: approval.addresses.slice(0, 2) };
  const hears = (name, message, expect, key = answer) => ({ name, envelope: seal4(key, message, `answer ${name}`), ...expect });
  const side = (name, steps) => ({ name, code, ask: ask('tablet'), nonce: secret('tablet').toString('hex'), steps });
  const first = hears('waiting', waiting('tablet'), { ...wait, check: number('tablet') });
  const ended = { expect: 'ended' };
  // The certificate fits what waiting promised, but isn't valid
  const invalid = (name, certificate) => {
    const text = waiting('tablet', { host: hostOf('tablet', certificate) });
    return side(name, [hears('waiting', text, { ...wait, check: account.inviteCheck(Buffer.from(ask('tablet')), Buffer.from(text), secret('tablet')) }), hears('approved', reply('approved', { ...approval, certificate }), ended)]);
  };
  const approved = (name, extra, expect = ended) => side(name, [first, hears('approved', reply('approved', { ...approval, ...extra }), expect)]);

  const full = JSON.stringify({ filler: '' });
  const filled = JSON.stringify({ filler: 'x'.repeat(account.MAX.inviteEnvelope - 29 - full.length) });
  const text = ask('tablet');
  const unreadable = { error: 'unreadable' };
  const sealed = Buffer.from(seal4(request, text, 'open'), 'hex');
  return {
    keys: { secret: fixed('listen invite').toString('hex'), topic, key: fixed('key invite', 16).toString('hex'), code, request: request.toString('hex'), answer: answer.toString('hex') },
    links: [
      link('the code alone', code, good),
      link('with spaces around', ` ${code}\r\n`, good),
      link('of the page', `https://example.com/remote/invite/#${code}`, good),
      link('of the button', `remote-ultra:invite/${code}`, good),
      link('newer version', Buffer.concat([Buffer.of(2), bytes.subarray(1)]).toString('base64url'), { error: 'unknown_version' }),
      link('version 0', Buffer.concat([Buffer.of(0), bytes.subarray(1)]).toString('base64url'), { error: 'unknown_version' }),
      link('empty', '', bad),
      link('43 characters', code.slice(1), bad),
      link('45 characters', `${code}A`, bad),
      link('with padding', `${code}=`, bad),
      link('standard base64', `${code.slice(0, 43)}+`, bad),
      link('space inside', `${code.slice(0, 20)} ${code.slice(20)}`, bad),
      link('without encryption', `http://example.com/invite/#${code}`, bad),
      link('another page', `https://example.com/#${code}`, bad),
      link('code in the query', `https://example.com/invite/?${code}`, bad),
      link('something after the code', `https://example.com/invite/#${code}&x=1`, bad),
      link('another action of the button', `remote-ultra:quit/${code}`, bad),
      link('button with an option', `remote-ultra:invite/${code} --fullscreen`, bad),
      link('button with slashes', `remote-ultra://invite/${code}`, bad),
      link('two lines', `${code}\n${code}`, bad),
    ],
    seal: [{ key: request.toString('hex'), nonce: nonce('invite open').toString('hex'), text, envelope: sealed.toString('hex') }],
    open: [
      { name: 'good', envelope: sealed.toString('hex'), text },
      { name: '8192 bytes', envelope: seal4(request, filled, 'full'), text: filled },
      { name: '8193 bytes', envelope: seal4(request, filled, 'full'), zeros: 1, error: 'too_large' },
      { name: 'key of another link', envelope: seal4(other.request, text, 'other'), ...unreadable },
      { name: 'key of the other direction', envelope: seal4(answer, text, 'direction'), ...unreadable },
      { name: 'sealed as a join', envelope: account.sealShared({ kind: 2, key: request, nonce: nonce('invite join'), text }).toString('hex'), ...unreadable },
      { name: 'sealed as a join, first byte changed', envelope: Buffer.concat([Buffer.of(4), account.sealShared({ kind: 2, key: request, nonce: nonce('invite join'), text }).subarray(1)]).toString('hex'), ...unreadable },
      { name: 'next first byte', envelope: Buffer.concat([Buffer.of(5), sealed.subarray(1)]).toString('hex'), ...unreadable },
      { name: 'changed byte', envelope: flip(sealed, 40).toString('hex'), ...unreadable },
      { name: 'changed tag', envelope: flip(sealed, -1).toString('hex'), ...unreadable },
      { name: 'one byte short', envelope: sealed.subarray(0, -1).toString('hex'), ...unreadable },
      { name: '28 bytes', envelope: sealed.subarray(0, 28).toString('hex'), ...unreadable },
      { name: 'empty', envelope: '', ...unreadable },
    ].map((row) => ({ ...row, key: request.toString('hex') })),
    commit: { nonce: secret('tablet').toString('hex'), commit: account.inviteCommit(secret('tablet')) },
    certificate: { salt: salt('tablet').toString('hex'), certificate: CERTIFICATES.desk, host: hostOf('tablet') },
    check: names.map((name) => ({ name, ask: ask(name), waiting: waiting(name), nonce: secret(name).toString('hex'), check: number(name) })),
    host: [
      run('approved', [asks('tablet'), got('ask again', 5, ask('tablet'), wait), opens('tablet', 6), got('open again', 11, open('tablet'), { ...wait, check: number('tablet') }),
        typed('right number', 20, 'tablet', number('tablet'), 'approved'), got('open', 21, open('tablet'), { expect: 'approved' }), typed('typed again', 22, 'tablet', number('tablet'), 'ended'),
        got('119 s later', 139, open('tablet'), { expect: 'approved' }), got('120 s later', 140, open('tablet'), refused)]),
      run('messages repeated after the approval', [asks('tablet'), opens('tablet'), typed('right number', 2, 'tablet', number('tablet'), 'approved'), got('ask', 3, ask('tablet'), refused), got('ask, much later', 9000, ask('tablet'), refused)]),
      run('wrong number', [asks('tablet'), opens('tablet'), typed('wrong number', 2, 'tablet', wrongNumber, 'refused'), typed('the right one is too late', 3, 'tablet', number('tablet'), 'ended'),
        got('open', 4, open('tablet'), refused), got('ask', 5, ask('tablet'), refused)]),
      run('rejected', [asks('tablet'), opens('tablet'), typed('reject', 2, 'tablet', null, 'refused'), got('open', 3, open('tablet'), refused)]),
      run('number typed before the friend can see it', [asks('tablet'), typed('early', 1, 'tablet', number('tablet'), 'ended'), opens('tablet', 2)]),
      run('number typed for another request', [asks('tablet'), opens('tablet'), asks('phone', 2), opens('phone', 3), typed('number of the tablet', 4, 'phone', number('tablet'), 'refused'),
        got('the tablet still waits', 5, open('tablet'), { ...wait, check: number('tablet') }), typed('right number', 6, 'tablet', number('tablet'), 'approved'), got('the phone', 7, open('phone'), refused)]),
      run('the same id with another certificate changes nothing', [asks('tablet'), got('changed', 1, ask('tablet', { certificate: CERTIFICATES.phone }), refused), opens('tablet', 2), got('changed after opening', 3, ask('tablet', { certificate: CERTIFICATES.phone }), refused),
        typed('right number', 4, 'tablet', number('tablet'), 'approved'), got('open', 5, open('tablet'), { expect: 'approved' })]),
      run('the same id with another promise changes nothing', [asks('tablet'), got('changed', 1, ask('tablet', { commit: account.inviteCommit(secret('phone')) }), refused), got('opened with that', 2, open('tablet', { nonce: secret('phone').toString('hex') }), refused), opens('tablet', 3)]),
      run('opened with another number than promised changes nothing', [asks('tablet'), got('open', 1, open('tablet', { nonce: secret('phone').toString('hex') }), refused), opens('tablet', 2)]),
      run('opened without asking', [got('open', 0, open('tablet'), refused), asks('tablet', 1)]),
      run('a number that this link already gave', [asks('tablet'), opens('tablet'), typed('reject', 2, 'tablet', null, 'refused'), got('phone asks', 400, twinAsk(), wait),
        got('phone opens', 401, open('phone', { nonce: twinSecret().toString('hex') }), refused), typed('typed', 402, 'phone', number('tablet'), 'ended'), got('phone opens again', 403, open('phone', { nonce: twinSecret().toString('hex') }), refused)]),
      run('a fifth request, opened or not', [...names.slice(0, 4).map((who, i) => asks(who, i)), opens(names[0], 4), got('fifth', 5, ask('tablet'), { expect: 'busy' }), got('those that wait go on', 6, ask(names[1]), wait),
        got('still full', 299, ask('tablet'), { expect: 'busy' }), asks('tablet', 300), got('the first one is over', 301, open(names[0]), refused)]),
      run('a decision makes room', [...names.slice(0, 4).map((who, i) => asks(who, i)), opens(names[0], 4), typed('reject', 5, names[0], null, 'refused'), asks('tablet', 6)]),
      run('five minutes', [asks('tablet', 100), opens('tablet', 101), got('299 s later', 399, open('tablet'), { ...wait, check: number('tablet') }), typed('too late', 400, 'tablet', number('tablet'), 'ended'), got('300 s later', 400, open('tablet'), refused), got('asked again with the same id', 401, ask('tablet'), refused)]),
      run('approved in the last second', [asks('tablet'), opens('tablet'), typed('right number', 299, 'tablet', number('tablet'), 'approved'), got('open', 304, open('tablet'), { expect: 'approved' })]),
      run('24 hours', [asks('tablet', 86398), opens('tablet', 86399), asks('phone', 86399), typed('too late', 86400, 'tablet', number('tablet'), 'ended'), got('open', 86400, open('tablet'), refused), got('another', 86400, ask('desk'), refused)]),
      run('approved just before the 24 hours', [asks('tablet', 86390), opens('tablet', 86391), typed('right number', 86399, 'tablet', number('tablet'), 'approved'), got('open', 86401, open('tablet'), { expect: 'approved' })]),
      run('cancelled', [asks('tablet'), opens('tablet'), asks('phone', 2), opens('phone', 3), typed('right number', 4, 'tablet', number('tablet'), 'approved'), cancel(5), got('the approved one', 6, open('tablet'), { expect: 'approved' }),
        got('the other', 7, open('phone'), refused), typed('its number', 8, 'phone', number('phone'), 'ended'), got('a new one', 9, ask('desk'), refused)]),
      run('unknown field', [got('ask', 0, ask('tablet', { newer: { a: 1 } }), wait), got('open', 1, open('tablet', { newer: [] }), { ...wait, check: number('tablet', ask('tablet', { newer: { a: 1 } })) })]),
      run('unknown type', [got('type', 0, ask('tablet', { type: 'hello' }), refused), asks('tablet')]),
      wrongAsk('promise that is none', { commit: undefined }),
      wrongAsk('without a name', { name: undefined }),
      wrongAsk('empty name', { name: '' }),
      wrongAsk('name of 65 bytes', { name: 'x'.repeat(65) }),
      wrongAsk('name with a line break', { name: 'a\nb' }),
      wrongAsk('without a certificate', { certificate: undefined }),
      wrongAsk('certificate that is none', { certificate: 'AAAA' }),
      wrongAsk('certificate with a longer length field than needed', { certificate: LONG_LENGTH }),
      wrongAsk('certificate followed by other bytes', { certificate: Buffer.concat([DER, Buffer.alloc(3)]).toString('base64') }),
      run('what gets no answer', [got('not JSON', 0, 'hello', { error: 'malformed' }), got('no id', 0, ask('tablet', { id: undefined }), { error: 'malformed' }), got('id in capitals', 0, ask('tablet', { id: id('invite tablet').toUpperCase() }), { error: 'malformed' }),
        got('key of another link', 0, ask('tablet'), unreadable, other.request), got('an answer sent back', 0, waiting('tablet'), unreadable, answer), asks('tablet')]),
    ],
    friend: [
      side('approved', [first, first, hears('approved', reply('approved', approval), { expect: 'approved', host: usable }), hears('approved again', reply('approved', approval), ended)]),
      approved('approved without addresses', { addresses: undefined }, { expect: 'approved', host: { ...usable, addresses: [] } }),
      approved('approved with an unknown field', { newer: 1 }, { expect: 'approved', host: usable }),
      approved('approved with another certificate than promised', { certificate: CERTIFICATES.attic }),
      approved('approved with another salt', { salt: salt('phone').toString('hex') }),
      approved('approved without a salt', { salt: undefined }),
      approved('approved without a certificate', { certificate: undefined }),
      invalid('approved with a certificate that is none', 'AAAA'),
      invalid('approved with a certificate with a longer length field than needed', LONG_LENGTH),
      invalid('approved with a certificate followed by other bytes', Buffer.concat([DER, Buffer.alloc(3)]).toString('base64')),
      approved('approved without a name', { name: undefined }),
      side('approved without waiting', [hears('approved', reply('approved', approval), ended), { ...first, expect: 'ended', check: undefined }]),
      side('refused', [first, hears('refused', reply('refused'), refused), { ...first, expect: 'ended', check: undefined }]),
      side('refused at once', [hears('refused', reply('refused'), refused)]),
      side('busy', [hears('busy', reply('busy'), { expect: 'busy' })]),
      side('another waiting, made to give a number of its choice', [first, hears('second', waiting('tablet', { nonce: fixed('chosen').toString('hex') }), ended), { ...first, expect: 'ended', check: undefined }]),
      side('another waiting, of another certificate', [first, hears('second', waiting('tablet', { host: hostOf('tablet', CERTIFICATES.attic) }), ended), { ...first, expect: 'ended', check: undefined }]),
      side('waiting without a number', [hears('waiting', waiting('tablet', { nonce: undefined }), ended)]),
      side('waiting without the promise of a certificate', [hears('waiting', waiting('tablet', { host: undefined }), ended), { ...first, expect: 'ended', check: undefined }]),
      side('waiting with a short promise', [hears('waiting', waiting('tablet', { host: hostOf('tablet').slice(2) }), ended)]),
      side('unknown code', [first, hears('code', reply('later'), ended)]),
      side('what is ignored', [hears('answer to another request', waiting('phone'), { error: 'wrong_answer' }), hears('not JSON', 'hello', { error: 'malformed' }), hears('key of another link', waiting('tablet'), unreadable, other.answer),
        hears('its own request sent back', ask('tablet'), unreadable, request), first]),
    ],
  };
}

function tunnels() {
  const [client, host] = ['client', 'host'].map((side) => fixed(`tunnel ${side}`));
  const [clientPublic, hostPublic] = [client, host].map((key) => account.publicOf('x25519', key));
  const devices = { clientDevice: Buffer.from(keyOf('laptop'), 'hex'), hostDevice: Buffer.from(keyOf('desk'), 'hex') };
  const keys = account.tunnelKeys({ mine: client, theirs: hostPublic, client: clientPublic, host: hostPublic, ...devices });
  const sealed = (from, to, message) => ({
    private: secretOf(to).toString('hex'), sender: keyOf(from), text: JSON.stringify(message), envelope: seal(from, to, message, `tunnel ${from}`),
  });
  const packet = (name, lane, flow, counter, payload) => ({
    name, lane, flow, counter, payload: Buffer.from(payload).toString('hex'), packet: account.sealTunnel({ key: keys.client, lane, flow, counter, payload: Buffer.from(payload) }).toString('hex'),
  });
  const packets = [
    packet('a probe', 0x15, 0, 1, [1]), packet('video', 0x11, 0, 2, 'PING'), packet('control from the last flow', 0x12, 15, 4, 'control'),
    packet('an empty datagram', 0x13, 1, 3, ''), packet('streams, far ahead', 0x14, 0, 2 ** 40, 'streams'),
  ];
  const good = account.sealTunnel({ key: keys.client, lane: 0x11, flow: 0, counter: 2 ** 40 - 1, payload: Buffer.from('PING') });
  const wrong = (name, bytes, error = 'unreadable') => ({ name, packet: bytes.toString('hex'), error });
  const counted = (counter) => account.sealTunnel({ key: keys.client, lane: 0x11, flow: 0, counter, payload: Buffer.from('PING') });
  const address = (ip, usable, extra) => ({ ip, port: 51234, usable, ...extra });
  return {
    keys: {
      client: client.toString('hex'), client_public: clientPublic.toString('hex'), host: host.toString('hex'), host_public: hostPublic.toString('hex'),
      client_device: keyOf('laptop'), host_device: keyOf('desk'), secret: keys.secret.toString('hex'), from_client: keys.client.toString('hex'), from_host: keys.host.toString('hex'),
    },
    ring: sealed('laptop', 'desk', request('ring', 'tunnel', { list_version: 5, tunnel: {
      key: clientPublic.toString('hex'), candidates: [{ ip: '203.0.113.7', port: 51234 }, { ip: '2001:db8:1::7', port: 51235 }],
      ports: { http: 50001, https: 50002, rtsp: 50003, video: 50004, control: 50005, audio: 50006 },
    } })),
    answer: sealed('desk', 'laptop', { reply_to: id('tunnel'), code: 'ring_ok', list_version: 5, network: '1;v4=none;v6=none', addresses: [], tunnel: {
      key: hostPublic.toString('hex'), candidates: [{ ip: '198.51.100.9', port: 40000 }],
    } }),
    packets, // from the client, opened in this order by one reader
    bad: [ // the same reader, after them
      wrong('the last one again', Buffer.from(packets[4].packet, 'hex'), 'replay'), wrong('too far behind', counted(2 ** 40 - 2048), 'replay'), wrong('counter 0', counted(0), 'replay'),
      wrong('another lane', flip(good, 0)), wrong('another flow', flip(good, 1)), wrong('another counter', flip(good, 9)), wrong('changed payload', flip(good, 10)), wrong('changed tag', flip(good, -1)),
      wrong('without its last byte', good.subarray(0, -1)), wrong('25 bytes', good.subarray(0, 25)),
      wrong('key of the other direction', account.sealTunnel({ key: keys.host, lane: 0x11, flow: 0, counter: 2 ** 40 - 1, payload: Buffer.from('PING') })),
    ],
    addresses: [
      ...['203.0.113.7', '1.1.1.1', '100.63.255.255', '100.128.0.1', '172.15.0.1', '172.32.0.1', '223.255.255.254', '2001:db8:1::7', '3fff::1'].map((ip) => address(ip, true)),
      ...['0.0.0.1', '10.0.0.1', '100.64.0.1', '100.127.255.255', '127.0.0.1', '169.254.1.1', '172.16.0.1', '172.31.255.255', '192.168.1.1', '224.0.0.1', '255.255.255.255',
        '::', '::1', '::ffff:1.1.1.1', '1fff::1', '4000::1', 'fc00::1', 'fe80::1', 'fe80::1%1', '2001:db8::1%1', 'ff02::1', 'example.org', '1.1.1', ''].map((ip) => address(ip, false)),
      address('1.1.1.1', true, { port: 1024 }), address('1.1.1.1', false, { port: 1023 }), address('1.1.1.1', false, { port: 0 }),
    ],
  };
}

export const vectors = { codes: codes(), mailbox: mailbox(), envelope: envelopes(), list: lists(), host: hosts(), join: joins(), recovery: recoveries(), invite: invites(), tunnel: tunnels() };
export const vectorFile = (name) => new URL(`account-vectors/${name}.json`, import.meta.url);

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  for (const [name, value] of Object.entries(vectors)) writeFileSync(vectorFile(name), `${JSON.stringify(value, null, 1)}\n`);
}
