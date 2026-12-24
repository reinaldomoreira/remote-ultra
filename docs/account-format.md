# Account format

For whoever writes or reviews the optional account ([ROADMAP](../ROADMAP.md) 4B): the exact bytes that host, client and
mailbox exchange. Nothing of it ships yet. `tooling/account-format.mjs` is the reference, for tests only, and
`tooling/account-vectors/*.json` the cases that **every implementation must pass**, with the codes used here. A change
here changes all three.

**In one paragraph.** An account is a list of devices, signed by a key that exists only while someone types five words on
a device that holds the *seed*. No e-mail, password or user database. Every member keeps the whole list and gives it to
the others. The *mailbox*, our server, only passes sealed messages between devices that are online now, and stores
nothing.

## 1. Notation

- `a ‖ b` joins bytes. `L(name)` is the ASCII text `remote-ultra-<name>-v1` and one zero byte. Numbers are big-endian.
- `H` is SHA-256. `D(secret, name, context)` is HKDF-SHA256 with an empty salt, info `L(name) ‖ context` and 32 bytes of
  output. The context is empty when not given.
- Ed25519 signs, X25519 agrees on secrets, AES-256-GCM seals, with a 12-byte nonce and the 16-byte tag at the end. All
  keys are the raw 32 bytes. An X25519 result of only zeros is refused (OpenSSL's `EVP_PKEY_derive` fails by itself).
- Messages are JSON objects in strict UTF-8 without a byte order mark. Fixed-size bytes are lowercase hex of the exact
  length. Certificates (DER) and lists are standard base64 with padding, and encoding them again must give the same text.
  Numbers are written as plain integers and no field twice; a reader need not check these two. Half a surrogate pair
  (`"\ud800"`) or a number that overflows (`1e999`) makes the whole text `malformed`, also in an unknown field: some JSON
  libraries refuse it, and an editor that kept it would lock out every host.
- Every random value comes from the system's generator. Vectors use fixed ones.

## 2. Keys and codes

| What | How it is made | Who holds it |
|---|---|---|
| TLS certificate | The one each program already has | Its device; the certificate is in the list |
| Device key | X25519, new for each join. **Identifies the device in the list** | Its device |
| Seed | 16 random bytes, new with each account key | Trusted clients, and the printed sheet. Never a host |
| Five words | Drawn by the app from the 2048 of one list, by its language: `packaging/account-words.txt` (English) or `account-words-pt.txt` (Portuguese). 55 bits. Never chosen by the person | The person |
| Account key | Ed25519; private key = `scrypt(words, L("account") ‖ seed, N=2^17, r=8, p=1, 32 bytes)` | Nobody: made again for each signature, then erased. The public half is in the list |
| Recovery key | `R = D(seed, "recovery")` | Clients, from the seed; hosts, sealed in the list. It doesn't give the seed |

**Words.** Words of either list are accepted, whatever the language of the app; no word is in both. Lowercase, separated
by spaces, hyphens, commas or line breaks when typed, joined by one space for scrypt. Not five, or one that is not in the
list, is refused before scrypt.

**Cost of scrypt.** 128 MiB. Measured 0.4 s on a desktop PC under load; about 2 to 4 s on a slow phone, an estimate.
OpenSSL refuses it unless `maxmem` is raised: pass 256 MiB. On Android use the OpenSSL that the app already builds with,
not Java, whose heap may be too small.

**Guessing the words.** Whoever has the seed *and* the account's public key can try words offline. Each try moves 256 MiB
through memory, so a card with 1 TB/s makes at most about 4,000 a second: 140,000 card-years for half of the 2^55
combinations, some US$ 400 million at US$ 0.30 an hour. Fewer or chosen words would break this.

**Recovery code** (printed): the seed and the first 12 bits of `H(L("recovery-code") ‖ seed)`, 140 bits, as 28 characters
of Crockford's alphabet `0123456789ABCDEFGHJKMNPQRSTVWXYZ`, in groups of four. **Join code** (shown for 10 minutes): 20
random characters of the same alphabet, 100 bits. When typed: spaces and hyphens are dropped, letters are capitalized, `O`
is `0`, `I` and `L` are `1`. The length tells the two apart. A mistyped recovery code passes once in 4,096 times.

**Stored where.** The client keeps device key, seed, list with signature, and the account key it trusts beside its TLS
key, with the same protection. The host keeps device key, address secret (new for each join), list with signature, trusted
account key and which certificates the account paired, in a file of its own that only it can read. Words, account private
key and join codes are never stored or logged.

**A new account** is a list of version 1 with one client, the one that makes it, and empty `removed` and `links`. A device
is in one account at a time: it leaves before it joins another.

## 3. The list

At most 131,072 bytes. The signature is `Ed25519(account key, L("list") ‖ bytes)`. **The bytes are kept, passed on and
checked exactly as received**, never written again from the parsed form.

```
{ "format": 1,
  "version": 7,                     1 to 2^31-1
  "recovery_check": hex 32,         H(L("recovery-check") ‖ R)
  "devices": [                      at most 32
    { "kind": "client", "name": …, "certificate": base64, "key": hex 32, "seed": hex 64 },
    { "kind": "host",   "name": …, "certificate": base64, "key": hex 32, "topic": hex 16, "recovery": hex 80 } ],
  "removed": [ { "key": hex 32, "certificate": hex 32 } ],      at most 64, oldest first; the certificate's H
  "links": [ { "from": hex 32, "to": hex 32, "signature": hex 64 } ],   at most 32, oldest first
  "key": hex 32 }                   the account's public key that signs this list
```

- `name`: 1 to 64 bytes, without U+0000–1F, 7F–9F, 200B–200F, 2028–202E, 2060–206F, FEFF. A device makes its own name
  fit before it joins. Show it as plain text.
- `certificate`: at most 2,048 bytes. Clients pin a host's, so a host with a new one joins again, and a host whose
  certificate has another issuer than subject doesn't start a join: authorities change them often. One is valid only
  if it parses and encoding it again gives the same bytes; otherwise its `H` in `removed` could miss the paired one. An
  invalid one pairs nobody, but doesn't make the list wrong. `key`, `certificate` and `topic` are unique among the
  devices, those that `removed` takes away included.
- `seed` of a client and `recovery` of a host: the seed, and `R`, sealed for that device only: `E ‖ AES-GCM(D(X25519(e,
  key), name, E ‖ key), nonce of zeros, no extra data, secret)`, with name `"seed"` or `"host-recovery"` and a new X25519
  pair `e`, `E` for each one. So a removed host that gets the list learns nothing of the new `R`. The device compares what
  it opens with `recovery_check`. If that fails it still accepts the list, since a removal must not wait, and says that it
  has to join again.
- `removed` wins: a device whose key is in both is not a device. A removed key never comes back; the same computer joins
  again with a new one, and its old entry, if still there, moves to `removed`.
- A device of an unknown `kind` needs only `key`, is kept, and has no right.
- When `removed` or `links` is full the oldest entry goes. A host that missed 32 replacements of the key must join again.

**Checks, in this order:** size (`too_large`); JSON; `format` above 1 (`newer_format`); fields (`malformed`); signature by
`key` (`bad_signature`); `key` is the one trusted, or links lead to it (`unknown_key`); version against the list one has:
higher `accepted`, lower `older`, equal with the same bytes `same`, with others `conflict`. Only `accepted` changes
anything: the list replaces the old one and `key` becomes the trusted key.

**Who edits.** Only a client, with the words:
1. It asks every host of its list that is online for its list and takes over what the checks accept. One that doesn't
   follow from its own is merged, or ignored if that is not allowed (below).
2. It checks that words and seed give the `key` of that list, and makes the change, keeping fields it doesn't know. The
   version is one above every list with a right signature whose key is its own or leads to it. A list more than 2^20
   versions above its own, or that leaves none up to 2^31-1, is ignored here, also when it follows, and in a merge, and
   its host named: that host has to leave and join again. Otherwise a replaced key could use up the versions, and nobody
   could edit any more. Hosts don't apply this limit, or one that lags could miss a removal.
3. It checks its result as a receiver would, limits included, before it signs.
4. It sends it to every host, a removed one included, tells the person which have not confirmed, and tries those again
   whenever it reaches them. When a `ring_ok` shows a lower `list_version` it sends its list; when higher, it asks for the
   host's.

**Replacing the account key.** New seed, new key, same words. The list gets the new `recovery_check`, the new secret
sealed for each device, and a link `from` the old key `to` the new one, with `signature = Ed25519(old key, L("link") ‖
from ‖ to)`. The person prints a new sheet and keeps the old one until every host has confirmed: a host that missed the
change knows only the old one.
- **Removing a device, client or host, always does this,** because a client had the seed and a host can listen for
  recoveries. The only exception is the old entry of a computer that joins again.
- **New words** are the same operation without removing anyone, for when somebody may know the old ones: the new key comes
  from the new words. The app offers it.

**A host that missed several changes** needs only the newest list: it is complete, and the links lead from any earlier
key. A replaced key can't take over a host that already left it, because no link leads back.

**Two edits at once.** Each host keeps the first and answers `conflict`, `older`, or `unknown_key` when both replaced the
key, with its own list. An editor that meets a list which doesn't follow from its own:
- **May merge it only if** the signature is right **and** its `key` is the one the editor trusts, or exactly the one that
  the words give with the seed that the list has for this device. A bad host can sign a list of its own. A seed that
  doesn't open means no. If the words were changed on one side, the person is asked for both.
- **Has nothing to merge** if that list has a lower version, no device and no `removed` entry that its own lacks (a device it
  removed counts as known), and the links of its own lead from that key: the host is only behind, and the editor just sends its own. The
  same goes for a list that it already merged into its own: it remembers the SHA-256 of the last 32. Otherwise a host could
  block every edit, its own removal too, by sending such a list again and again.
- **Doesn't tell the person** of the list of a host that it removed, unless that list's `key` follows from one that its own
  had too: the host may have made it up, and nothing would end the notice.
- **Asks the person** about each key that only the other list has, and each of its own that the other removed: does it stay?
  Otherwise someone who knows the words and has the seed of a removed client could slip a device in, or throw all others out. A
  new key with a certificate it knows is one question: did this computer join again? Only one of the two keys stays. Without an
  answer for each there is no merge.
- The result has the devices that stay, with the editor's own entry where both lists have the key, and the higher version + 1.
  Who doesn't stay goes to `removed`, unless it is of an unknown `kind` without a certificate. All other `removed` and all `links`
  are kept, newest last.
- **Signs** with the key of the list that the other's links lead to, if every device of that list stays; with a key that both
  share, if every device of both stays. An own old key of a computer that joined again counts as staying. Otherwise with a new key
  and a link from each, since each seed is known to a device that leaves.

If two clients removed each other at once, each host keeps the first, and the person settles it at the host.

**What a host does with an accepted list.** Compared with the previous one:
- It pairs the certificate of each client whose key is new, with full access. A certificate that is paired already is left
  alone: it keeps the access, end date and switch that its owner chose. Never the certificate of a `host`: hosts don't
  connect.
- It unpairs each certificate that was a client's, or is newly in `removed`, and is no client's now, **and ends its
  streams**, even if it had been paired by PIN.
- Each entry acts once: a device that the host's owner removes, or pairs again by PIN, stays so.
- Pairing changes are stored first and the list after them, so that a crash repeats the change instead of losing it. If
  they can't be stored, streams still end, but the list isn't stored and the answer isn't `accepted`: the host sends none.
- If the list has no `host` with its own key, it has left: it unpairs the devices the account added and erases the
  account. Those that its owner limited or switched off stay paired but switched off: joining an account that lists them
  gives them back that switch, with the same limits. One that somebody deletes by hand in between comes back without them;
  the host's page warns of that, except for one that was also paired with a PIN.

A client that is no longer in an accepted list erases seed and account. Hosts don't send it that list (section 4), so it
usually only sees `unknown_sender` from a host that had confirmed a list with it. That may mean a removal, or a bad host:
the client erases nothing, says so, and changes nothing until a host answers with its own list or a newer one that has it,
or until the app starts again. Each client also tells the hosts that a list it takes over no longer has. It pins the
certificate of each `host`, and never replaces a different one it already pinned without asking.

## 4. Envelopes

At most 196,608 bytes. The first byte says how it is sealed; anything else is dropped.

| First byte | Then | Key | Extra data |
|---|---|---|---|
| 1, between devices | sender's key (32) ‖ nonce (12) ‖ sealed text | `D(X25519(sender, receiver), "envelope", sender ‖ receiver)` | 1 ‖ sender ‖ receiver |
| 2, join | nonce (12) ‖ sealed text | section 5 | 2 |
| 3, recovery request | nonce (12) ‖ sealed text | `D(R, "recovery-request")` | 3 |
| 4 | reserved for invitations | | |

Nonces are random, new for each message. What doesn't open is dropped without an answer (`unreadable`), and so is
`malformed` text. There is no forward secrecy: who later steals a device key can read recorded messages, which hold
addresses and lists.

**Request**, to a host's address: `{"type", "id": hex 16, "ts": UTC seconds, …}`. **Answer**, sealed the same way to the
sender: `{"reply_to": id, "code", …}`. The sender takes an answer only from the key it asked and with the id it sent; an
id is never used twice. That is all the protection answers need, without a clock.

| Request | Fields | Code of the answer |
|---|---|---|
| `ring` | `list_version` | `ring_ok` with `list_version`, `network` (the `RuNetwork` field) and `addresses`: at most 16 `{"ip", "port"}`, the port of plain HTTP |
| `list` | none | `current` with the host's `list` and `signature` |
| `list` | `list`, `signature` | A code of section 3. The host's own `list` and `signature` come along unless it is `accepted` or `same` |

**The host checks, in this order**, and answers with the first code that applies:
1. The sender is in the list, but no `client`: `not_allowed`. It isn't in the list: `unknown_sender`, unless it brings a
   list. That one is judged as any other, and anything but `accepted` still becomes `unknown_sender`, without the host's
   list. So a new client brings the list that adds it, and a removed one learns nothing.
2. `ts` is more than 600 s away from its clock: `clock`, with `now`. The client tries once more with the host's time.
3. The id came before from this sender: `replay`. It is remembered until its `ts` is 600 s old. 64 remembered for one
   sender: `busy`. Ids of senders that aren't in the list are not remembered.
4. Anything but `ring` and `list`: `unknown_type`.

A host also answers `not_allowed` to the `ring` of a client whose access there is switched off or over.

A client tries only literal IPv4 and IPv6 addresses, without a zone, and drops 0/8, 127/8, 169.254/16, 224/3, `::/96`,
`::ffff:0:0/96`, `fe80::/10` and `ff00::/8`. Whatever answers there must show the pinned certificate.

## 5. Joining

A client and a host join the same way. **T** is the trusted client, **N** the new device. From the code, as 20 normalized
ASCII characters: `D(code, "join-listen")` is the address secret (section 7), `"join-request"` the key from N to T,
`"join-answer"` the key from T to N. All envelopes have first byte 2.

1. T shows the code and listens for 600 s, by a clock that can't be set.
2. N sends `{"type": "join", "id": hex 16, "commit": H(L("join-commit") ‖ r), "device": {kind, name, certificate, key,
   topic}}`, with `r` 32 random bytes and `topic` only for a host. The certificate must be valid
   (section 3).
3. T answers `{"reply_to", "code": "waiting", "nonce": hex 32, "account": the account's public key}`, always the same
   bytes. **N keeps the first one with its id. Any other bytes later end the join:** whoever knows `r` could choose them
   so that they give the digits they want.
4. N sends `{"type": "open", "id", "nonce": r}` every 2 s. T checks it against `commit`.
5. **Both screens show the same six digits:** the first 4 bytes of `H(L("join-check") ‖ H(join text) ‖ H(waiting text) ‖
   r)`, modulo 1,000,000, with zeros in front. T also shows name and kind of N.
6. The person sees that the digits are equal, confirms it on N, and on T types the five words. T edits the list (section
   3) and answers every `open` of the next 120 s with `{"reply_to", "code": "joined", "list", "signature"}`.
7. N uses it only after the person confirmed; one that comes earlier it keeps, and stops asking. The list passes section 3
   and is signed by `account` itself, not by a key that links lead to; it has N's own kind, key, certificate and topic;
   and what it seals for N fits `recovery_check`. Anything else ends the join.

T asks the hosts for the newest list before it shows the code, not again at the end, and stops if the account key changed.
**Right before it signs it checks that the join hasn't ended**, by its 600 s or otherwise; if so, it signs nothing. The
120 s start with the signature. It copies into the list only the fields of section 3. If the certificate is already there,
it says before the words which device this one replaces. A `device` with a wrong field, or with a key of low order, ends
the join.

A host listens at its own address only once it has the list. So T rings it from the first `joined` on, every 5 s until it
answers or for 120 s.

**One code, one device.** A second `join` with other bytes, an `open` that doesn't match, or any other message ends it: T
answers `refused` to everything from then on and tells the person to start again with a new code. If that happens after
the approval, T tells them to check the new device. What doesn't open, or isn't a JSON object, does nothing. Sending the
same `join` again is harmless.

**Why the digits.** Without them, whoever saw the code within its 10 minutes could answer in place of T and make a host
join their own account, or join in place of N. With them they must guess: `r` is fixed before T's nonce is known and shown
only after it, so one try has one chance in a million, and a failed one ends the code. The mailbox alone can't even try:
it sees only an address made from 100 random bits.

A mistyped or expired code, and a T that is gone, all look the same to N: nobody listens there.

## 6. Recovery

For someone whose trusted clients are all gone. Every host also listens at the address of `D(R, "recovery-listen")`, so
the sheet needs only the code and works while any host is online.

1. The new client N makes the account key from code and words, and sends to that address, with first byte 3: `{"type":
   "recover", "id": hex 16, "key": N's device key, "signature": Ed25519(account key, L("recover") ‖ id ‖ key)}`.
2. A host checks the signature with the key it trusts. It answers in an envelope with first byte 1 to `key`: `{"reply_to",
   "code": "recovered", "list", "signature"}`, or `wrong_words`.
3. N checks that the list passes section 3, is signed by its account key itself (links don't count), and that the sender
   is a `host` in it.
4. That host may have missed a change. So N sends `recover` again, with new ids, to the own address of every host in the
   list, where hosts take it too, and uses the highest version that passes step 3. `wrong_words` or silence from one of
   them is ignored. Then N adds itself like any editor, with these answers in place of step 1 there.

A host that missed a change of the key listens only at the address of the old sheet. The app says so when nobody answers.

It works at once; every device shows that one was added, when it gets the new list from a host, until the person there
confirms it. The sheet alone gives nothing but the chance to try words at a host. If its thief also listens at the
address while the owner recovers, they can go on offline, at the cost in section 2.
An old request sent again only gives its first sender the same answer. `wrong_words` may come from a thief who listens
there: the app says that the words are wrong *or* someone interferes. Without sheet or words, or with no host left, the
person starts a new account at each computer.

## 7. The mailbox

One small program: WebSocket and HTTP over TLS, SHA-256, nothing else. An address (topic) is the first 16 bytes of
`H(L("topic") ‖ secret)` as hex; the secret is 32 bytes. Senders know the address. Only who has the secret can listen, so
a removed device can't answer in place of a host.

| Request | Answer, the first that applies |
|---|---|
| Another path than `/v1/<topic>` | 404 |
| Another method than `GET` and `POST` | 405 |
| With an `Origin` header: no web page uses it | 403 |
| The topic is not 32 lowercase hex characters | 400 |
| Too many requests | 429 with `Retry-After` |
| `GET`, with `Authorization: Bearer <secret as hex>` | 426: no WebSocket. 401: wrong secret. Else 101 |
| `POST`, the envelope as body | 413: over 196,608 bytes, before reading more. 404: nobody listens. 504: no answer in 10 s. Else 200 and the first answer |

- **Frames**, binary both ways: 16 bytes that the mailbox drew for this request ‖ envelope. The listener answers with the
  same 16 bytes. Other tags, a second answer and text frames are dropped; a frame that is too long closes the connection.
- At most 32 listen at one topic; one more replaces the oldest, which is closed with code 4000. Each request goes to all,
  and the first answer counts. So a connection that died unnoticed doesn't hide the host, and all hosts can listen for a
  recovery.
- Default limits a minute, each new listener counted: 60 requests of one IP address to one topic, 120 of one IP address,
  600 to one topic. An IPv6 address counts with its whole /64.
- The requests that wait at one topic hold at most 64 MiB together. One more gets 429, or slow senders could fill the memory.
- Listeners send a WebSocket ping every 60 s. They connect again after 1 s, doubling up to 5 minutes, with a random part;
  only a connection that lasted 5 minutes starts from 1 s again. After code 4000 they wait 5 minutes.
- It writes no topic, secret, body or address to a log or disk.
- **On Cloudflare:** one Durable Object per topic, with hibernating WebSockets, whose pings are answered without waking or
  billing it. The free plan has 100,000 requests a day, for everyone together, and then stops. So nobody asks "is it
  online?" on a timer: only when the person opens the list of computers or connects.

**What it learns:** IP addresses, times, sizes, device keys of senders, which addresses talk, and which hosts share a
recovery address. **What it can do:** refuse, delay, or repeat messages, and so also hold back a removal. It can't read or
change one, add a device, or answer for one.

## 8. Newer versions

- A new way of sealing gets a new first byte, and a new meaning of signed or derived bytes a new `L`. Bytes of one version
  are never valid in another, nor those of one message in place of another.
- A new field that a reader may ignore just appears. One that **limits** something must raise `format`: an old host would
  ignore the limit. Old hosts then refuse every later list, removals included, so the editor warns and names them first.
- Never go back to an older version because of an error from outside an envelope: the mailbox could cause it. The `code`
  in an answer, or a field in a list, may tell what the other side can do.
- Invitations (ROADMAP 4B.3) get first byte 4 and labels `invite-…`. A guest is not in the list; the host keeps its
  limits.

## 9. What this doesn't protect against

- Someone who controls a trusted client while the words are typed on it.
- Someone who knows the words *and* has the seed of a removed client or an old sheet: they can take over hosts that
  haven't been reached since that change. The owner's devices refuse their list, or ask before a merge.
- A client that missed a change of the key: it accepts a list made with the words and an old seed, as such a host does.
- A device that was limited at a host: its limits end when it is removed.
- What was in memory: a crash dump of the system can hold it. A portable copy protects the seed only as its folder does.
- A host that nobody has reached since a removal: it accepts the removed device until then. The app shows it as not
  confirmed; if that host was removed itself, only the device that did it shows this, until the person hides it.
- A removed host that never confirms it: it goes on getting the newer lists, but no recovery key.
- A bad host, when it is the only one that answers: it can say that it doesn't know a client, which then changes nothing.
  The app names it. With that host off and the app started again, it can be removed. As the host may follow somebody
  else's list, its owner also has to leave the account there.
- A compromised host: it knows the list, and stays able to spoil recoveries until it is removed. It can't sign a list, nor
  connect to other hosts with its own entry.
- **Blocked recovery:** whoever has a stolen client of the current list, or the sheet, can listen for the recovery too and
  answer first. They can't get in or sign, but the owner may have to go to a computer and start a new account there.
- An account without any host: changes reach only the device that joins. Add a computer before a second client.
- Flooding: one IP address is enough to use up the free plan in a day, and ten to reach the limit of a topic, also to hold
  back a removal. Saved addresses keep working.

## Word lists

`packaging/account-words.txt` and `account-words-pt.txt` are the English and Portuguese lists of [BIP
39](https://github.com/bitcoin/bips/tree/master/bip-0039) (commit 79c931ea), unchanged. MIT license, © 2013 Marek
Palatinus, Pavol Rusnak, Aaron Voisine and Sean Bowe. Only lowercase `a` to `z`. Within one list the first four letters
tell each word apart, across both they don't. Another language needs only its own list: scrypt takes the text.
