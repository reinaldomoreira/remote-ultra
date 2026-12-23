import assert from 'node:assert/strict';
import { test } from 'node:test';
import { events, received, touchscreen, windowBox } from './e2e-android-gestures.mjs';

const device = (event, name, axes) => `add device ${event}: /dev/input/event${event}
  name:     "${name}"
  events:
    KEY (0001): 014a
    ABS (0003): ${axes.map(([axis, max]) => `${axis}  : value 0, min 0, max ${max}, fuzz 0, flat 0, resolution 0`).join('\n                ')}
  input props:
    INPUT_PROP_DIRECT
`;

test('touchscreen takes the one of the first display', () => {
  const axes = [['002f', 9], ['0035', 32767], ['0036', 32767], ['003a', 1024]];
  const text = device(3, 'virtio_input_multi_touch_2', axes) + device(2, 'virtio_input_multi_touch_1', axes) + device(1, 'keys', [['0000', 5]]);
  assert.deepEqual(touchscreen(text), { path: '/dev/input/event2', name: 'virtio_input_multi_touch_1', max: { 0x2f: 9, 0x35: 32767, 0x36: 32767, 0x3a: 1024 } });
});

const read = (buffer) => Array.from({ length: buffer.length / 24 }, (_, i) => [buffer.readUInt16LE(24 * i + 16), buffer.readUInt16LE(24 * i + 18), buffer.readInt32LE(24 * i + 20)]);

test('events turns a tap on a turned screen into coordinates of the panel', () => {
  const [down, up] = events([[[100, 0]], [null]], { max: { 0x35: 1000, 0x36: 1000 } }, { width: 200, height: 100, rotation: 1 });
  assert.deepEqual(read(down), [[3, 0x2f, 0], [3, 0x39, 100], [3, 0x35, 1000], [3, 0x36, 500], [1, 0x14a, 1], [0, 0, 0]]);
  assert.deepEqual(read(up), [[3, 0x2f, 0], [3, 0x39, -1], [1, 0x14a, 0], [0, 0, 0]]);
});

test('events keeps the touch while another finger stays down', () => {
  const frames = events([[[1, 1], [2, 2]], [null, [2, 2]]], { max: { 0x35: 10, 0x36: 10 } }, { width: 10, height: 10, rotation: 0 });
  assert.equal(read(frames[1]).some(([type]) => type === 1), false);
});

test('windowBox finds the window and ignores the pointer', () => {
  const [width, height] = [100, 50];
  const raw = Buffer.alloc(16 + 4 * width * height);
  raw.writeUInt32LE(width, 0);
  raw.writeUInt32LE(height, 4);
  const paint = (x, y) => raw.fill(255, 16 + 4 * (width * y + x), 16 + 4 * (width * y + x) + 3);
  for (let y = 20; y < 40; y++) for (let x = 30; x < 70; x++) paint(x, y);
  paint(80, 45);
  assert.deepEqual(windowBox(raw), { left: 30, top: 20, width: 40, height: 20 });
});

test('received reads what wev printed', () => {
  const log = `[14:      wl_pointer] enter: serial: 1; surface: 3, x, y: 1.000000, 2.000000
[14:      wl_pointer] motion: time: 1; x, y: 10.500000, 20.000000
[14:      wl_pointer] button: serial: 4; time: 2; button: 272 (left), state: 1 (pressed)
[14:      wl_pointer] button: serial: 5; time: 3; button: 272 (left), state: 0 (released)
[14:      wl_pointer] axis: time: 4; axis: 0 (vertical), value: -15.000000
[14:      wl_pointer] axis: time: 5; axis: 0 (vertical), value: -1.500000
`;
  assert.deepEqual(received(log), { buttons: '+272 -272', at: { x: 10.5, y: 20 }, vertical: -16.5, horizontal: 0 });
});
