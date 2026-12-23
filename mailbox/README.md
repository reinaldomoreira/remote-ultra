# Mailbox

The server of the optional account: it passes sealed messages between devices that are online, and stores nothing. What it
does and what it can see: [docs/account-format.md](../docs/account-format.md), section 7.

**It is not published.** `mailbox` in `packaging/brand.json` is empty, and while it is, the programs hide the account.

| File | What |
|---|---|
| `mailbox.mjs` | The rules, for both servers below |
| `worker.mjs`, `wrangler.toml` | The real server, on Cloudflare |
| `node.mjs` | The same on plain Node, **for tests only**: this computer only, no TLS |

Tests: `node --test "mailbox/*.test.mjs"`. A server for other tests: `node mailbox/node.mjs --port 0 --answer-ms 200`
prints `listening on http://127.0.0.1:<port>` and runs until its input closes.

## Publishing it (only the owner)

1. Make a free Cloudflare account and choose its `workers.dev` name. No card and no domain are needed. The free plan stops
   when its daily requests are used up instead of costing money.
2. In this folder: `npx wrangler@4 login`, then `npx wrangler@4 deploy` (4.36 or later). It prints the address,
   `https://mailbox.<your name>.workers.dev`.
3. Check it, see below. Then put the address, without a path or a slash at the end, in `mailbox` of `packaging/brand.json`,
   in a PR of its own. The next release shows the account. **Released programs keep this address**: a domain of your own,
   added to the Worker before that PR, lets you move the server later.

Publishing again closes every connection; the hosts come back within minutes. To stop it: `npx wrangler@4 delete`. The
programs then behave as without a mailbox, and saved addresses keep working.

**Leave its logs off.** `wrangler.toml` turns them off, because they hold the address of every message. `wrangler tail` and
the live logs of the dashboard show the same: use them only while nobody else uses the server.

## Not proven until it is published

The tests run the Worker's code with stand-ins for Cloudflare. On the real one, check:

- `wrangler deploy` accepts the file, with the free plan: the object, and the limit by address (`ratelimits`).
- A host stays connected for hours, and its pings neither wake nor bill the object (the dashboard shows its active time).
- A request arrives after some minutes of silence, so with the object hibernated.
- The 33rd listener closes the first with code 4000.
- The 61st request within a minute from one address to one topic gets 429, also over IPv6.
- A body of 196,608 bytes passes both ways.
- A listener that stops reading gets nothing more after about 1 MiB. This needs `bufferedAmount` of the platform's
  WebSocket, which its documentation doesn't name; without it the unread messages fill the object's memory (128 MiB), and
  all listeners of that topic have to connect again.

Known limits there: Cloudflare counts the 120 requests a minute of one address for each of its locations, and only roughly.
The counts of a topic start again when its object hibernates, which it does after some seconds without a request: keeping
them would mean writing addresses to a disk. Any address can use up the free plan (section 9 of the format).
