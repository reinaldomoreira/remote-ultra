import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';

// The one version of host, client and Android app. Windows installers allow 255.255.65535 and phones compare
// major * 1000000 + minor * 1000 + patch (moonlight-android/app/remote_ultra.gradle).
test('the version fits every installer', () => {
  const version = readFileSync(new URL('../moonlight-qt/app/version.txt', import.meta.url), 'utf8').trim();
  assert.match(version, /^(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)$/);
  const [major, minor, patch] = version.split('.').map(Number);
  assert.ok(major <= 255 && minor <= 255 && patch <= 999, version);
});
