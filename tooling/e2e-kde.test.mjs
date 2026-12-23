import assert from 'node:assert/strict';
import { test } from 'node:test';
import { alike, isOurs, monitorsOn, pixel } from './e2e-kde.mjs';

test('monitorsOn gives the place and mode of what is on', () => {
  const screen = (i, name, on, geometry, refresh) => `Screen ${i}:\\n---------\\nName: ${name}\\nEnabled: ${on}\\nGeometry: ${geometry}\\nPhysical size: 0x0mm\\nScale: 1\\nRefresh Rate: ${refresh}\\n`;
  assert.deepEqual(
    monitorsOn(`('KWin\\n\\nScreens\\n=======\\nNumber of Screens: 2\\n\\n${screen(0, 'Virtual-1', 0, '0,0,1024x768', 60000)}${screen(1, 'Virtual-remote-ultra-00', 1, '1024,0,1280x720', 74777)}\\nCompositing\\n',)`),
    { 'Virtual-remote-ultra-00': { x: 1024, y: 0, width: 1280, height: 720, hz: 74.777 } },
  );
});

test('isOurs tells our monitors from the kernel\'s', () => {
  assert.ok(isOurs('Virtual-remote-ultra-0123456789abcdef'));
  assert.ok(!isOurs('Virtual-1'));
});

test('pixel reads the color at a place of an xwd picture', () => {
  const header = Buffer.alloc(100);
  for (const [index, value] of [[0, 100], [11, 32], [12, 8], [19, 1]]) header.writeUInt32BE(value, index * 4);
  const pixels = Buffer.from('000000ff000000ff 000000ff2060c000'.replace(' ', ''), 'hex');
  pixels.writeUInt32LE(0x00c06020, 12);
  assert.equal(pixel(Buffer.concat([header, Buffer.alloc(12), pixels]), 1, 1), 'c06020');
});

test('alike allows what the video changes, not another color', () => {
  assert.ok(alike('2060c0', '2563bb'));
  assert.ok(!alike('2060c0', 'c06020'));
  assert.ok(!alike('2060c0', '000000'));
});
