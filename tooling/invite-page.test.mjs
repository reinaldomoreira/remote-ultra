import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import vm from 'node:vm';

const read = (path) => readFileSync(new URL(`../${path}`, import.meta.url), 'utf8');
const brand = JSON.parse(read('packaging/brand.json'));
const html = read('docs/invite/index.html').replaceAll('\r\n', '\n'); // a browser hashes it with \n
const only = (tag) => {
  const found = [...html.matchAll(new RegExp(`<${tag}\\b([^>]*)>([^]*?)</${tag}>`, 'g'))];
  assert.equal(found.length, 1, `one <${tag}>`);
  assert.equal(found[0][1], '', `<${tag}> has no attributes`);
  return found[0][2];
};
const script = only('script');
const style = only('style');
const code = 'AbC-_019'.repeat(5) + 'wxyz';
const page = 'https://example.test/invite/';

// Runs the page's script against the few parts of a browser that it uses.
function open({ hash = `#${code}`, languages = ['en-US'], userAgent = 'Windows NT 10.0', maxTouchPoints = 0, clipboard = async () => {} } = {}) {
  const listeners = {};
  const element = (key) => ({ dataset: { text: key }, removeAttribute(name) { delete this[name]; }, addEventListener(name, run) { this[name] = run; } });
  const ids = Object.fromEntries([...html.matchAll(/ id="(\w+)"/g)].map(([, id]) => [id, element()]));
  const labelled = [...html.matchAll(/ data-text="(\w+)"/g)].map(([, key]) => element(key));
  const location = { hash, href: `${page}?from=chat${hash}` };
  const copied = [];
  const document = { documentElement: {}, getElementById: (id) => ids[id], querySelectorAll: () => labelled };
  const navigator = { languages, userAgent, maxTouchPoints, clipboard: { writeText: async (text) => { await clipboard(); copied.push(text); } } };
  const texts = vm.runInNewContext(`${script}\nTEXTS`, { document, navigator, location, addEventListener: (name, run) => { listeners[name] = run; } });
  return { ids, labelled, location, copied, document, listeners, texts };
}

test('the policy allows only this style and this script', () => {
  const hash = (text) => `'sha256-${createHash('sha256').update(text).digest('base64')}'`;
  assert.equal(/http-equiv="Content-Security-Policy" content="([^"]*)"/.exec(html)[1],
    `default-src 'none'; img-src data:; style-src ${hash(style)}; script-src ${hash(script)}; base-uri 'none'; form-action 'none'; require-trusted-types-for 'script'`);
  assert.ok(html.indexOf('Content-Security-Policy') < html.indexOf('<link'), 'it comes before what it restricts');
  assert.doesNotMatch(html, /\s(style|on\w+)="/);
});

test('it sends no referrer and stays out of search engines', () => {
  assert.match(html, /<meta name="referrer" content="no-referrer">/);
  assert.match(html, /<meta name="robots" content="noindex">/);
});

test('the only outside address is the download link', () => {
  const addresses = [...html.replace("xmlns='http://www.w3.org/2000/svg'", '').matchAll(/(?:https?:)?\/\/[\w.-]+\.[^\s"'`<>)]*/g)].map(([a]) => a);
  assert.deepEqual(addresses, [`${brand.homepage}/releases/latest`]);
  assert.ok(html.includes(`<a href="${addresses[0]}" rel="noreferrer"`));
  assert.doesNotMatch(html, /\ssrc=|srcset=|url\(|@import/);
  assert.equal(html.match(/<link\b/g).length, 1);
  assert.match(html, /<link rel="icon" href="data:/);
  assert.doesNotMatch(script, /fetch|XMLHttpRequest|sendBeacon|WebSocket|EventSource|import\(|innerHTML|document\.write|location\s*=|location\.(assign|replace)|\.click\(/);
});

test('the address of the page has the shape that host and client accept', () => {
  assert.match(brand.invitePage, /^(https:\/\/[a-z0-9.-]+\/([\w.-]+\/)*invite\/)?$/);
});

test('name and scheme are those of brand.json', () => {
  assert.equal(/^const NAME = '(.*)';$/m.exec(script)[1], brand.name);
  assert.equal(/^const SCHEME = '(.*)';$/m.exec(script)[1], brand.scheme);
  assert.ok(html.includes(`<title>${brand.name}</title>`));
});

test('a complete code can be opened', () => {
  const { ids } = open();
  assert.equal(ids.open.href, `${brand.scheme}:invite/${code}`);
  assert.deepEqual([ids.page.hidden, ids.bad.hidden, ids.invitation.hidden, ids.open.hidden, ids.noApp.hidden], [false, true, false, false, true]);
});

for (const [name, hash] of Object.entries({
  'no code': '',
  'an empty one': '#',
  'a short one': `#${code.slice(1)}`,
  'a long one': `#${code}A`,
  'a line break at the end': `#${code}\n`,
  'another character': `#${code.slice(1)}=`,
  'an escaped one': `#${code.slice(3)}%41`,
  'markup': `#<img src=x onerror=alert(1)>${code}`,
})) {
  test(`the link is incomplete with ${name}`, () => {
    const { ids, document, texts } = open({ hash });
    assert.deepEqual([ids.page.hidden, ids.bad.hidden, ids.invitation.hidden, ids.open.href], [false, false, true, undefined]);
    assert.equal(document.title, `${texts.en.badTitle} - ${brand.name}`);
  });
}

test('another link in the same tab replaces the first', () => {
  const { ids, location, listeners } = open();
  location.hash = '#bad';
  listeners.hashchange();
  assert.deepEqual([ids.bad.hidden, ids.invitation.hidden, ids.open.href], [false, true, undefined]);
});

test('copying gives the link without a query', async () => {
  const { ids, copied, texts } = open();
  await ids.copy.click();
  assert.deepEqual(copied, [`${page}#${code}`]);
  assert.equal(ids.status.textContent, texts.en.copied);
});

test('a refused copy says so', async () => {
  const { ids, texts } = open({ clipboard: async () => { throw new Error('denied'); } });
  await ids.copy.click();
  assert.equal(ids.status.textContent, texts.en.notCopied);
});

for (const [name, device] of Object.entries({
  'an iPhone': { userAgent: 'Mozilla/5.0 (iPhone; CPU iPhone OS 18_0 like Mac OS X)' },
  'an iPad': { userAgent: 'Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7)', maxTouchPoints: 5 },
})) {
  test(`${name} is told that it needs another device`, () => {
    const { ids } = open(device);
    assert.deepEqual([ids.noApp.hidden, ids.open.hidden, ids.steps.hidden], [false, true, true]);
  });
}

for (const [name, userAgent] of Object.entries({
  'phone': 'Mozilla/5.0 (Linux; Android 15; Pixel 8) Mobile',
  'tablet': 'Mozilla/5.0 (Linux; Android 15; SM-X710)',
})) {
  test(`an Android ${name} can open the app or download it`, () => {
    const { ids } = open({ userAgent, maxTouchPoints: 5 });
    assert.equal(ids.open.href, `${brand.scheme}:invite/${code}`);
    assert.deepEqual([ids.noApp.hidden, ids.open.hidden, ids.steps.hidden], [true, false, false]);
  });
}

for (const [languages, expected] of [[['pt-BR', 'en'], 'pt-BR'], [['pt-PT'], 'pt-BR'], [['en-GB', 'pt-BR'], 'en'], [['fr', 'pt'], 'pt-BR'], [['fr'], 'en'], [[], 'en']]) {
  test(`a browser in [${languages}] gets ${expected}`, () => {
    const { document, labelled, texts } = open({ languages });
    assert.equal(document.documentElement.lang, expected);
    for (const { dataset, textContent } of labelled) assert.equal(textContent, texts[expected][dataset.text]);
  });
}

test('both languages have the same texts, and the page uses them all', () => {
  const { texts, labelled } = open();
  assert.deepEqual(Object.keys(texts), ['en', 'pt-BR']);
  assert.deepEqual(Object.keys(texts['pt-BR']), Object.keys(texts.en));
  for (const text of Object.values(texts).flatMap(Object.values)) assert.ok(text);
  assert.deepEqual([...new Set([...labelled.map((e) => e.dataset.text), 'copied', 'notCopied'])].sort(), Object.keys(texts.en).sort());
});
