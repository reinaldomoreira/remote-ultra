import assert from 'node:assert/strict';
import { test } from 'node:test';
import { mismatches, submodules } from './upstream.mjs';

const fork = '[submodule "a"]\n\tpath = third/a\n\turl = https://x/a.git\n\tbranch = master\n';

test('submodules prefixes each path and keeps its url', () => {
  assert.deepEqual([...submodules(fork, 'sunshine/')], [['sunshine/third/a', 'https://x/a.git']]);
});

test('a root file declaring every fork submodule has no mismatch', () => {
  assert.deepEqual(mismatches(submodules(fork, 'sunshine/'), { sunshine: fork }), []);
});

test('a fork submodule absent from the root is reported', () => {
  assert.deepEqual(mismatches(new Map(), { sunshine: fork }), ['missing: sunshine/third/a (https://x/a.git)']);
});

test('a changed url is reported', () => {
  const root = new Map([['sunshine/third/a', 'https://x/other.git']]);
  assert.deepEqual(mismatches(root, { sunshine: fork }), ['url differs: sunshine/third/a: https://x/other.git != https://x/a.git']);
});

test('a root entry no fork declares is reported', () => {
  assert.deepEqual(mismatches(new Map([['gone/b', 'u']]), { sunshine: '' }), ['not in any fork: gone/b']);
});
