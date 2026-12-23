import assert from 'node:assert/strict';
import { test } from 'node:test';
import { alike, isOurs, monitorsOn, pixel } from './e2e-kde.mjs';

test('monitorsOn gives the place and mode of what is on', () => {
  const output = (name, on, x) => ({
    name, ...on, pos: { x, y: 0 }, currentModeId: '2',
    modes: [{ id: '1', size: { width: 1, height: 1 }, refreshRate: 1 }, { id: '2', size: { width: 1280, height: 720 }, refreshRate: 74.9 }],
  });
  assert.deepEqual(
    monitorsOn(JSON.stringify({ outputs: [output('Virtual-1', { enabled: true, priority: 0 }, 0), output('off', { enabled: false, priority: 0 }, 0), output('Virtual-remote-ultra-00', { priority: 1 }, 1024)] })),
    { 'Virtual-1': { x: 0, y: 0, width: 1280, height: 720, hz: 74.9 }, 'Virtual-remote-ultra-00': { x: 1024, y: 0, width: 1280, height: 720, hz: 74.9 } },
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
