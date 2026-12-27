import assert from 'node:assert/strict';
import { test } from 'node:test';
import { crashedAtStart, exitReason, hitsKeyBug, hostProblems, hostReport, identity, networkProblems, problems, recordProblems, settingsFile, stream, videoStats } from './e2e-stream.mjs';

const LOG = `00:00:15 - SDL Info (0):
Global video stats
------------------
Incoming frame rate from network: 60.42 FPS
Decoding frame rate: 60.42 FPS
Rendering frame rate: 59.09 FPS
Host processing latency min/max/average: 1.0/9.9/3.3 ms
Frames dropped by your network connection: 0.50%
Frames dropped due to network jitter: 0.10%
Average network latency: 1 ms (variance: 0 ms)
Average decoding time: 1.84 ms
Average frame queue delay: 0.12 ms
Average rendering time (including monitor V-sync latency): 0.71 ms
`;
const GOOD = { decodedFps: 60.42, renderedFps: 59.09, networkDropPercent: 0.5, hostMs: 3.3, decodeMs: 1.84, queueMs: 0.12, renderMs: 0.71 };

test('videoStats reads the numbers of the final block', () => {
  assert.deepEqual(videoStats(LOG), GOOD);
});

test('videoStats returns null for a stream that never showed a frame', () => {
  assert.equal(videoStats('V-sync disabled'), null);
});

test('settingsFile follows the name and, on macOS, the id backwards', () => {
  const brand = { name: 'Our App', id: 'io.example.ourapp' };
  assert.equal(settingsFile(brand, 'win32'), 'Our App/Our App.ini');
  assert.equal(settingsFile(brand, 'darwin'), 'ourapp.example.io/Our App.ini');
  assert.equal(settingsFile(null, 'linux'), 'Moonlight Game Streaming Project/Moonlight.ini');
  assert.equal(settingsFile(null, 'darwin'), 'moonlight-stream.com/Moonlight.ini');
});

test('identity ignores the order and the other settings', () => {
  assert.equal(identity('[General]\nwidth=1\nkey=K\ncertificate=C\n'), identity('certificate=C\nkey=K\n'));
  assert.notEqual(identity('certificate=C\nkey=K\n'), identity('certificate=C\nkey=L\n'));
  assert.equal(identity('[hosts]\n1\\srvcert=S\n'), '');
});

test('problems accepts a healthy stream', () => {
  assert.deepEqual(problems(GOOD), []);
});

test('problems rejects a client without statistics', () => {
  assert.equal(problems(null).length, 1);
});

test('problems rejects a stalled stream', () => {
  assert.equal(problems({ ...GOOD, decodedFps: 1, renderedFps: 0 }).length, 2);
});

test('problems rejects a stream that loses frames', () => {
  assert.equal(problems({ ...GOOD, networkDropPercent: 12 }).length, 1);
});

test('problems accepts lost frames on a bad network', () => {
  assert.deepEqual(problems({ ...GOOD, networkDropPercent: 12 }, { badNetwork: true }), []);
});

test('problems rejects a loss it could not read', () => {
  assert.equal(problems(videoStats(LOG.replace('0.50%', 'nan%'))).length, 1);
});

const HOST_LOG = `Info: Creating encoder [h264_amf]
Info: Creating encoder [av1_amf]
Verbose: Sent Frame seq [1] pts [10] shards [4/20%] Dupe Key
Verbose: Sent Frame seq [2] pts [20] shards [4/20%]
`;
const HOST = { encoderFound: true, encoder: 'av1_amf', sent: 2, captured: 1, encrypted: false, bitrates: [] };
const ASKED = { codec: 'AV1', software: false };

test('hostReport reads the last encoder and tells new images from repeated ones', () => {
  assert.deepEqual(hostReport(HOST_LOG), HOST);
});

const LINK = { conditions: { kbps: 25_000 }, changes: [{ after: 5000, kbps: 8000 }] };
const RUN = { bitrates: [], bitrateKbps: 20_000, seconds: 20 };

test('networkProblems rejects a host that never adapted to a slower link', () => {
  assert.equal(networkProblems(LINK, RUN).length, 1);
});

test('networkProblems accepts a host that lowered its bitrate', () => {
  assert.deepEqual(networkProblems(LINK, { ...RUN, bitrates: [15_000] }), []);
});

test('networkProblems expects nothing on a link that is fast enough', () => {
  assert.deepEqual(networkProblems({ conditions: { kbps: undefined }, changes: [] }, RUN), []);
});

test('networkProblems expects nothing of a limit that came too late', () => {
  assert.deepEqual(networkProblems(LINK, { ...RUN, seconds: 14 }), []);
});

const RECORD = { path: 'local', success: true, firstFrameMs: 900 };
const FAILED = { path: 'local', success: false, stage: 'RTSP handshake', error: 5 };
const lines = (...records) => records.map((record) => `${JSON.stringify(record)}\n`).join('');

test('recordProblems judges the last stream', () => {
  assert.deepEqual(recordProblems(lines(FAILED, RECORD)), []);
  assert.equal(recordProblems(lines(RECORD, FAILED)).length, 1);
});

test('recordProblems rejects a success without its time', () => {
  assert.equal(recordProblems(lines({ ...RECORD, firstFrameMs: undefined })).length, 1);
});

test('recordProblems rejects a computer that was not reachable', () => {
  assert.equal(recordProblems(lines({ ...RECORD, path: 'unreachable' })).length, 1);
});

test('hostReport lists the bitrates the host changed to', () => {
  const log = 'Debug: Adaptive bitrate: 15000 kbps, round trip 3 ms\nDebug: Adaptive bitrate: 7200 kbps, round trip 150 ms\n';
  assert.deepEqual(hostReport(log).bitrates, [15000, 7200]);
});

test('hostReport tells an encrypted stream', () => {
  assert.equal(hostReport(`Info: Video encryption enabled\n${HOST_LOG}`).encrypted, true);
});

test('hostProblems accepts the encoder that was asked for', () => {
  assert.deepEqual(hostProblems(HOST, 60, ASKED), []);
});

test('hostProblems rejects another codec', () => {
  assert.equal(hostProblems({ ...HOST, encoder: 'h264_amf' }, 60, ASKED).length, 1);
});

test('hostProblems rejects a fallback from GPU to software', () => {
  assert.equal(hostProblems({ ...HOST, encoder: 'libsvtav1' }, 60, ASKED).length, 1);
});

test('hostProblems rejects a host that replaced the encoder asked for', () => {
  const log = `Error: Couldn't find any working encoder matching [nvenc]\n${HOST_LOG}`;
  assert.equal(hostProblems(hostReport(log), 60, ASKED).length, 1);
});

test('hostProblems rejects a host that never captured the screen', () => {
  assert.equal(hostProblems({ ...HOST, captured: 0 }, 60, ASKED).length, 1);
});

test('hostProblems accepts a host that cannot tell what it captured', () => {
  assert.deepEqual(hostProblems({ ...HOST, captured: 0 }, 60, { ...ASKED, captureUnknown: true }), []);
});

test('hostProblems rejects a frozen stream', () => {
  assert.equal(hostProblems(HOST, 0, ASKED).length, 1);
});

test('hitsKeyBug recognizes a pairing key with a zero byte', () => {
  assert.equal(hitsKeyBug('Debug: salt -- 2104c8cef2027dfa529b17b9bc9d8aa0', '4321'), true);
});

test('hitsKeyBug rejects a pairing key without a zero byte', () => {
  assert.equal(hitsKeyBug('Debug: salt -- ddde357dc407102e9fd5e28e8207f81f', '4321'), false);
});

test('hitsKeyBug judges the last pairing in the log', () => {
  assert.equal(hitsKeyBug('salt -- 2104c8cef2027dfa529b17b9bc9d8aa0\nsalt -- ddde357dc407102e9fd5e28e8207f81f', '4321'), false);
});

test('crashedAtStart recognizes a crash before the host answers', () => {
  assert.equal(crashedAtStart('SIGSEGV', "Info: config: 'min_log_level' = verbose"), true);
});

test('crashedAtStart rejects a crash of a host that answered', () => {
  assert.equal(crashedAtStart('SIGSEGV', 'Info: Configuration UI available at [https://localhost:47990]'), false);
});

test('crashedAtStart rejects any other end', () => {
  assert.equal(crashedAtStart(null, ''), false);
});

test('exitReason shows a Windows crash as a hexadecimal code', () => {
  assert.equal(exitReason(3221225477, null), 'code 0xc0000005');
});

test('exitReason names the signal that ended a program', () => {
  assert.equal(exitReason(null, 'SIGSEGV'), 'SIGSEGV');
});

// Node in the place of the host: setting the login works, running does `script`
async function runningHost(script, options, message) {
  const before = process.env.NODE_OPTIONS;
  process.env.NODE_OPTIONS = `--import=data:text/javascript,process.argv.includes('--creds')&&process.exit(0);${script}`;
  try {
    await assert.rejects(stream({ host: process.execPath, run: () => {}, ...options }), { message });
  } finally {
    if (before === undefined) delete process.env.NODE_OPTIONS;
    else process.env.NODE_OPTIONS = before;
  }
}

test('stream reports the exit code of a host that stops before it answers', () => runningHost('process.exit(7)', {}, 'the host stopped with code 7'));

// Crashes at the first start, stops with code 7 at the second
const CRASH_ONCE = "try{process.getBuiltinModule('fs').mkdirSync(process.argv[1]+'.started')}catch{process.exit(7)};process.kill(process.pid,'SIGSEGV')";
const linuxOnly = { skip: process.platform !== 'linux' };

test('stream starts a stock host again that crashed at its start', linuxOnly, () => runningHost(CRASH_ONCE, { stockHost: true }, 'the host stopped with code 7'));

test('stream reports a crash of our host at its start', linuxOnly, () => runningHost(CRASH_ONCE, {}, 'the host stopped with SIGSEGV'));
