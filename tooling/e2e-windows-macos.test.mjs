import assert from 'node:assert/strict';
import { test } from 'node:test';
import { inputProblems, streamWindows, target } from './e2e-windows-macos.mjs';

test('streamWindows finds the windows of monitors and no others', () => {
  const at = { x: 1, y: 2, width: 3, height: 4 };
  assert.deepEqual(streamWindows([
    { title: 'Remote Ultra', pid: 1, ...at },
    { title: 'Monitor 12: Second (right, 1024x768) - Mac-1766 (quality lowered: slow network)', pid: 2, ...at },
    { title: 'Mac-1766', pid: 3, ...at },
  ]), [{ monitor: 12, pid: 2, ...at }]);
});

test('target finds the point of the second monitor that a point in a small window shows', () => {
  const window = { x: 100, y: 50, width: 400, height: 330 };
  assert.deepEqual(target(window, 30, { x: 1024, y: 0, width: 1024, height: 768 }, [0.25, 0.5]), { from: { x: 200, y: 230 }, to: { x: 1280, y: 384 } });
});

test('target allows for black bars above and below a wide monitor', () => {
  const window = { x: 100, y: 50, width: 400, height: 330 };
  assert.deepEqual(target(window, 30, { x: 0, y: 0, width: 1600, height: 900 }, [0.5, 0]), { from: { x: 300, y: 118 }, to: { x: 800, y: 0 } });
});

const click = [{ mouse: 'move', x: 1280, y: 383 }, { mouse: 'down', x: 1280, y: 384 }, { mouse: 'up', x: 1280, y: 384 }];
const to = { x: 1280, y: 384 };
const display = { x: 1024, y: 0, width: 1024, height: 768 };

test('one click at the right place and one key have no problems', () => {
  assert.deepEqual(inputProblems({ mouse: click, text: 'a', packets: 2 }, to, display), []);
});

test('a pointer on the other monitor is reported', () => {
  assert.match(inputProblems({ mouse: click, text: 'a', packets: 2 }, { x: 256, y: 384 }, display)[0], /was at 1280,383, not at 256,384/);
});

test('a click beside the target is fine on its monitor and reported on the other one', () => {
  const clickAt = (x) => [click[0], { mouse: 'down', x, y: 424 }, { mouse: 'up', x, y: 424 }];
  assert.deepEqual(inputProblems({ mouse: clickAt(1024), text: 'a', packets: 2 }, to, display), []);
  assert.deepEqual(inputProblems({ mouse: clickAt(1023), text: 'a', packets: 2 }, to, display), ['the host clicked on another monitor, at 1023,424']);
});

test('a second click is reported', () => {
  assert.deepEqual(inputProblems({ mouse: [...click, ...click], text: 'a', packets: 4 }, to, display).length, 2);
});

test('a key that came twice, or not at all, is reported', () => {
  assert.match(inputProblems({ mouse: click, text: 'aa', packets: 2 }, to, display)[0], /typed "aa"/);
  assert.match(inputProblems({ mouse: click, text: '', packets: 2 }, to, display)[0], /typed ""/);
});

test('no input at all is reported', () => {
  assert.equal(inputProblems({ mouse: [], text: '', packets: 0 }, to, display).length, 4);
});
