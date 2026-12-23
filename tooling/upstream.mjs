// Keeps the forks in step with their upstreams.
//   node tooling/upstream.mjs check          root .gitmodules declares every submodule of every fork
//   node tooling/upstream.mjs sync <fork>    merge the upstream branch into the fork's directory (squashed)
import { execFileSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';

export const FORKS = {
  sunshine: { url: 'https://github.com/SunshineStream/Sunshine.git', branch: 'master' },
  'moonlight-qt': { url: 'https://github.com/moonlight-stream/moonlight-qt.git', branch: 'master' },
  'moonlight-android': { url: 'https://github.com/moonlight-stream/moonlight-android.git', branch: 'master' },
};

// "path -> url" of a .gitmodules text, each path prefixed.
export function submodules(text, prefix = '') {
  const found = new Map();
  let path;
  for (const line of text.split(/\r?\n/)) {
    const [, key, value] = /^\s*(path|url)\s*=\s*(.+?)\s*$/.exec(line) ?? [];
    if (key === 'path') path = prefix + value;
    else if (key === 'url' && path) found.set(path, value);
  }
  return found;
}

// What the root file is missing or declares differently, as messages.
export function mismatches(root, forks) {
  const out = [];
  const expected = new Map(Object.entries(forks).flatMap(([dir, text]) => [...submodules(text, `${dir}/`)]));
  for (const [path, url] of expected) {
    if (!root.has(path)) out.push(`missing: ${path} (${url})`);
    else if (root.get(path) !== url) out.push(`url differs: ${path}: ${root.get(path)} != ${url}`);
  }
  for (const path of root.keys()) if (!expected.has(path)) out.push(`not in any fork: ${path}`);
  return out;
}

const read = (file) => {
  try {
    return readFileSync(file, 'utf8');
  } catch {
    return '';
  }
};
const git = (...args) => execFileSync('git', args, { stdio: 'inherit' });

function check() {
  const forks = Object.fromEntries(Object.keys(FORKS).map((dir) => [dir, read(`${dir}/.gitmodules`)]));
  const bad = mismatches(submodules(read('.gitmodules')), forks);
  for (const line of bad) console.error(`.gitmodules: ${line}`);
  return bad.length ? 1 : 0;
}

function sync(name) {
  const fork = FORKS[name];
  if (!fork) {
    console.error(`usage: upstream.mjs sync <${Object.keys(FORKS).join('|')}>`);
    return 2;
  }
  // git subtree needs the upstream commit of the last sync, and only the clone that made that sync has it
  // (the squashed commits are all that is pushed): fetch it by hash first.
  const last = execFileSync('git', ['log', '-1', `--grep=^git-subtree-dir: ${name}/*$`, '--format=%b'], { encoding: 'utf8' });
  const split = /^git-subtree-split: ([0-9a-f]{40})$/m.exec(last)?.[1];
  if (split) git('fetch', '--depth=1', '--no-tags', fork.url, split);
  // Depth 1: a squashed subtree merge reads only the two upstream trees, never the history between them.
  git('fetch', '--depth=1', '--no-tags', fork.url, fork.branch);
  git('subtree', 'merge', `--prefix=${name}`, '--squash', 'FETCH_HEAD', '-m', `chore(${name}): sync with upstream ${fork.branch}`);
  return check();
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  const [command, arg] = process.argv.slice(2);
  process.exit(command === 'check' ? check() : command === 'sync' ? sync(arg) : 2);
}
