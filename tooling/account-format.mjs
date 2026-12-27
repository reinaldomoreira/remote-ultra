// Reference of docs/account-format.md, for the tests and the shared vectors only: the programs have their own code.
// Nothing here reads a clock or makes a random number; the caller gives both.
import crypto from 'node:crypto';
import { readFileSync } from 'node:fs';
import { BlockList, isIP } from 'node:net';

// English and Portuguese: no word is in both
export const WORDS = ['account-words.txt', 'account-words-pt.txt'].flatMap((file) => readFileSync(new URL(`../packaging/${file}`, import.meta.url), 'utf8').trim().split(/\r?\n/));
export const MAX = {
  envelope: 196608, list: 131072, certificate: 2048, name: 64, devices: 32, removed: 64, links: 32, addresses: 16,
  version: 2 ** 31 - 1, versionStep: 2 ** 20, clockSeconds: 600, joinSeconds: 600, approvedSeconds: 120, seenPerSender: 64,
  inviteEnvelope: 8192, inviteSeconds: 86400, waitSeconds: 300, waiting: 4,
};

// A refusal: its message is the code that the vectors and the wire use
const refuse = (code) => {
  throw new Error(code);
};
const NONE = Buffer.alloc(0);
const label = (name) => Buffer.from(`remote-ultra-${name}-v1\0`);
const sha256 = (...parts) => crypto.createHash('sha256').update(Buffer.concat(parts)).digest();
const hex = (text) => Buffer.from(text, 'hex');
export const derive = (secret, name, context = NONE) =>
  Buffer.from(crypto.hkdfSync('sha256', secret, NONE, Buffer.concat([label(name), context]), 32));

// Raw 32-byte keys, wrapped for node:crypto
const PREFIX = { ed25519: '70', x25519: '6e' };
const privateKey = (type, raw) => crypto.createPrivateKey({ key: Buffer.concat([hex(`302e020100300506032b65${PREFIX[type]}04220420`), raw]), format: 'der', type: 'pkcs8' });
const publicKey = (type, raw) => crypto.createPublicKey({ key: Buffer.concat([hex(`302a300506032b65${PREFIX[type]}032100`), raw]), format: 'der', type: 'spki' });
export const publicOf = (type, raw) => crypto.createPublicKey(privateKey(type, raw)).export({ format: 'der', type: 'spki' }).subarray(-32);
const sharedSecret = (mine, theirs) => crypto.diffieHellman({ privateKey: privateKey('x25519', mine), publicKey: publicKey('x25519', theirs) });
// A key of low order would give everybody the same secret
function agree(mine, theirs) {
  try {
    return sharedSecret(mine, theirs);
  } catch {
    return refuse('unreadable');
  }
}
const sign = (key, name, ...parts) => crypto.sign(null, Buffer.concat([label(name), ...parts]), privateKey('ed25519', key));
const verify = (key, signature, name, ...parts) => crypto.verify(null, Buffer.concat([label(name), ...parts]), publicKey('ed25519', key), signature);

function encrypt(key, nonce, aad, text) {
  const cipher = crypto.createCipheriv('aes-256-gcm', key, nonce).setAAD(aad);
  return Buffer.concat([cipher.update(text), cipher.final(), cipher.getAuthTag()]);
}
function decrypt(key, nonce, aad, sealed) {
  try {
    const cipher = crypto.createDecipheriv('aes-256-gcm', key, nonce, { authTagLength: 16 }).setAAD(aad).setAuthTag(sealed.subarray(-16));
    return Buffer.concat([cipher.update(sealed.subarray(0, -16)), cipher.final()]);
  } catch {
    return refuse('unreadable');
  }
}

// Words and codes
export function normalizeWords(input) {
  const words = input.toLowerCase().split(/[\s,-]+/).filter(Boolean);
  if (words.length !== 5 || !words.every((word) => WORDS.includes(word))) refuse('bad_words');
  return words.join(' ');
}
export const accountKey = (words, seed) =>
  crypto.scryptSync(normalizeWords(words), Buffer.concat([label('account'), seed]), 32, { N: 2 ** 17, r: 8, p: 1, maxmem: 2 ** 28 });

const ALPHABET = '0123456789ABCDEFGHJKMNPQRSTVWXYZ';
export function normalizeCode(input, length) {
  const code = input.replace(/[\s-]/g, '').toUpperCase().replaceAll('O', '0').replace(/[IL]/g, '1');
  if (code.length !== length || [...code].some((letter) => !ALPHABET.includes(letter))) refuse('bad_code');
  return code;
}
const check = (seed) => sha256(label('recovery-code'), seed).readUInt16BE() >> 4;
export function recoveryCode(seed) {
  let bits = (BigInt(`0x${seed.toString('hex')}`) << 12n) | BigInt(check(seed));
  let code = '';
  for (let i = 0; i < 28; i++, bits >>= 5n) code = ALPHABET[Number(bits & 31n)] + code;
  return code.match(/.{4}/g).join('-');
}
export function readRecoveryCode(input) {
  const bits = [...normalizeCode(input, 28)].reduce((sum, letter) => (sum << 5n) | BigInt(ALPHABET.indexOf(letter)), 0n);
  const seed = hex((bits >> 12n).toString(16).padStart(32, '0'));
  return Number(bits & 4095n) === check(seed) ? seed : refuse('bad_code');
}

// Mailbox addresses, and the keys behind a join code and a recovery key
export const topicOf = (secret) => sha256(label('topic'), secret).subarray(0, 16).toString('hex');
export function joinKeys(input) {
  const code = Buffer.from(normalizeCode(input, 20));
  return { listen: derive(code, 'join-listen'), request: derive(code, 'join-request'), answer: derive(code, 'join-answer') };
}
export const recoveryKey = (seed) => derive(seed, 'recovery');
export const recoveryCheck = (key) => sha256(label('recovery-check'), key).toString('hex');
export const recoveryKeys = (key) => ({ listen: derive(key, 'recovery-listen'), request: derive(key, 'recovery-request') });

// Envelopes
const pairKey = (secret, sender, receiver) => derive(secret, 'envelope', Buffer.concat([sender, receiver]));
// Both ends share the key of an envelope: `mine`, the private key of either one, writes and reads what both of them send
export function sealBetween({ mine, sender, receiver, nonce, text }) {
  const head = Buffer.concat([Buffer.of(1), sender]);
  const other = publicOf('x25519', mine).equals(sender) ? receiver : sender;
  return Buffer.concat([head, nonce, encrypt(pairKey(sharedSecret(mine, other), sender, receiver), nonce, Buffer.concat([head, receiver]), Buffer.from(text))]);
}
export const sealDevice = ({ from, to, nonce, text }) => sealBetween({ mine: from, sender: publicOf('x25519', from), receiver: to, nonce, text });
export function openBetween({ mine, receiver }, envelope) {
  if (envelope.length > MAX.envelope) refuse('too_large');
  if (envelope[0] !== 1 || envelope.length < 61) refuse('unreadable');
  const sender = envelope.subarray(1, 33);
  const other = publicOf('x25519', mine).equals(sender) ? receiver : sender;
  const text = decrypt(pairKey(agree(mine, other), sender, receiver), envelope.subarray(33, 45), Buffer.concat([envelope.subarray(0, 33), receiver]), envelope.subarray(45));
  return { sender: sender.toString('hex'), text };
}
export const openDevice = (mine, envelope) => openBetween({ mine, receiver: publicOf('x25519', mine) }, envelope);
// kind: 2 for a join, 3 for a recovery, 4 for an invitation
export const sealShared = ({ kind, key, nonce, text }) => Buffer.concat([Buffer.of(kind), nonce, encrypt(key, nonce, Buffer.of(kind), Buffer.from(text))]);
export function openShared({ kind, key }, envelope) {
  if (envelope.length > MAX.envelope) refuse('too_large');
  if (envelope[0] !== kind || envelope.length < 29) refuse('unreadable');
  return decrypt(key, envelope.subarray(1, 13), Buffer.of(kind), envelope.subarray(13));
}

// A secret in the list, sealed for one device: the seed for a client ('seed'), the recovery key for a host ('host-recovery').
// The key is used once, so the nonce is constant.
export function sealSecret(name, { secret, to, ephemeral }) {
  const sender = publicOf('x25519', ephemeral);
  return Buffer.concat([sender, encrypt(derive(sharedSecret(ephemeral, to), name, Buffer.concat([sender, to])), Buffer.alloc(12), NONE, secret)]);
}
export function openSecret(name, mine, sealed) {
  const sender = sealed.subarray(0, 32);
  const key = derive(agree(mine, sender), name, Buffer.concat([sender, publicOf('x25519', mine)]));
  return decrypt(key, Buffer.alloc(12), NONE, sealed.subarray(32));
}

// Fields
const isObject = (value) => typeof value === 'object' && value !== null && !Array.isArray(value);
const isHex = (value, bytes) => typeof value === 'string' && value.length === bytes * 2 && /^[0-9a-f]*$/.test(value);
const isCount = (value, max) => Number.isInteger(value) && value >= 1 && value <= max;
const isArray = (value, max) => Array.isArray(value) && value.length <= max;
const isBase64 = (value, max) => typeof value === 'string' && value !== '' && Buffer.from(value, 'base64').toString('base64') === value && Buffer.from(value, 'base64').length <= max;
const INVISIBLE = /[\u0000-\u001f\u007f-\u009f\u200b-\u200f\u2028-\u202e\u2060-\u206f\ufeff]/;
const isName = (value) => typeof value === 'string' && value !== '' && !INVISIBLE.test(value) && Buffer.byteLength(value) <= MAX.name;
const unique = (values) => new Set(values).size === values.length;
const fingerprint = (certificate) => sha256(Buffer.from(certificate, 'base64')).toString('hex');

// Half a surrogate pair or a number that overflows, in any field: other JSON libraries refuse the whole text
const isPlain = (value) => (typeof value === 'string' ? value.isWellFormed() : typeof value !== 'number' || Number.isFinite(value));
export function parse(bytes) {
  try {
    const value = JSON.parse(new TextDecoder('utf-8', { fatal: true, ignoreBOM: true }).decode(bytes), (key, item) => (isPlain(key) && isPlain(item) ? item : refuse('malformed')));
    if (isObject(value)) return value;
  } catch {}
  return refuse('malformed');
}

// One list per family: node:net also compares an IPv4 address with the rule for ::ffff:0:0
const UNUSABLE = { 4: new BlockList(), 6: new BlockList() };
for (const [address, prefix] of [['0.0.0.0', 8], ['127.0.0.0', 8], ['169.254.0.0', 16], ['224.0.0.0', 3]]) UNUSABLE[4].addSubnet(address, prefix, 'ipv4');
for (const [address, prefix] of [['::', 96], ['::ffff:0:0', 96], ['fe80::', 10], ['ff00::', 8]]) UNUSABLE[6].addSubnet(address, prefix, 'ipv6');
// The addresses of an answer that a client may try
export const usableAddresses = (list) => (Array.isArray(list) ? list : [])
  .filter((entry) => isObject(entry) && typeof entry.ip === 'string' && !entry.ip.includes('%') && isIP(entry.ip) && isCount(entry.port, 65535) && !UNUSABLE[isIP(entry.ip)].check(entry.ip, `ipv${isIP(entry.ip)}`))
  .slice(0, MAX.addresses);

// The list
function isDevice(device) {
  if (!isObject(device) || typeof device.kind !== 'string' || !isHex(device.key, 32)) return false;
  if (device.kind !== 'client' && device.kind !== 'host') return true; // of a newer version: kept, without any right
  return isName(device.name) && isBase64(device.certificate, MAX.certificate) && (device.kind === 'host' ? isHex(device.topic, 16) && isHex(device.recovery, 80) : isHex(device.seed, 64));
}
export function readList(bytes) {
  if (bytes.length > MAX.list) refuse('too_large');
  const list = parse(bytes);
  if (Number.isInteger(list.format) && list.format > 1) refuse('newer_format');
  const valid = list.format === 1 && isCount(list.version, MAX.version) && isHex(list.key, 32) && isHex(list.recovery_check, 32)
    && isArray(list.devices, MAX.devices) && list.devices.every(isDevice)
    && isArray(list.removed, MAX.removed) && list.removed.every((entry) => isObject(entry) && isHex(entry.key, 32) && isHex(entry.certificate, 32))
    && isArray(list.links, MAX.links) && list.links.every((link) => isObject(link) && isHex(link.from, 32) && isHex(link.to, 32) && isHex(link.signature, 64))
    && ['key', 'certificate', 'topic'].every((field) => unique(list.devices.map((device) => device[field]).filter((value) => value !== undefined)));
  if (!valid) refuse('malformed');
  const removed = new Set(list.removed.map((entry) => entry.key));
  list.devices = list.devices.filter((device) => !removed.has(device.key)); // removal wins
  return list;
}
export const signBytes = (key, bytes) => sign(key, 'list', bytes);
export function signList(content, key) {
  const list = Buffer.from(JSON.stringify({ format: 1, ...content, key: publicOf('ed25519', key).toString('hex') }));
  return { list, signature: signBytes(key, list) };
}
export function signLink(from, to) {
  const keys = [publicOf('ed25519', from), to];
  return { from: keys[0].toString('hex'), to: to.toString('hex'), signature: sign(from, 'link', ...keys).toString('hex') };
}
// Whether signed replacements lead from the key we trust to the one that signed the list
function leadsTo(links, from, to) {
  const reached = new Set([from]);
  for (const key of reached) {
    for (const link of links) {
      if (link.from === key && !reached.has(link.to) && verify(hex(link.from), hex(link.signature), 'link', hex(link.from), hex(link.to))) reached.add(link.to);
    }
  }
  return reached.has(to);
}
// What a member does with a list. mine: {key: the account key it trusts, list: the bytes it has, or null right after joining}
export function judgeList(mine, bytes, signature) {
  const list = readList(bytes);
  if (signature.length !== 64 || !verify(hex(list.key), signature, 'list', bytes)) return 'bad_signature';
  if (!leadsTo(list.links, mine.key, list.key)) return 'unknown_key';
  if (!mine.list) return 'accepted';
  const version = readList(mine.list).version;
  if (list.version !== version) return list.version > version ? 'accepted' : 'older';
  return bytes.equals(mine.list) ? 'same' : 'conflict';
}
const clients = (list) => list.devices.filter((device) => device.kind === 'client');
// What a host changes in its paired devices when it accepts a list. before: null right after joining
export function hostChanges(before, after) {
  const known = new Set((before?.devices ?? []).map((device) => device.key));
  const old = new Set((before?.removed ?? []).map((entry) => entry.key));
  const now = new Set(clients(after).map((device) => fingerprint(device.certificate)));
  const gone = [...(before ? clients(before) : []).map((device) => fingerprint(device.certificate)), ...after.removed.filter((entry) => !old.has(entry.key)).map((entry) => entry.certificate)];
  return {
    pair: clients(after).filter((device) => !known.has(device.key)).map((device) => fingerprint(device.certificate)),
    unpair: [...new Set(gone)].filter((certificate) => !now.has(certificate)),
  };
}
// Whether an editor may merge a list it got as an answer: signed with the key it trusts, or with the one that the words and
// the seed in the list give. Anybody can sign with a key of their own. words: those of that list, if they were changed since
export function mayMerge({ key, privateKey: mine, words }, bytes, signature) {
  const list = readList(bytes);
  if (!verify(hex(list.key), signature, 'list', bytes)) return false;
  if (list.key === key) return true;
  const entry = clients(list).find((device) => device.key === publicOf('x25519', mine).toString('hex'));
  if (!entry) return false;
  try {
    return publicOf('ed25519', accountKey(words, openSecret('seed', mine, hex(entry.seed)))).toString('hex') === list.key;
  } catch {
    return false; // a seed that doesn't open
  }
}
const keysOf = (entries) => new Set(entries.map((entry) => entry.key));
// What the person decides before a merge. nothing: the other list is only behind, so ours is sent as it is
export function mergeAsks(mine, theirs) {
  const [gone, goneThere] = [keysOf(mine.removed), keysOf(theirs.removed)];
  const known = keysOf([...mine.devices, ...mine.removed]);
  const added = theirs.devices.filter((device) => !known.has(device.key)).map((device) => device.key);
  return {
    added,
    removed: mine.devices.filter((device) => goneThere.has(device.key)).map((device) => device.key),
    nothing: added.length === 0 && [...goneThere].every((key) => gone.has(key)) && leadsTo(mine.links, theirs.key, mine.key) && theirs.version < mine.version,
  };
}
// Two lists that don't follow from each other become one. stays: {key: whether it stays}, for each key that mergeAsks names, and
// for one of ours that joined again there. The caller seals and signs, with the key of the list that `signer` names, or with a
// new one that gets a link from the keys of both lists.
export function mergeLists(mine, theirs, stays) {
  const by = (lists, id) => [...new Map(lists.flat().map((entry) => [id(entry), entry])).values()];
  const { added, removed: asked } = mergeAsks(mine, theirs);
  if (![...added, ...asked].every((key) => typeof stays[key] === 'boolean')) refuse('undecided');
  const all = by([theirs.devices, mine.devices], (device) => device.key); // for one key, our entry
  const gone = keysOf(mine.removed);
  const devices = all.filter((device) => !gone.has(device.key) && stays[device.key] !== false);
  const certificates = devices.map((device) => device.certificate).filter(Boolean);
  if (!unique(certificates)) refuse('undecided'); // one computer with two keys
  const kept = keysOf(devices);
  const left = all.filter((device) => !kept.has(device.key) && device.certificate).map((device) => ({ key: device.key, certificate: fingerprint(device.certificate) }));
  const removed = by([theirs.removed, mine.removed, left], (entry) => entry.key);
  const version = Math.max(mine.version, theirs.version) + 1;
  // Otherwise a replaced key could use up the versions, and nobody could edit any more
  if (theirs.version - mine.version > MAX.versionStep || version > MAX.version) refuse('version_limit');
  // Nobody who leaves may know the secrets of the key that signs. Our old key of a computer that joined again is no other device.
  const ours = keysOf(mine.devices);
  const safe = (list) => list.devices.every((device) => kept.has(device.key) || (ours.has(device.key) && certificates.includes(device.certificate)));
  const [toMine, toTheirs] = [leadsTo(mine.links, theirs.key, mine.key), leadsTo(theirs.links, mine.key, theirs.key)];
  const signer = toMine && safe(mine) && (!toTheirs || safe(theirs)) ? 'mine' : toTheirs && !toMine && safe(theirs) ? 'theirs' : 'new';
  return {
    version, devices, signer,
    removed: removed.filter((entry) => !kept.has(entry.key)).slice(-MAX.removed),
    links: by([theirs.links, mine.links], (link) => link.from + link.to).slice(-MAX.links),
  };
}

// What a host does with a request between devices. host: {privateKey, key, list, seen: Map}. Changes `host` when it accepts a list.
// Returns the code, whether the answer carries the host's list, and whether the host is out of the account.
export function hostReceive(host, now, envelope) {
  const { sender, text } = openDevice(host.privateKey, envelope);
  const message = parse(text);
  if (typeof message.type !== 'string' || !isHex(message.id, 16) || !Number.isSafeInteger(message.ts)) refuse('malformed');
  const kind = readList(host.list).devices.find((device) => device.key === sender)?.kind;
  const brings = message.type === 'list' && message.list !== undefined;
  if (kind !== undefined && kind !== 'client') return { code: 'not_allowed' };
  if (kind === undefined && !brings) return { code: 'unknown_sender' };
  if (Math.abs(message.ts - now) > MAX.clockSeconds) return { code: 'clock' };
  const seen = host.seen.get(sender) ?? new Map();
  for (const [id, ts] of seen) if (now - ts > MAX.clockSeconds) seen.delete(id);
  if (seen.has(message.id)) return { code: 'replay' };
  if (kind === 'client') {
    if (seen.size >= MAX.seenPerSender) return { code: 'busy' };
    host.seen.set(sender, seen.set(message.id, message.ts));
  }
  if (message.type === 'ring') return { code: 'ring_ok' };
  if (message.type !== 'list') return { code: 'unknown_type' };
  if (!brings) return { code: 'current', attach: true };
  if (!isBase64(message.list, MAX.envelope) || !isHex(message.signature, 64)) refuse('malformed');
  const bytes = Buffer.from(message.list, 'base64');
  let code;
  try {
    code = judgeList(host, bytes, hex(message.signature));
  } catch (error) {
    code = error.message;
  }
  if (code === 'accepted') {
    const list = readList(bytes);
    Object.assign(host, { list: bytes, key: list.key });
    const me = publicOf('x25519', host.privateKey).toString('hex');
    return { code, left: !list.devices.some((device) => device.key === me && device.kind === 'host') };
  }
  if (kind === undefined) return { code: 'unknown_sender' }; // it learns nothing about the list
  return { code, attach: code !== 'same' };
}

// What the sender does with the answer. host: the key it asked
export function readAnswer({ privateKey: mine, host, id }, envelope) {
  const { sender, text } = openDevice(mine, envelope);
  if (sender !== host) refuse('wrong_sender');
  const answer = parse(text);
  if (answer.reply_to !== id || typeof answer.code !== 'string') refuse('wrong_answer');
  return answer.code;
}

// Joining: the check number that both screens show, and the side that shows the code.
export const joinCommit = (nonce) => sha256(label('join-commit'), nonce).toString('hex');
export const joinCheck = (join, waiting, nonce) =>
  String(sha256(label('join-check'), sha256(join), sha256(waiting), nonce).readUInt32BE() % 1e6).padStart(6, '0');
// session: {code, waiting: the bytes of its first answer, startedAt, approvedAt}. Any surprise ends it: the code is spent.
export function joinReceive(session, now, envelope) {
  const end = session.approvedAt === undefined ? session.startedAt + MAX.joinSeconds : session.approvedAt + MAX.approvedSeconds;
  if (session.over || now >= end) return { code: 'refused' };
  const bytes = openShared({ kind: 2, key: joinKeys(session.code).request }, envelope);
  const message = parse(bytes);
  if (message.type === 'join' && isHex(message.id, 16) && isHex(message.commit, 32) && isJoiner(message.device)) {
    session.join ??= bytes;
    if (session.join.equals(bytes)) return { code: 'waiting' };
  } else if (message.type === 'open' && isHex(message.nonce, 32) && session.join) {
    const { id, commit } = parse(session.join);
    if (message.id === id && joinCommit(hex(message.nonce)) === commit) {
      return { code: session.approvedAt === undefined ? 'waiting' : 'joined', check: joinCheck(session.join, session.waiting, hex(message.nonce)) };
    }
  }
  session.over = true;
  return { code: 'refused' };
}
function isJoiner(device) {
  if (!isObject(device) || !['client', 'host'].includes(device.kind) || !isDevice({ ...device, seed: '0'.repeat(128), recovery: '0'.repeat(160) })) return false;
  try {
    sharedSecret(Buffer.alloc(32, 1), hex(device.key)); // fails for a key of low order, for which no seed can be sealed
    return isCertificate(device.certificate);
  } catch {
    return false;
  }
}
function isCertificate(value) {
  if (!isBase64(value, MAX.certificate)) return false;
  try {
    const der = Buffer.from(value, 'base64');
    return new crypto.X509Certificate(der).raw.equals(der);
  } catch {
    return false;
  }
}
// The new device. session: {code, join: the bytes it sent, nonce, privateKey}. Any surprise ends it.
// `accepted` counts only once the person said that both numbers are equal.
export function joinAnswer(session, envelope) {
  const { id, device } = parse(session.join);
  const bytes = openShared({ kind: 2, key: joinKeys(session.code).answer }, envelope);
  const answer = parse(bytes);
  if (answer.reply_to !== id) refuse('wrong_answer');
  if (session.over) return { code: 'ended' };
  if (answer.code === 'waiting' && isHex(answer.nonce, 32) && isHex(answer.account, 32)) {
    session.waiting ??= bytes; // only the first: a second one could be made to give any number
    if (session.waiting.equals(bytes)) return { code: 'waiting', check: joinCheck(session.join, bytes, session.nonce) };
  } else if (answer.code === 'joined' && session.waiting && isBase64(answer.list, MAX.list) && isHex(answer.signature, 64)) {
    const { account } = parse(session.waiting);
    const list = Buffer.from(answer.list, 'base64');
    if (isFirstList(account, list, hex(answer.signature)) && includes(readList(list), device, session.privateKey)) return { code: 'accepted' };
  }
  session.over = true;
  return { code: 'ended' };
}
// A list for someone who has none yet: signed by exactly this key, since links would lead to any other
function isFirstList(account, bytes, signature) {
  try {
    return judgeList({ key: account, list: null }, bytes, signature) === 'accepted' && readList(bytes).key === account;
  } catch {
    return false;
  }
}
function includes(list, device, mine) {
  const entry = list.devices.find((item) => item.key === device.key);
  if (!entry || !['kind', 'certificate', 'topic'].every((field) => entry[field] === device[field])) return false;
  try {
    return recoveryCheck(recoveryOf(entry, mine)) === list.recovery_check;
  } catch {
    return false;
  }
}

// The recovery key, as a device gets it from its entry in the list
const recoveryOf = (entry, mine) => (entry.kind === 'host' ? openSecret('host-recovery', mine, hex(entry.recovery)) : recoveryKey(openSecret('seed', mine, hex(entry.seed))));

// Recovery: who types the right words can sign with the account key
export const signRecovery = (key, id, device) => sign(key, 'recover', id, device).toString('hex');
export function recoveryReceive(host, envelope) {
  const me = publicOf('x25519', host.privateKey).toString('hex');
  const key = recoveryOf(readList(host.list).devices.find((device) => device.key === me), host.privateKey);
  const message = parse(openShared({ kind: 3, key: recoveryKeys(key).request }, envelope));
  if (message.type !== 'recover' || !isHex(message.id, 16) || !isHex(message.key, 32) || !isHex(message.signature, 64)) refuse('malformed');
  return { code: verify(hex(host.key), hex(message.signature), 'recover', hex(message.id), hex(message.key)) ? 'recovered' : 'wrong_words' };
}
// The new client, for each host that answers. key: the account key that code and words gave
export function recoveryAnswer({ privateKey: mine, key, id }, envelope) {
  const { sender, text } = openDevice(mine, envelope);
  const answer = parse(text);
  if (answer.reply_to !== id || typeof answer.code !== 'string') refuse('wrong_answer');
  if (answer.code !== 'recovered') return answer.code;
  if (!isBase64(answer.list, MAX.list) || !isHex(answer.signature, 64)) refuse('malformed');
  const list = Buffer.from(answer.list, 'base64');
  if (!isFirstList(key, list, hex(answer.signature))) refuse('bad_signature');
  return readList(list).devices.some((device) => device.key === sender && device.kind === 'host') ? 'recovered' : refuse('wrong_sender');
}

// Invitations: the code of a link, and what follows from it. bytes: the 33 bytes of the code
export const inviteCode = ({ topic, key }) => Buffer.concat([Buffer.of(1), hex(topic), key]).toString('base64url');
export function readInvite(input) {
  const [, code] = input.replace(/^[ \t\r\n]+|[ \t\r\n]+$/g, '').match(/^(?:https:\/\/[^\s#]+\/invite\/#|remote-ultra:invite\/)?([A-Za-z0-9_-]{44})$/) ?? [];
  if (!code) refuse('bad_code');
  const bytes = Buffer.from(code, 'base64url');
  return bytes[0] === 1 ? bytes : refuse('unknown_version');
}
export const inviteKeys = (bytes) => ({ topic: bytes.subarray(1, 17).toString('hex'), request: derive(bytes, 'invite-request'), answer: derive(bytes, 'invite-answer') });
export const inviteCommit = (nonce) => sha256(label('invite-commit'), nonce).toString('hex');
// What binds the host to its certificate before the approval without showing it
export const inviteHost = (salt, certificate) => sha256(label('invite-host'), salt, certificate).toString('hex');
export const inviteCheck = (ask, waiting, nonce) =>
  String(sha256(label('invite-check'), sha256(ask), sha256(waiting), nonce).readUInt32BE() % 1e4).padStart(4, '0');
export const openInvite = (key, envelope) => (envelope.length > MAX.inviteEnvelope ? refuse('too_large') : openShared({ kind: 4, key }, envelope));

// The host. invite: {bytes, startedAt, cancelledAt, waiting: what it answers to each new id, requests: Map}. It remembers every
// request until the link is forgotten: a repeated message starts nothing, and no number is given twice.
const isLive = (invite, now) => invite.cancelledAt === undefined && now - invite.startedAt < MAX.inviteSeconds;
const isWaiting = (invite, now, request) => isLive(invite, now) && request.code === undefined && now - request.askedAt < MAX.waitSeconds;
export function inviteReceive(invite, now, envelope) {
  const { requests } = invite;
  const bytes = openInvite(inviteKeys(invite.bytes).request, envelope);
  const message = parse(bytes);
  if (!isHex(message.id, 16)) refuse('malformed');
  const known = requests.get(message.id);
  if (message.type === 'ask' && known) return { code: isWaiting(invite, now, known) && known.ask.equals(bytes) ? 'waiting' : 'refused' };
  if (message.type === 'ask') {
    if (!isLive(invite, now) || !isHex(message.commit, 32) || !isName(message.name) || !isCertificate(message.certificate)) return { code: 'refused' };
    // Also those that were not opened: who asks could try numbers without showing up
    if ([...requests.values()].filter((request) => isWaiting(invite, now, request)).length >= MAX.waiting) return { code: 'busy' };
    requests.set(message.id, { ask: bytes, askedAt: now });
    return { code: 'waiting' };
  }
  if (message.type !== 'open' || !known || !isHex(message.nonce, 32) || inviteCommit(hex(message.nonce)) !== parse(known.ask).commit) return { code: 'refused' };
  if (known.code === 'approved' && now - known.decidedAt < MAX.approvedSeconds) return { code: 'approved' };
  if (!isWaiting(invite, now, known)) return { code: 'refused' };
  if (known.check === undefined) {
    const check = inviteCheck(known.ask, Buffer.from(invite.waiting[message.id]), hex(message.nonce));
    if ([...requests.values()].some((request) => request.check === check)) known.code = 'refused';
    else known.check = check;
  }
  return known.code ? { code: 'refused' } : { code: 'waiting', check: known.check };
}
// What the owner decided on one request. number: what they typed, or null to reject it
export function inviteDecide(invite, now, id, number) {
  const request = invite.requests.get(id);
  if (!request?.check || !isWaiting(invite, now, request)) return 'ended';
  request.decidedAt = now;
  request.code = number === request.check ? 'approved' : 'refused';
  return request.code;
}
// The friend. session: {bytes, ask: the bytes it sent, nonce}
export function inviteAnswer(session, envelope) {
  const bytes = openInvite(inviteKeys(session.bytes).answer, envelope);
  const answer = parse(bytes);
  if (answer.reply_to !== parse(session.ask).id) refuse('wrong_answer');
  if (session.over) return { code: 'ended' };
  if (answer.code === 'waiting' && isHex(answer.nonce, 32) && isHex(answer.host, 32)) {
    session.waiting ??= bytes; // only the first: a second one could be made to give any number
    if (session.waiting.equals(bytes)) return { code: 'waiting', check: inviteCheck(session.ask, bytes, session.nonce) };
  }
  session.over = true;
  if (answer.code === 'refused' || answer.code === 'busy') return { code: answer.code };
  if (answer.code === 'approved' && session.waiting && isName(answer.name) && isHex(answer.salt, 32) && isCertificate(answer.certificate)
    && inviteHost(hex(answer.salt), Buffer.from(answer.certificate, 'base64')) === parse(session.waiting).host) {
    return { code: 'approved', name: answer.name, certificate: answer.certificate, addresses: usableAddresses(answer.addresses) };
  }
  return { code: 'ended' };
}

// Tunnels
export const tunnelKeys = ({ mine, theirs, client, host, clientDevice, hostDevice }) => {
  const secret = agree(mine, theirs);
  const context = Buffer.concat([client, host, clientDevice, hostDevice]);
  return { secret, client: derive(secret, 'tunnel-client', context), host: derive(secret, 'tunnel-host', context) };
};
const tunnelNonce = (counter) => Buffer.concat([Buffer.alloc(4), counter]);
export function sealTunnel({ key, lane, flow, counter, payload }) {
  const number = Buffer.alloc(8);
  number.writeBigUInt64BE(BigInt(counter));
  const head = Buffer.concat([Buffer.of(lane, flow), number]);
  return Buffer.concat([head, encrypt(key, tunnelNonce(number), head, payload)]);
}
// opener: { key, newest: 0n, seen: new Set() }
export function openTunnel(opener, packet) {
  if (packet.length < 26 || packet.length > 1526) refuse('unreadable');
  const counter = packet.readBigUInt64BE(2);
  if (counter === 0n || counter + 2048n <= opener.newest || opener.seen.has(counter)) refuse('replay');
  const payload = decrypt(opener.key, tunnelNonce(packet.subarray(2, 10)), packet.subarray(0, 10), packet.subarray(10));
  opener.seen.add(counter);
  if (counter > opener.newest) opener.newest = counter;
  return { lane: packet[0], flow: packet[1], payload };
}

// The mailbox: the status it refuses a request with before passing anything on, or 0. length: bytes of the body
export function mailboxRefusal({ method, path, headers = {}, length = 0 }) {
  const [, topic] = path.match(/^\/v1\/([^/?]+)$/) ?? [];
  if (topic === undefined) return 404;
  if (method !== 'GET' && method !== 'POST') return 405;
  if (headers.origin !== undefined) return 403;
  if (!isHex(topic, 16)) return 400;
  if (method === 'POST') return length > MAX.envelope ? 413 : 0;
  if (headers.upgrade?.toLowerCase() !== 'websocket') return 426;
  const [, secret] = headers.authorization?.match(/^Bearer ([0-9a-f]{64})$/) ?? [];
  return secret && topicOf(hex(secret)) === topic ? 0 : 401;
}
