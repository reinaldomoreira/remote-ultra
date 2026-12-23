// TEMPORARY proof: what the programs on two streamed monitors see when the pointer changes monitor
import { spawn, spawnSync } from 'node:child_process';
import { setTimeout as sleep } from 'node:timers/promises';

const TRIALS = 30;
const logs = ['', ''];
const viewers = [];
for (const i of [0, 1]) {
  spawnSync('swaymsg', ['focus', 'output', `HEADLESS-${i + 1}`]);
  const wev = spawn('stdbuf', ['-oL', 'wev'], { stdio: ['ignore', 'pipe', 'inherit'] });
  wev.stdout.on('data', (part) => { logs[i] += part; });
  viewers.push(wev);
  await sleep(2000);
}
const at = (log, x, y) => {
  for (const m of log.matchAll(/x, y: (-?[\d.]+), (-?[\d.]+)/g)) if (Math.abs(m[1] - x) < 1.5 && Math.abs(m[2] - y) < 1.5) return m.index;
  return -1;
};
const count = { click: { start: 0, position: 0, press: 0 }, drag: { press: 0, heldAcross: 0, releasedAtTheEnd: 0 } };
for (let trial = 0; trial < TRIALS * 2; trial += 1) {
  const mode = trial % 2 ? 'drag' : 'click';
  const x = 100 + trial * 15;
  logs[0] = logs[1] = '';
  const child = spawn(process.argv[2], ['--gtest_filter=TemporaryTwoMonitors.*'], {
    env: { ...process.env, TWO_MONITORS: mode, FIRST_X: String(x) }, stdio: ['ignore', 'pipe', 'pipe'],
  });
  let output = '';
  child.stdout.on('data', (part) => { output += part; });
  child.stderr.on('data', (part) => { output += part; });
  const killer = setTimeout(() => child.kill('SIGKILL'), 30000);
  const code = await new Promise((resolve) => { child.on('exit', resolve); });
  clearTimeout(killer);
  await sleep(200);
  if (code !== 0) { console.log(output.slice(-3000)); process.exit(1); }
  const [left, right] = logs;
  if (mode === 'click') {
    count.click.start += at(left, x, 200) >= 0;
    count.click.position += at(right, x, 400) >= 0;
    count.click.press += /button: .*pressed/.test(right);
  } else {
    const released = left.search(/button: .*released/);
    const last = at(left, 1280 + x, 500);
    count.drag.press += /button: .*pressed/.test(left);
    count.drag.heldAcross += at(left, 1280 + x, 400) >= 0 && last >= 0 && (released < 0 || released > last);
    count.drag.releasedAtTheEnd += last >= 0 && released > last;
  }
  if (trial < 2) logs.forEach((log, i) => console.log(`${mode} x=${x} monitor ${i + 1}\n${log.split('\n').filter((l) => /pointer/.test(l)).join('\n')}`));
}
console.log(`of ${TRIALS} each`, JSON.stringify(count));
viewers.forEach((wev) => wev.kill());
