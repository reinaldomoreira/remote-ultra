import assert from 'node:assert/strict';
import { test } from 'node:test';
import { agentScript, allow, localNetworkRefused, missingPermissions, parseFacts, plist, quote, screenProblems, ssh } from './mac.mjs';

test('ssh accepts only user@address, never an option', () => {
  assert.ok(ssh('me@mac.local')[1].includes('me@mac.local'));
  for (const to of [undefined, 'mac.local', '-oProxyCommand=x@y', 'me@-x', 'me@mac.local -v']) assert.throws(() => ssh(to), /user@address/);
});

test('ssh never asks for a password nor trusts an unknown computer', () => {
  const [, args] = ssh('me@mac.local');
  assert.ok(args.includes('BatchMode=yes') && args.includes('StrictHostKeyChecking=yes'));
});

test('quote keeps the text one word of the shell', () => {
  assert.equal(quote("it's $HOME"), `'it'\\''s $HOME'`);
});

test('parseFacts keeps what follows the first equals sign', () => {
  assert.deepEqual(parseFacts('chip=Apple M4\r\nsip=a = b\nnoise\n'), { chip: 'Apple M4', sip: 'a = b' });
});

test('screenProblems accepts an unlocked screen of the same user', () => {
  assert.deepEqual(screenProblems({ user: 'me', atScreen: 'me', locked: '0' }), []);
});

test('screenProblems rejects a Mac where nobody is logged in', () => {
  assert.match(screenProblems({ user: 'me', atScreen: 'root', locked: '0' })[0], /nobody is logged in as me/);
});

test('screenProblems rejects a locked screen', () => {
  assert.match(screenProblems({ user: 'me', atScreen: 'me', locked: '1' })[0], /locked/);
});

test('missingPermissions names what the host needs and can check', () => {
  const permission = { id: 'screen_recording', status: 'denied', required: true, verifiable: true };
  assert.deepEqual(missingPermissions({ permissions: [
    permission,
    { ...permission, id: 'input', required: false },
    { ...permission, id: 'local_network', status: 'on_use', verifiable: false },
    { ...permission, id: 'microphone', status: 'granted' },
  ] }), ['Screen & System Audio Recording']);
});

test('localNetworkRefused tells macOS from another failure to send', () => {
  assert.equal(localNetworkRefused('Warning: sendmsg() failed: 65\n'), true);
  assert.equal(localNetworkRefused('Warning: sendmsg() failed: 55\n'), false);
});

test('allow names the app that macOS lists', () => {
  assert.match(allow('Local Network', '/Users/me/A.app/Contents/Library/LoginItems/A Host.app/Contents/MacOS/Sunshine'), /turn on "A Host" in/);
});

test('plist escapes what XML would read', () => {
  assert.match(plist({ Args: ['a & <b>', true, 8] }), /<key>Args<\/key><array><string>a &amp; &lt;b&gt;<\/string><true\/><integer>8<\/integer><\/array>/);
});

test('agentScript keeps the agent inside the temporary folder', () => {
  const script = agentScript('/tmp/remote-ultra-e2e.x', 'host', '/A.app/Contents/MacOS/a', ['b'], { env: { C: 'd' } });
  assert.ok(script.includes("plist='/tmp/remote-ultra-e2e.x/remote-ultra-e2e.x.host.plist'"));
  assert.ok(script.includes('<key>EnvironmentVariables</key><dict><key>C</key><string>d</string></dict>'));
});
