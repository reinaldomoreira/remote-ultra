import assert from 'node:assert/strict';
import { test } from 'node:test';
import { captureErrors, displays, lostFrames, monitors, pinnedSessions, requestedApps, wrongDisplay } from './e2e-sessions.mjs';

const device = (id, name, x, y) => `  {
    "device_id": "${id}",
    "display_name": "${name.replaceAll('\\', '\\\\')}",
    "friendly_name": "DELL",
    "info": {
      "origin_point": {
        "x": ${x},
        "y": ${y}
      },
      "primary": false
    }
  }`;
const LIST = `Info: Currently available display devices:\n[\n${device('{a}', '\\\\.\\DISPLAY1', 0, 0)},\n${device('{b}', '\\\\.\\DISPLAY2', -2560, 100)}\n]\n`;
const known = { '{a}': { name: '\\\\.\\DISPLAY1', x: 0, y: 0 }, '{b}': { name: '\\\\.\\DISPLAY2', x: -2560, y: 100 } };

test('monitors reads names with commas and skips the other apps', () => {
  const csv = 'Name, ID, HDR Support\n"Desktop",881448767,false,false\n"Monitor 1: DELL (left, 2560x1440)",12,false\n"Monitor 2",34,false\n"Monitor wall",5,false\n';
  assert.deepEqual(monitors(csv), [
    { number: 1, name: 'Monitor 1: DELL (left, 2560x1440)', id: '12' },
    { number: 2, name: 'Monitor 2', id: '34' },
  ]);
});

test('displays reads names and places', () => {
  assert.deepEqual(displays(LIST), known);
});

test('displays skips a device that is not active', () => {
  const inactive = '{ "device_id": "{c}", "display_name": "", "friendly_name": "TV", "info": null },';
  assert.deepEqual(displays(inactive + LIST), known);
});

test('pinnedSessions pairs each session with the first display opened for it', () => {
  const log = 'Offset             : 9x9\nSession pinned to monitor [{b}]\nOffset             : 0x100\nOffset             : 7x7\n'
    + 'Session pinned to monitor [{a}]\nOffset             : 2560x0\n';
  assert.deepEqual(pinnedSessions(log), [{ device: '{b}', x: 0, y: 100 }, { device: '{a}', x: 2560, y: 0 }]);
});

test('wrongDisplay accepts the place counted from the top left display', () => {
  assert.equal(wrongDisplay({ device: '{a}', x: 2560, y: 0 }, known), null);
});

test('wrongDisplay rejects the place of the other display', () => {
  assert.match(wrongDisplay({ device: '{a}', x: 0, y: 100 }, known), /DISPLAY1.*captured the display at 0x100/);
});

test('wrongDisplay rejects a session that opened no display', () => {
  const [session] = pinnedSessions('Session pinned to monitor [{a}]\n');
  assert.match(wrongDisplay(session, known), /NaNxNaN/);
});

test('requestedApps lists launches and resumes only', () => {
  const log = 'DESTINATION :: /serverinfo\nuniqueid -- 1\nDESTINATION :: /launch\nmode -- 1280x720x60\nappid -- 42\n [--] \nDESTINATION :: /resume\nappid -- 43\n';
  assert.deepEqual(requestedApps(log), [{ verb: 'launch', id: '42' }, { verb: 'resume', id: '43' }]);
});

test('captureErrors finds a refused duplication', () => {
  assert.equal(captureErrors('Error: DuplicateOutput Failed [0x887A0022]\nWarning: DuplicateOutput1 Failed [0x1]\nInfo: ok').length, 2);
});

test('lostFrames adds up single and repeated losses', () => {
  assert.equal(lostFrames('Network dropped 1 frame (frame 5)\nNetwork dropped 3 frames (frames 6 to 8)\nNetwork dropped audio data (expected 1)'), 4);
});
