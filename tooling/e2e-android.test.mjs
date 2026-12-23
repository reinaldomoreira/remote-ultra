import assert from 'node:assert/strict';
import { test } from 'node:test';
import { framesShown, isColor, nodes, pixel } from './e2e-android.mjs';

test('nodes gives the text, id and center of each node', () => {
  const xml = '<hierarchy rotation="0"><node index="0" text="" resource-id="a:id/box" bounds="[0,0][720,1280]"><node text="Monitor 1" bounds="[10,20][30,60]" /></node></hierarchy>';
  assert.deepEqual(nodes(xml), [
    { text: '', id: 'a:id/box', x: 360, y: 640 },
    { text: 'Monitor 1', id: '', x: 20, y: 40 },
  ]);
});

test('framesShown counts the busiest layer of the stream and ignores other layers', () => {
  const layer = (name, frames) => `layerName = ${name}\npackageName = \ntotalFrames = ${frames}\ndroppedFrames = 0\n`;
  const game = 'com.limelight/com.limelight.Game';
  assert.equal(framesShown(layer(`${game}#1`, 2) + layer(`SurfaceView[${game}]#2`, 600) + layer('StatusBar', 900)), 600);
});

test('framesShown is 0 without a stream', () => {
  assert.equal(framesShown('statsStart = 1\n'), 0);
});

test('pixel reads the color a quarter into the picture', () => {
  const raw = Buffer.alloc(16 + 4 * 4 * 4);
  raw.writeUInt32LE(4, 0);
  raw.writeUInt32LE(4, 4);
  raw.set([32, 96, 192, 255], 16 + 4 * (4 + 1));
  assert.deepEqual(pixel(raw), [32, 96, 192]);
});

test('pixel has no color for a picture cut short', () => {
  const raw = Buffer.alloc(16);
  raw.writeUInt32LE(4, 0);
  raw.writeUInt32LE(4, 4);
  assert.deepEqual(pixel(raw), [undefined, undefined, undefined]);
});

test('isColor allows the small shift of the video', () => {
  assert.equal(isColor([40, 90, 200], '2060c0'), true);
});

test('isColor refuses another color and a missing one', () => {
  assert.equal(isColor([192, 96, 32], '2060c0'), false);
  assert.equal(isColor([undefined, undefined, undefined], '2060c0'), false);
});
