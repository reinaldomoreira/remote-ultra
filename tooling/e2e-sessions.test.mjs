import assert from 'node:assert/strict';
import { test } from 'node:test';
import {
  captureErrors, captures, displays, joinProblems, joinReport, lostFrames, monitors, pinnedSessions, requestedApps, virtualProblems, wrongDisplay,
} from './e2e-sessions.mjs';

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

const sent = (second, seq, shards, flags = '') => `[2026-12-23 04:56:${second.toFixed(3).padStart(6, '0')}]: Verbose: Sent Frame seq [${seq}] pts [1] shards [${shards}/20%]${flags}\n`;
const still = sent(1, 1, 2, ' Key') + sent(1.1, 2, 60) + sent(9, 100, 1, ' Dupe');

test('joinReport finds the picture of the guest between the frames of the first client', () => {
  const after = sent(9.5, 101, 1, ' Dupe') + sent(9.6, 1, 2, ' Dupe Key') + sent(10, 102, 1, ' Dupe') + sent(10.1, 2, 50, ' Dupe');
  const report = joinReport(still, after);
  assert.deepEqual(report, { screenPackets: 60, guestPackets: 50, pictureAfterSeconds: 0.5, moved: 0, longestBreakSeconds: 0.5 });
  assert.deepEqual(joinProblems(report), []);
});

test('joinProblems reports a guest that only got black', () => {
  const after = sent(9.5, 101, 1, ' Dupe') + sent(9.6, 1, 2, ' Dupe Key') + sent(10, 2, 1, ' Dupe');
  assert.deepEqual(joinProblems(joinReport(still, after)), ['the guest never got the picture of the still screen']);
});

test('joinProblems rejects a screen that moved before the guest had its picture', () => {
  const after = sent(9.5, 101, 5) + sent(9.6, 1, 60) + sent(9.7, 102, 5);
  assert.match(joinProblems(joinReport(still, after)).join(), /^the screen moved 2 times/);
});

test('joinProblems rejects a new picture that the guest got before the first client', () => {
  const after = sent(9.5, 101, 1, ' Dupe') + sent(9.6, 1, 2, ' Dupe Key') + sent(10, 2, 60) + sent(10.001, 102, 60);
  assert.match(joinProblems(joinReport(still, after)).join(), /^the screen moved 1 times/);
});

test('joinProblems reports a break of the first client', () => {
  const after = sent(9.5, 1, 60, ' Dupe') + sent(11.5, 101, 1, ' Dupe');
  assert.deepEqual(joinProblems(joinReport(still, after)), ['the first client had a break of 2.5 s']);
});

const real = { monitor: 'MONITOR\\MSH062E\\{4d36}\\0001', x: -1024, y: 0, width: 1024, height: 768, hz: 64 };
const added = { monitor: 'MONITOR\\MTT1337\\{4d36}\\0002', x: 0, y: 0, width: 1920, height: 1080, hz: 60 };
const asked = { width: 1920, height: 1080, hz: 60 };

test('captures reads size and place', () => {
  const log = 'Capture size       : 1024x768\nOffset             : 0x0\nVirtual Desktop    : 1x1\nCapture size       : 1920x1080\r\nOffset             : 1024x0\r\n';
  assert.deepEqual(captures(log), [{ width: 1024, height: 768, x: 0, y: 0 }, { width: 1920, height: 1080, x: 1024, y: 0 }]);
});

const captured = (...places) => places.map(([size, offset]) => `Capture size : ${size}\nOffset : ${offset}\n`).join('');
const own = captured(['1920x1080', '1024x0']);
const session = 'Session pinned to monitor [{b}]\n';

test('virtualProblems accepts the monitor asked for when the host captured it', () => {
  assert.deepEqual(virtualProblems([asked], [real, added], session + own), []);
});

test('virtualProblems rejects another refresh rate', () => {
  assert.match(virtualProblems([{ ...asked, hz: 120 }], [real, added], session + own)[0], /asked for 1920x1080@120, Windows has 1920x1080@60/);
});

test('virtualProblems rejects a screen that is not virtual', () => {
  assert.match(virtualProblems([asked], [{ ...real, ...asked }], '')[0], /no virtual monitor/);
});

test('virtualProblems rejects a session that captured another screen, whatever the encoder tests captured before', () => {
  assert.match(virtualProblems([asked], [real, added], own + session + captured(['1024x768', '0x0']))[0], /never captured the virtual monitor of 1920x1080 at 1024x0/);
});

test('virtualProblems rejects another client whose monitor is not captured again', () => {
  const second = { ...added, x: 1920, width: 1600, height: 900 };
  const both = [asked, { width: 1600, height: 900, hz: 60 }];
  const log = session + captured(['1600x900', '2944x0']);
  assert.deepEqual(virtualProblems(both, [real, added, second], own + log), []);
  assert.match(virtualProblems(both, [real, added, second], log)[0], /never captured the virtual monitor of 1920x1080 at 1024x0/);
});
