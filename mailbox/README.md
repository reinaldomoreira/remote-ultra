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

Its address is `remote-ultra.reinaldomoreira.com.br` (`routes` in `wrangler.toml`). **Released programs keep this address**:
a domain of our own lets the server move later, and losing the domain would break the account for everyone.

1. Make a free Cloudflare account, without a card. The free plan stops when its daily requests are used up instead of
   costing money.
2. Add `reinaldomoreira.com.br` there with the free plan. Cloudflare copies the DNS records that it finds: compare them with
   those at registro.br before the next step, and set the ones of GitHub Pages to *DNS only*. A missing record takes that site down.
3. At registro.br, turn DNSSEC off first. The domain has it now: with the old DS record still published, other DNS servers
   stop resolving the whole domain. Wait until `https://dns.google/resolve?name=reinaldomoreira.com.br&type=DS` shows no
   `Answer`, and one hour more, as others may keep the old one that long. If the panel only removes it together with the DNS
   servers, expect the sites of the domain to fail for up to that hour.
4. Replace the DNS servers there with the two that Cloudflare shows, and wait until it says *Active*. DNSSEC can go back on then.
5. Turn *Browser Integrity Check* off for this hostname (a configuration rule): it stops requests without a browser's
   headers, and the host sends none.
6. In this folder: `npx wrangler@4 login`, then `npx wrangler@4 deploy` (4.36 or later). `--dry-run` checks the files only.
7. Check it, see below. Then put `https://remote-ultra.reinaldomoreira.com.br`, without a slash at the end, in `mailbox` of
   `packaging/brand.json`, in a PR of its own. The next release shows the account.

Publishing again closes every connection; the hosts come back within minutes. To stop it: `npx wrangler@4 delete`. The
programs then behave as without a mailbox, and saved addresses keep working.

**Leave its logs off.** `wrangler.toml` turns them off, because they hold the address of every message. `wrangler tail` and
the live logs of the dashboard show the same: use them only while nobody else uses the server.

## Not proven until it is published

The tests run the Worker's code with stand-ins for Cloudflare. On the real one, check:

- A host and the apps get through Cloudflare's own protections (step 5).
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
