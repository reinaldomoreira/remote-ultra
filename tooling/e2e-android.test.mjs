import assert from 'node:assert/strict';
import { test } from 'node:test';
import { buttonHeld, framesShown, gamepadButtons, isColor, nodes, pictureBox, pixel } from './e2e-android.mjs';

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

test('pixel reads the color at a place', () => {
  const raw = Buffer.alloc(16 + 4 * 4 * 4);
  raw.writeUInt32LE(4, 0);
  raw.writeUInt32LE(4, 4);
  raw.set([32, 96, 192, 255], 16 + 4 * (4 * 3 + 2));
  assert.deepEqual(pixel(raw, 2, 3), [32, 96, 192]);
});

test('pictureBox finds the view of the stream', () => {
  const view = (name, box) => `  android.view.View{1a2b VFED..... ........ ${box} #7f0a01 app:id/${name}}\n`;
  assert.deepEqual(pictureBox(view('backgroundTouchView', '0,0-768,1024') + view('surfaceView', '0,296-768,728')), { left: 0, top: 296, width: 768, height: 432 });
});

test('pictureBox is undefined without a stream', () => {
  assert.equal(pictureBox('TASK 1'), undefined);
});

test('gamepadButtons gives the box of each round button in order', () => {
  const view = (name, box) => `  com.limelight.binding.input.virtual_controller.${name}{1a2b V.ED..... ......ID ${box}}\n`;
  assert.deepEqual(gamepadButtons(view('DigitalPad', '33,1021-283,1271') + view('DigitalButton', '-616,855-699,938') + view('DigitalButton', '700,771-783,854')), [[-616, 855, 699, 938], [700, 771, 783, 854]]);
});

const controller = (flags) => `--begin controller packet--\ncontrollerNumber [0]\nactiveGamepadMask [0100]\nbuttonFlags [${flags}]\nleftTrigger [00]\n--end controller packet--\n`;

test('buttonHeld follows the last packet', () => {
  assert.equal(buttonHeld(controller('00000000') + controller('00100000')), true);
  assert.equal(buttonHeld(controller('00100000') + controller('00000000')), false);
});

test('buttonHeld is false before any packet', () => {
  assert.equal(buttonHeld(''), false);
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
