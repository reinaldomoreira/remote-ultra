import assert from 'node:assert/strict';
import { test } from 'node:test';
import { addressBeside, inLinux, linuxPath } from './wsl.mjs';

test('linuxPath finds the drive under /mnt', () => {
  assert.equal(linuxPath('C:\\Users\\me\\a b.conf'), '/mnt/c/Users/me/a b.conf');
  assert.equal(linuxPath('/usr/bin/sunshine'), '/usr/bin/sunshine');
});

test('addressBeside picks the network of the other side', () => {
  const interfaces = {
    Ethernet: [{ family: 'IPv6', address: 'fe80::1', cidr: 'fe80::1/64' }, { family: 'IPv4', address: '10.1.0.4', cidr: '10.1.0.4/16' }],
    'vEthernet (WSL)': [{ family: 'IPv4', address: '172.20.16.1', cidr: '172.20.16.1/20' }],
  };
  assert.equal(addressBeside('172.20.29.7', interfaces), '172.20.16.1');
  assert.equal(addressBeside('192.168.1.7', interfaces), undefined);
});

test('inLinux hands on only the named variables', () => {
  const [exe, args, { env }] = inLinux('/opt/app', ['--x'], { cwd: 'D:\\t', env: { SDL_AUDIODRIVER: 'dummy' } });
  assert.deepEqual([exe, args], ['wsl', ['--cd', '/mnt/d/t', '--exec', '/opt/app', '--x']]);
  assert.equal(env.SDL_AUDIODRIVER, 'dummy');
  assert.ok(env.WSLENV.endsWith('SDL_AUDIODRIVER'));
});
