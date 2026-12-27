import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import { toneProblems, toneReport } from './e2e-microphone.mjs';
import { colorAt, geometry, inputProblems, onItsSide, screenOf, streamWindows, toneFile, withSettings } from './e2e-windows.mjs';

const { name } = JSON.parse(readFileSync(new URL('../packaging/brand.json', import.meta.url), 'utf8'));

test('withSettings replaces what is there and keeps the rest', () => {
  assert.equal(withSettings('[General]\nfps=60\nmdns=false\n\n[hosts]\nsize=1\n', { fps: 30, hostaudio: true }),
    '[General]\nfps=30\nhostaudio=true\nmdns=false\n\n[hosts]\nsize=1\n');
});

test('streamWindows finds the windows of monitors and no others', () => {
  const tree = `     0x600003 "${name}": ("a" "b")  1280x600+1+20  +101+120
        0x800031 "Monitor 1: HEADLESS-1 (primary, 1280x720) - ${name}": ("a" "b")  1280x720+1+20  +320+180
        0xa00031 "Monitor 12: x (left, 1280x720) - ${name} (quality lowered: slow network)": ("a" "b")  1280x720+1+20  +320+180
        0xc00031 "Monitor 3 - Other": ("a" "b")  1280x720+1+20  +320+180`;
  assert.deepEqual(streamWindows(tree), [{ id: '0x800031', monitor: 1 }, { id: '0xa00031', monitor: 12 }]);
});

test('geometry reads a window left of the screen', () => {
  const info = `  Absolute upper-left X:  -5\n  Absolute upper-left Y:  180\n  Relative upper-left X:  1\n  Width: 1280\n  Height: 720\n`;
  assert.deepEqual(geometry(info), { x: -5, y: 180, width: 1280, height: 720 });
});

test('screenOf names the monitor only when it shows the whole window', () => {
  assert.equal(screenOf({ x: 100, y: 0, width: 1280, height: 720 }), 0);
  assert.equal(screenOf({ x: 1920, y: 360, width: 1920, height: 720 }), 1);
  assert.equal(screenOf({ x: 1000, y: 0, width: 1280, height: 720 }), null);
  assert.equal(screenOf({ x: 0, y: 500, width: 1280, height: 720 }), null);
});

test('onItsSide fits the upright monitor into the height of the window', () => {
  const window = { x: 100, y: 50, width: 1280, height: 720 };
  assert.deepEqual(onItsSide(window, [360, 640]), [740, 410]);
  assert.deepEqual(onItsSide(window, [0, 0]), [538, 50]);
});

test('colorAt finds a pixel behind the header and the color table', () => {
  const header = Buffer.alloc(100);
  for (const [index, value] of [[0, 104], [11, 32], [12, 8], [19, 2]]) header.writeUInt32BE(value, index * 4);
  const picture = Buffer.concat([header, Buffer.from('name'), Buffer.alloc(24), Buffer.from('000000000000000000000000c0602000', 'hex')]);
  assert.deepEqual(colorAt(picture, 1, 1), [0x20, 0x60, 0xc0]);
});

test('inputProblems accepts one click in the middle of its monitor and one key', () => {
  const click = [{ down: [162, 89] }, { up: [0, 300] }]; // the pointer may have left when the button goes up
  assert.deepEqual(inputProblems(2, { clicks: { 1: [], 2: click }, buttons: 2, keys: '41/0 -41/0' }), []);
});

test('inputProblems names what went elsewhere, got lost or came twice', () => {
  const click = [{ down: [160, 90] }, { up: [160, 90] }];
  assert.deepEqual(inputProblems(2, { clicks: { 1: click, 2: [] }, buttons: 4, keys: '' }), [
    'the client sent 4 mouse button events for one click',
    'the client sent these keys for one A: none',
    'the click did not arrive in the middle of monitor 2',
    'the click for monitor 2 arrived on the other one',
  ]);
  for (const wrong of [[...click, ...click], [{ down: [190, 90] }, { up: [190, 90] }], [{ down: [160, 90] }]]) {
    assert.equal(inputProblems(1, { clicks: { 1: wrong, 2: [] }, buttons: 2, keys: '41/0 -41/0' }).length, 1);
  }
});

test('toneFile holds the tone that toneReport looks for', () => {
  const file = toneFile();
  assert.deepEqual(toneProblems(toneReport(Array.from({ length: (file.length - 44) / 2 }, (_, i) => file.readInt16LE(44 + i * 2)))), []);
});
