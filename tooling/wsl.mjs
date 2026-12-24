// The default WSL distribution as a second computer beside this Windows, on WSL's own virtual network.
import { spawnSync } from 'node:child_process';
import { BlockList } from 'node:net';
import { networkInterfaces } from 'node:os';

// A Windows path as Linux sees it. Without 8.3 names, which don't exist there.
export const linuxPath = (path) => path.replace(/^([a-z]):/i, (_, drive) => `/mnt/${drive.toLowerCase()}`).replaceAll('\\', '/');

// The address of this PC in the network of `peer`, from os.networkInterfaces().
export function addressBeside(peer, interfaces) {
  return Object.values(interfaces).flat().find(({ family, address, cidr }) => {
    if (family !== 'IPv4') return false;
    const network = new BlockList();
    network.addSubnet(address, Number(cidr.split('/')[1]));
    return network.check(peer);
  })?.address;
}

export function run(args, options) {
  const { status, stdout, stderr, error } = spawnSync('wsl', args, { encoding: 'utf8', timeout: 60_000, ...options });
  if (status !== 0) throw new Error(`wsl ${args.join(' ')}: ${error ?? (stderr || stdout)}`);
  return stdout?.trim();
}

// `home`: the user's folder in Linux. `share`: the root of Linux as Windows opens it.
export function linuxSide() {
  const [addresses, distribution, home] = run(['--exec', 'sh', '-c', 'hostname -I; echo "$WSL_DISTRO_NAME"; echo "$HOME"']).split(/\r?\n/);
  const address = addresses.split(' ')[0];
  const windowsAddress = addressBeside(address, networkInterfaces());
  if (!windowsAddress || windowsAddress === address) throw new Error(`this PC has no address of its own in the network of ${address}: WSL must use its NAT network`);
  return { address, windowsAddress, home, share: `//wsl.localhost/${distribution}` };
}

// What to spawn instead of a program so that it runs in Linux. The variables named in `env` reach it too.
export function inLinux(exe, args, { cwd, env = {} }) {
  return ['wsl', ['--cd', linuxPath(cwd), '--exec', exe, ...args], {
    env: { ...process.env, ...env, WSLENV: [process.env.WSLENV, ...Object.keys(env)].filter(Boolean).join(':') },
  }];
}

// Ending wsl.exe would leave the Linux programs running. `pattern`: how their command lines begin.
export function kill(pattern, signal = 'SIGTERM') {
  spawnSync('wsl', ['--exec', 'pkill', `-${signal.slice(3)}`, '-f', `^${pattern}`], { timeout: 30_000 });
}
