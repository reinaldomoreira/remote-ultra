# Account format

For whoever writes or reviews the optional account ([ROADMAP](../ROADMAP.md) 4B): the exact bytes that host, client and
mailbox exchange. Nothing of it ships yet. `tooling/account-format.mjs` is the reference, for tests only, and
`tooling/account-vectors/*.json` the cases that **every implementation must pass**, with the codes used here. A change here
changes all three.

**In one paragraph.** An account is a list of devices, signed by a key that exists only while someone types five words on a
device that holds the *seed*. No e-mail, password or user database. Every member keeps the whole list and gives it to the
others. The *mailbox*, our server, only passes sealed messages between devices that are online now, and stores nothing.

## 1. Notation

- `a ‖ b` joins bytes. `L(name)` is the ASCII text `remote-ultra-<name>-v1` and one zero byte. Numbers are big-endian.
- `H` is SHA-256. `D(secret, name, context)` is HKDF-SHA256 with an empty salt, info `L(name) ‖ context` and 32 bytes of
  output. The context is empty when not given.
- Ed25519 signs, X25519 agrees on secrets, AES-256-GCM seals, with a 12-byte nonce and the 16-byte tag at the end. All keys
  are the raw 32 bytes. An X25519 result of only zeros is refused (OpenSSL's `EVP_PKEY_derive` fails by itself).
- Messages are JSON objects in strict UTF-8 without a byte order mark. Fixed-size bytes are lowercase hex of the exact
  length. Certificates (DER) and lists are standard base64 with padding, and encoding them again must give the same text.
  Numbers are written as plain integers, and no field twice.
- Every random value comes from the system's generator. Vectors use fixed ones.

## 2. Keys and codes

| What | How it is made | Who holds it |
|---|---|---|
| TLS certificate | The one each program already has | Its device; the certificate is in the list |
| Device key | X25519, new for each join. **Identifies the device in the list** | Its device |
| Seed | 16 random bytes, new with each account key | Trusted clients, and the printed sheet. Never a host |
| Five words | Drawn by the app from the 2048 of `packaging/account-words.txt`: 55 bits. Never chosen by the person | The person |
| Account key | Ed25519; private key = `scrypt(words, L("account") ‖ seed, N=2^17, r=8, p=1, 32 bytes)` | Nobody: made again for each signature, then erased. The public half is in the list |
| Recovery key | `R = D(seed, "recovery")` | Every member, in the list. It doesn't give the seed |

**Words.** Lowercase, separated by spaces, hyphens, commas or line breaks when typed, joined by one space for scrypt.
Not five, or one that is not in the list, is refused before scrypt.

**Cost of scrypt.** 128 MiB. Measured 0.4 s on a desktop PC under load; about 2 to 4 s on a slow phone, an estimate. OpenSSL
refuses it unless `maxmem` is raised: pass 256 MiB. On Android use the OpenSSL that the app already builds with, not Java,
whose heap may be too small.

**Guessing the words.** Whoever has the seed *and* the account's public key can try words offline. Each try moves 256 MiB
through memory, so a card with 1 TB/s makes at most about 4,000 a second: 140,000 card-years for half of the 2^55
combinations, some US$ 400 million at US$ 0.30 an hour. Fewer or chosen words would break this.

**Recovery code** (printed): the seed and the first 12 bits of `H(L("recovery-code") ‖ seed)`, 140 bits, as 28 characters of
Crockford's alphabet `0123456789ABCDEFGHJKMNPQRSTVWXYZ`, in groups of four. **Join code** (shown for 10 minutes): 20 random
characters of the same alphabet, 100 bits. When typed: spaces and hyphens are dropped, letters are capitalized, `O` is `0`,
`I` and `L` are `1`. The length tells the two apart. A mistyped recovery code passes once in 4,096 times.

**Stored where.** The client keeps device key, seed, list with signature, and the account key it trusts beside its TLS key,
with the same protection. The host keeps device key, address secret, list with signature and trusted account key in a file of
its own that only it can read. Words, account private key and join codes are never stored or logged.

## 3. The list

At most 65,536 bytes. The signature is `Ed25519(account key, L("list") ‖ bytes)`. **The bytes are kept, passed on and
checked exactly as received**, never written again from the parsed form.

```
{ "format": 1,
  "version": 7,                     1 to 2^31-1
  "recovery": hex 32,               R
  "devices": [                      at most 32
    { "kind": "client", "name": …, "certificate": base64, "key": hex 32, "seed": hex 64 },
    { "kind": "host",   "name": …, "certificate": base64, "key": hex 32, "topic": hex 16 } ],
  "removed": [ { "key": hex 32, "certificate": hex 32 } ],      at most 64, oldest first; the certificate's H
  "links": [ { "from": hex 32, "to": hex 32, "signature": hex 64 } ],   at most 32, oldest first
  "key": hex 32 }                   the account's public key that signs this list
```

- `name`: 1 to 64 bytes, without U+0000–1F, 7F–9F, 200B–200F, 2028–202E, 2060–206F, FEFF. Show it as plain text. The device
  that approves cuts a longer one.
- `certificate`: at most 2,048 bytes. `key`, `certificate` and `topic` are unique among the devices.
- `seed`: the seed for that client, sealed: `E ‖ AES-GCM(D(X25519(e, key), "seed", E ‖ key), nonce of zeros, no extra
  data, seed)`, where `e`, `E` is a new X25519 pair for each one.
- `removed` wins: a device whose key is in both is not a device. A removed key never comes back; the same computer joins again
  with a new one, and its old entry, if still there, moves to `removed`.
- A device of an unknown `kind` needs only `key`, is kept, and has no right.
- When `removed` or `links` is full the oldest entry goes. A host that missed 32 replacements of the key must join again.

**Checks, in this order:** size (`too_large`); JSON; `format` above 1 (`newer_format`); fields (`malformed`); signature by
`key` (`bad_signature`); `key` is the one trusted, or links lead to it (`unknown_key`); version against the list one has:
higher `accepted`, lower `older`, equal with the same bytes `same`, with others `conflict`. Only `accepted` changes anything:
the list replaces the old one and `key` becomes the trusted key.

**Who edits.** Only a client, with the words. It first asks every host of the list that is online for its list, takes the
highest version, checks that the words give its `key`, makes the change with version + 1, keeps fields it doesn't know,
and sends the result to every host, a removed one included. It tells the person which hosts have not confirmed and tries those
again whenever it reaches them.

**Replacing the account key.** Removing a *client* always does it, because the client had the seed: new seed, same words, new
key; the list has the new `recovery`, the new seed sealed for each remaining client, and a link `from` the old key `to` the
new one, with `signature = Ed25519(old key, L("link") ‖ from ‖ to)`. The person prints a new sheet; the old one stops working
at every host that has the new list. Removing a host doesn't replace the key: it never had the seed.

**A host that missed several changes** needs only the newest list: it is complete, and the links lead from any earlier key. A
replaced key can't take over a host that already left it, because no link leads back.

**Two edits at once.** Each host keeps the first and answers `conflict`, or `unknown_key` when both replaced the key. The
editor that gets this merges both lists while it still has the words: all devices of both, minus those removed in either;
all `removed` and `links`; the higher version + 1. If one certificate has two keys, one entry stays and the other is
removed. If the keys differ, it makes a third one with a link from each, since each seed is known to a client that the other
side removed. It opens the other side's seed with its own device key. An editor keeps its change in mind until the newest
list has it, and otherwise asks for the words again. If two clients removed each other at once, each host keeps the first,
and the person settles it at the host.

**What a host does with an accepted list.** Compared with the previous one:
- It pairs the certificate of each client whose key is new, with full access. A device it already knows keeps the access,
  end date and switch that its owner chose. Never the certificate of a `host`: hosts don't connect.
- It unpairs each certificate that was a client's, or is newly in `removed`, and is no client's now, **and ends its streams**,
  even if it had been paired by PIN.
- Each entry acts once: a device that the host's owner removes, or pairs again by PIN, stays so.
- Pairing changes are stored first and the list after them, so that a crash repeats the change instead of losing it.
- If its own key is not in the list, it has left: it unpairs the devices the account added and erases the account.

A client that is no longer in an accepted list erases seed and account. It pins the certificate of each `host`, and never
replaces a different one it already pinned without asking.

## 4. Envelopes

At most 98,304 bytes. The first byte says how it is sealed; anything else is dropped.

| First byte | Then | Key | Extra data |
|---|---|---|---|
| 1, between devices | sender's key (32) ‖ nonce (12) ‖ sealed text | `D(X25519(sender, receiver), "envelope", sender ‖ receiver)` | 1 ‖ sender ‖ receiver |
| 2, join | nonce (12) ‖ sealed text | section 5 | 2 |
| 3, recovery request | nonce (12) ‖ sealed text | `D(R, "recovery-request")` | 3 |
| 4 | reserved for invitations | | |

Nonces are random, new for each message. What doesn't open is dropped without an answer (`unreadable`), and so is `malformed`
text. There is no forward secrecy: who later steals a device key can read recorded messages, which hold addresses and lists.

**Request**, to a host's address: `{"type", "id": hex 16, "ts": UTC seconds, …}`. **Answer**, sealed the same way to the
sender: `{"reply_to": id, "code", …}`. The sender takes an answer only from the key it asked and with the id it sent; an id is
never used twice. That is all the protection answers need, without a clock.

| Request | Fields | Code of the answer |
|---|---|---|
| `ring` | `list_version` | `ring_ok` with `list_version`, `network` (the `RuNetwork` field) and `addresses`: at most 16 `{"ip", "port"}`, the port of plain HTTP |
| `list` | none | `current` with the host's `list` and `signature` |
| `list` | `list`, `signature` | A code of section 3. The host's own `list` and `signature` come along unless it is `accepted` or `same` |

**The host checks, in this order**, and answers with the first code that applies:
1. The sender is a `host` of the list: `not_allowed`. It is no device of the list: `unknown_sender`, unless it brings a list. That
   one is judged as any other, and if the sender then is not a client of the host's list the answer is still
   `unknown_sender`, without the list. So a new client brings the list that adds it, and a removed one learns nothing.
2. `ts` is more than 600 s away from its clock: `clock`, with `now`. The client tries once more with the host's time.
3. The id came before from this sender: `replay`. It is remembered until its `ts` is 600 s old. 64 remembered for one
   sender: `busy`.
4. Anything but `ring` and `list`: `unknown_type`.

A host also answers `not_allowed` to the `ring` of a client whose access there is switched off or over.

A client tries only literal IPv4 and IPv6 addresses, without a zone, and drops 0/8, 127/8, 169.254/16, 224/3, `::/96`,
`::ffff:0:0/96`, `fe80::/10` and `ff00::/8`. Whatever answers there must show the pinned certificate.

## 5. Joining

A client and a host join the same way. **T** is the trusted client, **N** the new device. From the code, as 20 normalized
ASCII characters: `D(code, "join-listen")` is the address secret (section 7), `"join-request"` the key from N to T,
`"join-answer"` the key from T to N. All envelopes have first byte 2.

1. T shows the code and listens for 600 s, by a clock that can't be set.
2. N sends `{"type": "join", "id": hex 16, "commit": H(L("join-commit") ‖ r), "device": {kind, name, certificate, key, topic}}`,
   with `r` 32 random bytes and `topic` only for a host. The certificate must parse with no byte left over.
3. T answers `{"reply_to", "code": "waiting", "nonce": hex 32, "account": the account's public key}`, always the same bytes.
4. N sends `{"type": "open", "id", "nonce": r}` every 2 s. T checks it against `commit`.
5. **Both screens show the same six digits:** the first 4 bytes of `H(L("join-check") ‖ H(join text) ‖ H(waiting text) ‖ r)`,
   modulo 1,000,000, with zeros in front. T also shows name and kind of N.
6. The person sees that the digits are equal, confirms it on N, and on T types the five words. T edits the list (section 3)
   and answers the next `open` with `{"reply_to", "code": "joined", "list", "signature"}`.
7. N takes it only after the person confirmed: the list is signed by `account` itself, and has N's own kind, key, certificate and
   topic.

**One code, one device.** A second `join` with other bytes, an `open` that doesn't match, or a request T can't make sense of ends
it: T answers `refused` from then on, stops listening and tells the person to start again with a new code. If that happens
after the approval, T tells them to check the new device. A message that doesn't open does nothing. Sending the same `join`
again is harmless.

**Why the digits.** Without them, whoever saw the code within its 10 minutes could answer in place of T and make a host join
their own account, or join in place of N. With them they must guess: `r` is fixed before T's nonce is known and shown only
after it, so one try has one chance in a million, and a failed one ends the code. The mailbox alone can't even try: it sees
only an address made from 100 random bits.

A mistyped or expired code, and a T that is gone, all look the same to N: nobody listens there.

## 6. Recovery

For someone whose trusted clients are all gone. Every host also listens at the address of `D(R, "recovery-listen")`, so the
sheet needs only the code and works while any host is online.

1. The new client N makes the account key from code and words, and sends to that address, with first byte 3:
   `{"type": "recover", "id": hex 16, "key": N's device key, "signature": Ed25519(account key, L("recover") ‖ id ‖ key)}`.
2. A host checks the signature with the key it trusts. It answers in an envelope with first byte 1 to `key`:
   `{"reply_to", "code": "recovered", "list", "signature"}`, or `wrong_words`.
3. N checks that the list is signed by its account key and that the sender is a `host` in it. Then it adds itself like any
   editor and sends the list to every host.

It works at once; every device shows that one was added. The sheet alone gives nothing but the chance to try words at a
host. If its thief also listens at the address while the owner recovers, they can go on offline, at the cost in section 2.
An old request sent again only gives its first sender the same answer. Without sheet or words, or with no host left, the
person starts a new account at each computer.

## 7. The mailbox

One small program: WebSocket and HTTP over TLS, SHA-256, nothing else. An address (topic) is the first 16 bytes of
`H(L("topic") ‖ secret)` as hex; the secret is 32 bytes. Senders know the address. Only who has the secret can listen, so a
removed device can't answer in place of a host.

| Request | Answer |
|---|---|
| `GET /v1/<topic>`, WebSocket, `Authorization: Bearer <secret as hex>` | 101. 400: not 32 lowercase hex characters. 401: wrong secret. 426: no WebSocket |
| `POST /v1/<topic>`, the envelope as body | 200 and the first answer. 404: nobody listens. 504: no answer in 10 s. 413: over 98,304 bytes, before reading more |
| Anything else | 404, or 405 for another method |
| Too many requests | 429 with `Retry-After` |
| With an `Origin` header | 403: no web page uses it |

- **Frames**, binary both ways: 16 bytes that the mailbox drew for this request ‖ envelope. The listener answers with the same
  16 bytes. Other tags, a second answer and text frames are dropped; a frame that is too long closes the connection.
- At most 8 listen at one topic; a ninth replaces the oldest. Each request goes to all, and the first answer counts. So a
  connection that died unnoticed doesn't hide the host, and all hosts can listen for a recovery.
- Default limits: 60 requests a minute for a topic and 120 for an IP address, each new listener counted.
- Listeners send a WebSocket ping every 60 s and connect again after 1 s, doubling up to 5 minutes, with a random part.
- It writes no topic, secret, body or address to a log or disk.
- **On Cloudflare:** one Durable Object per topic, with hibernating WebSockets, whose pings are answered without waking or
  billing it. The free plan has 100,000 requests a day, for everyone together, and then stops. So nobody asks "is it online?"
  on a timer: only when the person opens the list of computers or connects.

**What it learns:** IP addresses, times, sizes, device keys of senders, which addresses talk, and which hosts share a recovery
address. **What it can do:** refuse, delay, or repeat messages, and so also hold back a removal. It can't read or change
one, add a device, or answer for one.

## 8. Newer versions

- A new way of sealing gets a new first byte, and a new meaning of signed or derived bytes a new `L`. Bytes of one version
  are never valid in another, nor those of one message in place of another.
- A new field that a reader may ignore just appears. One that **limits** something must raise `format`: an old host would
  ignore the limit. Then old hosts refuse every later list, removals included, so the editor warns and names them first.
- Never go back to an older version because of an error from outside an envelope: the mailbox could cause it. The `code` in an
  answer, or a field in a list, may tell what the other side can do.
- Invitations (ROADMAP 4B.3) get first byte 4 and labels `invite-…`. A guest is not in the list; the host keeps its limits.

## 9. What this doesn't protect against

- Someone who controls a trusted client while the words are typed on it.
- A host that nobody has reached since a removal: it accepts the removed device until then. The app shows it as not confirmed.
- A compromised host: it knows the list. It can't sign one, nor connect to other hosts with its own entry.
- A removed host that still listens for a recovery with its old key can spoil one: it can answer first with an old list. The
  others then answer with the newer one.
- An account without any host: changes reach only the device that joins. Add a computer before a second client.
- Flooding: anyone can use up the free plan, and a removed client can ring until the per-topic limit. Saved addresses keep working.

## Word list

`packaging/account-words.txt` is the English list of [BIP 39](https://github.com/bitcoin/bips/tree/master/bip-0039) (commit
79c931ea), unchanged. MIT license, © 2013 Marek Palatinus, Pavol Rusnak, Aaron Voisine and Sean Bowe. The first four letters
tell each word apart. Another language needs only its own list: scrypt takes the text.
