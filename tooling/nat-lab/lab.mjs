// The inside of the NAT lab: run.sh starts it in a container without a network.
// Every row builds its own small internet out of network namespaces, all with the same addresses:
//
//   client (9.9.1.2) --- [carrier] --- router --- host (192.168.1.10) and another computer (192.168.1.20)
//
// The rows named tunnel-* put a second router and a computer behind it on the other side. "client" is then the internet
// between the two, with a STUN server:
//
//   away (192.168.2.10) --- router2 (9.9.3.2) --- client (9.9.1.2) --- [carrier] --- router --- host
//
// In those rows TunnelLabTest plays both ends of a direct connection and they swap what they know through files.
//
// In the others the host is NatLabTest in test_sunshine, which runs the real mapping code. A row passes when the host reports what it
// should, the client reaches exactly the ports it should, and the host leaves nothing open on the router at the end.
import { execFile, execFileSync, spawn } from 'node:child_process';
import dgram from 'node:dgram';
import { randomBytes } from 'node:crypto';
import { existsSync, mkdirSync, openSync, readFileSync, renameSync, writeFileSync } from 'node:fs';
import net from 'node:net';
import { isDeepStrictEqual, promisify } from 'node:util';

const CLIENT = '9.9.1.2';
const ROUTER = '9.9.1.1'; // not a documentation address: miniupnpd takes those for private ones
const NEW_ROUTER = '9.9.1.3';
const HOST = '192.168.1.10';
const OTHER = '192.168.1.20';
const HOST_V6 = '2001:db8:2::10';
const AWAY = '192.168.2.10';
const STUN = [CLIENT, '2001:db8:1::2'];
const STRANGER = '9.9.1.9';
const VPN_HOST = '10.66.0.10';

const TCP = [47984, 47989, 48010];
const UDP = [47998, 47999, 48000];
const WEB_UI = 47990; // the host never asks a router to open it

const TEST_PROGRAM = (filter) => ['/libs/ld-linux-x86-64.so.2', '--library-path', '/libs', '/test_sunshine', `--gtest_filter=${filter}`];
const CHANGES = 'random,fully-random'; // masquerade that takes another port for each destination

const PUNCH = process.argv.includes('--punch');

const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

async function until(what, seconds, check) {
  const deadline = Date.now() + seconds * 1000;
  while (!(await check())) {
    if (Date.now() > deadline) throw new Error(`gave up after ${seconds} s: ${typeof what === 'function' ? what() : what}`);
    await sleep(100);
  }
}

// --- The parts that run inside a namespace, each as its own process ---

// Resolves to the answer of a port, 'closed' when something said so, or 'silent'.
function knock(udp, address, port, data = '?') {
  return new Promise((resolve) => {
    const socket = udp ? dgram.createSocket(net.isIPv6(address) ? 'udp6' : 'udp4') : net.connect(port, address);
    const timer = setTimeout(() => done('silent'), 3000);
    const done = (result) => {
      clearTimeout(timer);
      if (udp) socket.close();
      else socket.destroy();
      resolve(result);
    };
    socket.once('error', () => done('closed'));
    socket.once(udp ? 'message' : 'data', (data) => done(String(data)));
    if (udp) socket.connect(port, address, () => socket.send(data));
    else socket.once('end', () => done('silent'));
  });
}

function addressBytes(address) {
  if (net.isIPv4(address)) return address.split('.').map(Number);
  const [left, right] = address.split('::').map((half) => (half ? half.split(':') : []));
  const groups = right ? [...left, ...Array(8 - left.length - right.length).fill('0'), ...right] : left;
  return groups.flatMap((group) => [parseInt(group, 16) >> 8, parseInt(group, 16) & 255]);
}

const parts = {
  async probe(address) {
    const ports = [...[...TCP, WEB_UI].map((port) => ['TCP', port]), ...UDP.map((port) => ['UDP', port])];
    const results = await Promise.all(ports.map(async ([proto, port]) => [`${proto} ${port}`, await knock(proto === 'UDP', address, port)]));
    console.log(JSON.stringify(Object.fromEntries(results)));
  },
  // Tells each sender the port it seems to come from. With an address, it first sends something unexpected there.
  mirror(address, unexpected) {
    for (const port of [5001, 5002]) {
      const socket = dgram.createSocket('udp4');
      socket.on('message', (_, from) => socket.send(String(from.port), from.port, from.address));
      socket.bind(port, CLIENT, () => address && socket.send('unexpected', Number(unexpected), address));
    }
  },
  // The port that the mirror sees for a socket on this one
  async seen(port) {
    const socket = dgram.createSocket('udp4');
    let seen;
    socket.on('message', (data) => (seen = String(data)));
    socket.bind(Number(port));
    await until('the mirror answers', 10, () => {
      if (!seen) socket.send('?', 5001, CLIENT);
      return seen;
    });
    socket.close();
    console.log(seen);
  },
  // Answers binding requests (RFC 8489) with the address that the sender seems to have
  stun() {
    for (const own of STUN) {
      const socket = dgram.createSocket(net.isIPv6(own) ? 'udp6' : 'udp4');
      socket.on('message', (request, from) => {
        if (request.length < 20 || request.readUInt16BE(0) !== 1 || request.readUInt32BE(4) !== 0x2112a442) return;
        const address = addressBytes(from.address).map((byte, i) => byte ^ request[4 + i]);
        const attribute = Buffer.from([0, 0x20, 0, 4 + address.length, 0, address.length === 4 ? 1 : 2, (from.port >> 8) ^ 0x21, (from.port & 255) ^ 0x12, ...address]);
        const answer = Buffer.concat([request.subarray(0, 20), attribute]);
        answer.writeUInt16BE(0x0101, 0);
        answer.writeUInt16BE(attribute.length, 2);
        socket.send(answer, from.port, from.address);
      });
      socket.bind(3478, own);
    }
  },
  // Sends what a stranger could to one port and prints the answer: something random and something shaped like a probe
  async stranger(address, port) {
    const answers = await Promise.all([Buffer.from('?'), Buffer.concat([Buffer.from([0x15, 0, 0, 0, 0, 0, 0, 0, 0, 1]), Buffer.alloc(17)])].map(
      (data) => knock(true, address, Number(port), data)));
    console.log(answers.join(' '));
  },
  // The ports that two destinations see for one socket
  async ports() {
    const socket = dgram.createSocket('udp4');
    const seen = {};
    socket.on('message', (data, from) => (seen[from.port] = String(data)));
    await until('the mirror answers', 10, () => {
      for (const port of [5001, 5002]) if (!seen[port]) socket.send('?', port, CLIENT);
      return Object.keys(seen).length === 2;
    });
    socket.close();
    console.log(JSON.stringify(Object.values(seen)));
  },
  // The stand-in of --punch: the same files as TunnelLabTest, without encryption
  async punch(role) {
    const folder = process.env.REMOTE_ULTRA_TEST_TUNNEL_LAB;
    const read = (file) => existsSync(`${folder}/${file}`) && JSON.parse(readFileSync(`${folder}/${file}`, 'utf8') || 'null');
    const write = (file, value) => {
      writeFileSync(`${folder}/${file}.new`, JSON.stringify(value));
      renameSync(`${folder}/${file}.new`, `${folder}/${file}`);
    };
    const sockets = { 4: dgram.createSocket('udp4'), 6: dgram.createSocket('udp6') };
    const send = (text, { ip, port }) => sockets[net.isIP(ip)].send(text, port, ip, () => {}); // no route is no answer
    const candidates = [];
    let peer;
    let answered = 0;
    for (const [family, socket] of Object.entries(sockets)) {
      socket.on('message', (data, from) => {
        const text = String(data);
        const sender = { ip: from.address, port: from.port };
        if (data.length > 20 && data.readUInt16BE(0) === 0x0101) {
          const bytes = data.subarray(28).map((byte, i) => byte ^ data[4 + i]);
          const ip = family === '4' ? bytes.join('.') : bytes.toString('hex').match(/.{4}/g).map((group) => group.replace(/^0{1,3}/, '')).join(':');
          if (!candidates.some((one) => one.ip === ip)) candidates.push({ ip, port: data.readUInt16BE(26) ^ 0x2112 });
        } else if (text === 'probe') send('seen', sender);
        else if (text === 'seen') {
          if (role === 'client') peer ??= sender;
          if (role === 'client' && isDeepStrictEqual(peer, sender)) send('chosen', sender);
        } else if (text === 'chosen') peer ??= sender;
        else if (text.startsWith('data') && isDeepStrictEqual(peer, sender)) {
          if (role === 'host') send(text, sender);
          else answered += text.startsWith('data ');
        }
      });
      await new Promise((resolve) => socket.bind(0, resolve));
    }
    const request = Buffer.from([0, 1, 0, 0, 0x21, 0x12, 0xa4, 0x42, ...randomBytes(12)]);
    for (let i = 0; i < 5; i++) {
      for (const ip of STUN) send(request, { ip, port: 3478 });
      await sleep(200);
    }
    write(`${role}.candidates`, candidates);
    const other = role === 'host' ? 'client' : 'host';
    await until('the other end has candidates', 20, () => read(`${other}.candidates`));
    for (let i = 0; i < 50 && !peer; i++) {
      for (const one of read(`${other}.candidates`)) send('probe', one);
      await sleep(200);
    }
    write(`${role}.json`, { state: peer ? 'open' : 'ended', end: peer ? 'none' : 'no_path', candidates, peer });
    const alive = setInterval(() => peer && send('alive', peer), 5000);
    for (let move = 1; !existsSync(`${folder}/stop`); await sleep(50)) {
      if (role !== 'client' || !existsSync(`${folder}/move-${move}`)) continue;
      answered = 0;
      await until('an answer', 20, () => answered || void send('data !', peer));
      await sleep(500);
      answered = 0;
      for (let sent = 0; sent < 1000; sent++) {
        send(`data ${'.'.repeat(1019)}`, peer);
        if (sent % 20 === 19) await until('answers', 10, () => answered > sent - 20);
      }
      await until('all answers', 10, () => answered === 1000);
      write(`moved-${move++}.json`, { stream: 1_048_576, datagrams: answered }); // it has no streams
    }
    clearInterval(alive);
    for (const socket of Object.values(sockets)) socket.close();
  },
  other() {
    net.createServer((socket) => socket.end('other')).listen(TCP[1], OTHER);
  },
};

// --- One row ---

class Lab {
  constructor(name) {
    this.name = name;
    this.folder = `/tmp/lab/${name}`;
    this.processes = [];
    mkdirSync(this.folder, { recursive: true });
  }

  // Runs shell commands in a namespace and returns what they print
  run(space, script) {
    return execFileSync('ip', ['netns', 'exec', `${this.name}-${space}`, 'sh', '-ec', script], { encoding: 'utf8', timeout: 60_000, stdio: ['ignore', 'pipe', 'pipe'] });
  }

  start(space, log, command, env = {}, cwd = this.folder) {
    const output = openSync(`${this.folder}/${log}.log`, 'a');
    const child = spawn('ip', ['netns', 'exec', `${this.name}-${space}`, ...command], { cwd, env: { ...process.env, ...env }, stdio: ['ignore', output, output] });
    child.ended = new Promise((resolve) => child.on('close', (code, signal) => resolve(code ?? signal)));
    this.processes.push(child);
    return child;
  }

  space(name) {
    execFileSync('ip', ['netns', 'add', `${this.name}-${name}`]);
    this.run(name, `
      ip link set lo up
      cd /proc/sys/net
      echo 0 > ipv6/conf/all/accept_dad; echo 0 > ipv6/conf/default/accept_dad # addresses work at once
      echo 0 > ipv4/icmp_ratelimit; echo 0 > ipv6/icmp/ratelimit # every closed port says so`);
  }

  cable(a, nameA, b, nameB) {
    this.run(a, `ip link add ${nameA} type veth peer name ${nameB} netns ${this.name}-${b}; ip link set ${nameA} up`);
    this.run(b, `ip link set ${nameB} up`);
  }

  forward(space) {
    this.run(space, 'echo 1 > /proc/sys/net/ipv4/ip_forward; echo 1 > /proc/sys/net/ipv6/conf/all/forwarding');
  }

  // nat: null for none, or the options of masquerade. ipv6: 'accept' or 'reject' for what comes from outside.
  build({ nat = 'persistent', ipv6 = 'reject', carrier = false } = {}) {
    this.wan = carrier ? '100.64.0.2' : ROUTER;
    for (const space of ['client', 'router', 'host', 'other']) this.space(space);
    this.cable('router', 'lan1', 'host', 'eth0');
    this.cable('router', 'lan2', 'other', 'eth0');
    this.run('router', `
      ip link add lan type bridge; ip link set lan1 master lan; ip link set lan2 master lan; ip link set lan up
      ip addr add 192.168.1.1/24 dev lan; ip addr add 2001:db8:2::1/64 dev lan; ip addr add fe80::1/64 dev lan`);
    this.forward('router');
    this.run('host', `
      echo 2 > /proc/sys/net/ipv6/conf/eth0/use_tempaddr
      ip addr add ${nat === null ? '9.9.2.10' : HOST}/24 dev eth0
      ip addr add ${HOST_V6}/64 dev eth0 mngtmpaddr # with a temporary address beside it, as desktops have
      ip route add default via ${nat === null ? '9.9.2.1' : '192.168.1.1'}
      ip route add default via fe80::1 dev eth0`);
    this.run('other', `ip addr add ${OTHER}/24 dev eth0; ip route add default via 192.168.1.1`);

    if (carrier) {
      this.space('carrier');
      this.cable('client', 'eth0', 'carrier', 'wan');
      this.cable('carrier', 'lan', 'router', 'wan');
      this.forward('carrier');
      this.run('carrier', `
        ip addr add ${ROUTER}/24 dev wan; ip addr add 100.64.0.1/24 dev lan
        ip addr add 2001:db8:1::1/64 dev wan; ip addr add 2001:db8:3::1/64 dev lan
        ip route add 2001:db8:2::/64 via 2001:db8:3::2
        nft 'table ip nat { chain postrouting { type nat hook postrouting priority 100; oifname "wan" masquerade; }; }'`);
      this.run('router', `
        ip addr add ${this.wan}/24 dev wan; ip route add default via 100.64.0.1
        ip addr add 2001:db8:3::2/64 dev wan; ip route add default via 2001:db8:3::1`);
    } else {
      this.cable('client', 'eth0', 'router', 'wan');
      this.run('router', `
        ip addr add ${this.wan}/24 dev wan; ip addr add 2001:db8:1::1/64 dev wan
        ip route add default via ${CLIENT}; ip route add default via 2001:db8:1::2`);
    }
    this.run('client', `
      ip addr add ${CLIENT}/24 dev eth0; ip addr add 2001:db8:1::2/64 dev eth0
      ip route add default via 2001:db8:1::1`);

    // The chains without rules are miniupnpd's
    this.rules = `
      flush ruleset
      table inet filter {
        chain miniupnpd { }
        chain prerouting_miniupnpd { }
        chain postrouting_miniupnpd { }
        chain forward {
          type filter hook forward priority 0; policy accept;
          iifname "lan" accept
          ct state established,related accept
          jump miniupnpd
          meta nfproto ipv6 ${ipv6}
          ${nat === null ? '' : 'reject'}
        }
        chain prerouting { type nat hook prerouting priority -100; jump prerouting_miniupnpd; }
        chain postrouting {
          type nat hook postrouting priority 100; jump postrouting_miniupnpd;
          ${nat === null ? '' : `meta nfproto ipv4 oifname "wan" masquerade ${nat}`}
        }
      }`;
    this.loadRules();
    if (nat === null) {
      this.run('router', 'ip addr add 9.9.2.1/24 dev lan');
      this.run('client', `ip route add 9.9.2.0/24 via ${ROUTER}`);
    }
  }

  loadRules() {
    writeFileSync(`${this.folder}/rules.nft`, this.rules);
    this.run('router', `nft -f ${this.folder}/rules.nft`);
  }

  // Starts the software of the router that opens ports
  async openRouter(options) {
    const settings = { ext_ifname: 'wan', listening_ip: 'lan', enable_upnp: 'no', enable_pcp_pmp: 'no', secure_mode: 'yes', ...options };
    const lines = Object.entries(settings).map(([key, value]) => `${key}=${value}`);
    writeFileSync(`${this.folder}/miniupnpd.conf`, [...lines, 'allow 1024-65535 192.168.1.0/24 1024-65535', 'deny 0-65535 0.0.0.0/0 0-65535', ''].join('\n'));
    this.router = this.start('router', 'router', ['miniupnpd', '-d', '-f', `${this.folder}/miniupnpd.conf`, '-P', `${this.folder}/miniupnpd.pid`]);
    const ports = [settings.enable_upnp === 'yes' && 1900, settings.enable_pcp_pmp === 'yes' && 5351].filter(Boolean);
    await until('the router listens', 10, () => {
      const sockets = this.run('router', 'ss -Hlun');
      return ports.every((port) => sockets.includes(`:${port} `));
    });
  }

  startHost() {
    this.host = this.start('host', 'host', TEST_PROGRAM('NatLabTest.*'), {
      REMOTE_ULTRA_TEST_NAT_LAB: this.folder,
      GCOV_PREFIX: this.folder, // the build directory the coverage counters go to does not exist here
    });
  }

  // Waits until the host reports exactly this. Before its first look at the router it reports no IPv6.
  async reports(expected, seconds = 30) {
    const wanted = { status: true, v4: 'unmapped', v6: 'unverified', external_ip: '', ipv6: HOST_V6, double_nat: false, conflicts: [], ...expected };
    let state;
    await until(() => `the host reports ${JSON.stringify(wanted)}, last ${JSON.stringify(state)}`, seconds, () => {
      if (existsSync(`${this.folder}/state.json`)) state = JSON.parse(readFileSync(`${this.folder}/state.json`, 'utf8'));
      return isDeepStrictEqual(state, wanted);
    });
  }

  // Tries every port from the client. The host answers with where it thinks the client is.
  reaches(address, { from = 'client', ports = 'closed', web = 'closed', origin = 'internet', ...others } = {}) {
    const wanted = Object.fromEntries([
      ...TCP.map((port) => [`TCP ${port}`, ports === 'open' ? origin : ports]),
      [`TCP ${WEB_UI}`, web === 'open' ? origin : web],
      ...UDP.map((port) => [`UDP ${port}`, ports === 'open' ? 'host' : ports]),
    ]);
    Object.assign(wanted, others);
    const found = JSON.parse(this.run(from, `node /lab.mjs --part probe ${address}`));
    if (!isDeepStrictEqual(found, wanted)) throw new Error(`${address}: wanted ${JSON.stringify(wanted)}, found ${JSON.stringify(found)}`);
  }

  temporaryAddress() {
    return this.run('host', 'ip -6 -o addr show dev eth0 scope global temporary').match(/inet6 ([^/]+)/)[1];
  }

  // Whether two destinations see the same port for one socket of the host
  keepsPort(space = 'host') {
    this.mirror ??= this.start('client', 'mirror', ['node', '/lab.mjs', '--part', 'mirror']);
    const [first, second] = JSON.parse(this.run(space, 'node /lab.mjs --part ports'));
    return first === second;
  }

  // The router's rules that lead to the host. nft prints the address of an IPv6 pinhole as a plain number.
  openings() {
    const lines = this.run('router', 'nft list ruleset').split('\n');
    return { v4: lines.filter((line) => /192\.168\.1\.10\b/.test(line)), v6: lines.filter((line) => /2001:db8:2:|20010db80002/.test(line)) };
  }

  // Ends the host, which must close what it opened
  async finish() {
    const { v4, v6 } = JSON.parse(readFileSync(`${this.folder}/state.json`, 'utf8'));
    const before = this.openings();
    if ((this.router && v4 === 'mapped' && !before.v4.length) || (v6 === 'pinholed' && !before.v6.length)) throw new Error('the open ports are not among the rules of the router');
    writeFileSync(`${this.folder}/stop`, '');
    let code;
    this.host.ended.then((result) => (code = result));
    await until('the host ends', 30, () => code !== undefined);
    if (code !== 0 || !readFileSync(`${this.folder}/host.log`, 'utf8').includes('[  PASSED  ] 1 test')) throw new Error(`the host's test failed: ${code}`);
    const left = Object.values(this.openings()).flat();
    if (left.length) throw new Error(`left open on the router: ${left.join('; ')}`);
  }
}

// --- Direct connections ---

class TunnelLab extends Lab {
  // Puts a computer behind a second router on the client's side. Both nat options are those of masquerade.
  // unexpected: what the routers do with packets that nobody asked for. After "accept" their own system says that the port is closed.
  buildTunnel({ nat = 'persistent', awayNat = 'persistent', awayUdp = true, ipv6 = false, carrier = false, unexpected = 'drop' } = {}) {
    this.build({ nat, carrier });
    for (const space of ['router2', 'away']) this.space(space);
    this.cable('client', 'eth1', 'router2', 'wan');
    this.cable('router2', 'lan', 'away', 'eth0');
    this.forward('client');
    this.forward('router2');
    this.run('client', `
      ip addr add ${STRANGER}/24 dev eth0; ip addr add 9.9.3.1/24 dev eth1; ip addr add 2001:db8:4::1/64 dev eth1
      ip route add 2001:db8:5::/64 via 2001:db8:4::2`);
    if (carrier) this.run('carrier', `ip route add default via ${CLIENT}; ip route add default via 2001:db8:1::2`);
    this.run('router2', `
      ip addr add 9.9.3.2/24 dev wan; ip addr add 2001:db8:4::2/64 dev wan
      ip addr add 192.168.2.1/24 dev lan; ip addr add 2001:db8:5::1/64 dev lan
      ip route add default via 9.9.3.1; ip route add default via 2001:db8:4::1
      nft 'table inet filter {
        chain forward {
          type filter hook forward priority 0; policy drop;
          ${awayUdp ? '' : 'meta l4proto udp drop'}
          iifname "lan" accept
          ct state established,related accept
        }
        chain postrouting { type nat hook postrouting priority 100; meta nfproto ipv4 oifname "wan" masquerade ${awayNat}; }
      }'`);
    this.run('away', `
      ip addr add ${AWAY}/24 dev eth0; ip addr add 2001:db8:5::10/64 dev eth0
      ip route add default via 192.168.2.1; ip route add default via 2001:db8:5::1`);
    for (const space of ['router', 'router2', ...(carrier ? ['carrier'] : [])]) {
      this.run(space, `nft 'table inet unexpected { chain input { type filter hook input priority 0; iifname "wan" meta l4proto udp ct state new ${unexpected}; }; }'`);
    }
    if (!ipv6) {
      for (const space of ['router', 'router2']) this.run(space, `nft 'table ip6 none { chain forward { type filter hook forward priority -1; policy drop; }; }'`);
    }
    this.start('client', 'stun', ['node', '/lab.mjs', '--part', 'stun']);
  }

  read(file) {
    return existsSync(`${this.folder}/${file}`) && JSON.parse(readFileSync(`${this.folder}/${file}`, 'utf8'));
  }

  // Starts both ends and returns what each reports once it is open or ended: { state, end, candidates, peer }
  async connect() {
    writeFileSync(`${this.folder}/stun.json`, JSON.stringify(STUN.map((ip) => ({ ip, port: 3478 }))));
    this.ends = [['host', 'host'], ['away', 'client']].map(([space, role]) => {
      mkdirSync(`${this.folder}/${role}`);
      const command = PUNCH ? ['node', '/lab.mjs', '--part', 'punch', role] : TEST_PROGRAM('TunnelLabTest.*');
      return this.start(space, `tunnel-${role}`, command, {
        REMOTE_ULTRA_TEST_TUNNEL_LAB: this.folder,
        REMOTE_ULTRA_TEST_TUNNEL_ROLE: role,
        GCOV_PREFIX: this.folder,
      }, `${this.folder}/${role}`);
    });
    await until('both ends report', 40, () => this.read('host.json') && this.read('client.json'));
    return { host: this.read('host.json'), client: this.read('client.json') };
  }

  // Moves 1 MB and 1,000 datagrams from the client to the host and back
  async move() {
    this.moves = (this.moves ?? 0) + 1;
    writeFileSync(`${this.folder}/move-${this.moves}`, '');
    await until('the data arrives', 40, () => this.read(`moved-${this.moves}.json`));
    const moved = this.read(`moved-${this.moves}.json`);
    if (!isDeepStrictEqual(moved, { stream: 1_048_576, datagrams: 1000 })) throw new Error(`arrived: ${JSON.stringify(moved)}`);
  }

  // Somebody else gets no answer from either end, through the routers or from the host's own network
  async strangers({ host, client }, sameNetwork) {
    // Not run(), which would hold up the other rows for the seconds of silence
    const ask = async (space, { ip, port }) =>
      (await promisify(execFile)('ip', ['netns', 'exec', `${this.name}-${space}`, 'node', '/lab.mjs', '--part', 'stranger', ip, port], { timeout: 60_000 })).stdout.trim();
    // Each end's address is the peer of the other. Refused by a router or silent are both fine.
    for (const end of [client.peer, host.peer]) {
      const answer = await ask('client', end);
      if (!/^(silent|closed) (silent|closed)$/.test(answer)) throw new Error(`a stranger got ${answer} from ${end.ip}`);
    }
    // The router keeps the port, so this reaches the socket itself: "closed" would mean the wrong port
    if (sameNetwork && (await ask('other', { ip: HOST, port: client.peer.port })) !== 'silent silent') throw new Error('a stranger beside the host got an answer');
  }

  async opens(family = 4, sameNetwork = true) {
    const ends = await this.connect();
    for (const [role, end] of Object.entries(ends)) {
      if (end.state !== 'open' || net.isIP(end.peer.ip) !== family) throw new Error(`${role}: wanted open over IPv${family}, found ${JSON.stringify(end)}`);
    }
    await this.move();
    await this.strangers(ends, sameNetwork);
    await this.move();
    return ends;
  }

  async fails() {
    const ends = await this.connect();
    for (const [role, end] of Object.entries(ends)) {
      if (end.state !== 'ended' || end.end !== 'no_path') throw new Error(`${role}: wanted no_path, found ${JSON.stringify(end)}`);
    }
    return ends;
  }

  async finish() {
    writeFileSync(`${this.folder}/stop`, '');
    let codes;
    Promise.all(this.ends.map((end) => end.ended)).then((result) => (codes = result));
    await until('both ends finish', 30, () => codes);
    if (codes.some((code) => code !== 0)) throw new Error(`an end's test failed: ${codes}`);
  }
}

const mapped = { v4: 'mapped', external_ip: ROUTER };
const UPNP = { enable_upnp: 'yes', ipv6_disable: 'yes' };
const PCP = { enable_pcp_pmp: 'yes' };

const rows = {
  async public(lab) {
    lab.build({ nat: null });
    lab.startHost();
    await lab.reports({ v4: 'mapped', external_ip: '9.9.2.10' });
    lab.reaches('9.9.2.10', { ports: 'open', web: 'open' });
    lab.reaches(HOST_V6);
  },
  async upnp(lab) {
    lab.build();
    if (!lab.keepsPort()) throw new Error('this NAT is symmetric');
    await lab.openRouter(UPNP);
    lab.startHost();
    await lab.reports(mapped);
    lab.reaches(ROUTER, { ports: 'open' });
  },
  async pcp(lab) {
    lab.build();
    await lab.openRouter({ ...PCP, ipv6_disable: 'yes' });
    lab.startHost();
    await lab.reports(mapped);
    lab.reaches(ROUTER, { ports: 'open' });
  },
  // Also the row of a blocked IPv6
  async unmapped(lab) {
    lab.build();
    lab.startHost();
    await lab.reports({});
    lab.reaches(ROUTER);
    lab.reaches(HOST_V6);
  },
  async symmetric(lab) {
    lab.build({ nat: CHANGES });
    if (lab.keepsPort()) throw new Error('this NAT is not symmetric');
    await lab.openRouter(UPNP);
    lab.startHost();
    await lab.reports(mapped);
    lab.reaches(ROUTER, { ports: 'open' });
  },
  // ext_ip because miniupnpd otherwise hides an address that is not public, and the host then only knows that its ports are open
  async cgnat(lab) {
    lab.build({ carrier: true });
    await lab.openRouter({ ...UPNP, ext_allow_private_ipv4: 'yes', ext_ip: '100.64.0.2' });
    lab.startHost();
    await lab.reports({ v4: 'cgnat' });
    lab.reaches('100.64.0.2', { from: 'carrier', ports: 'open' }); // the home router did open them
    lab.reaches(ROUTER);
  },
  // A router that refuses to open ports, because it sees that its own address is not public
  async 'cgnat-refused'(lab) {
    lab.build({ carrier: true });
    await lab.openRouter(UPNP);
    lab.startHost();
    await lab.reports({ v4: 'cgnat' });
    lab.reaches('100.64.0.2', { from: 'carrier' });
    lab.reaches(ROUTER);
  },
  async 'ipv6-open'(lab) {
    lab.build({ ipv6: 'accept' });
    lab.startHost();
    await lab.reports({});
    lab.reaches(HOST_V6, { ports: 'open', web: 'open' });
  },
  async 'ipv6-pcp'(lab) {
    lab.build();
    await lab.openRouter(PCP);
    lab.startHost();
    await lab.reports({ ...mapped, v6: 'pinholed' });
    lab.reaches(HOST_V6, { ports: 'open' });
  },
  async 'ipv6-upnp'(lab) {
    lab.build();
    await lab.openRouter({ enable_upnp: 'yes' });
    lab.startHost();
    await lab.reports({ ...mapped, v6: 'pinholed' });
    lab.reaches(HOST_V6, { ports: 'open' });
  },
  // miniupnpd always speaks PCP over IPv6, so the firewall has to stop it. It opens an address only for that address.
  async 'ipv6-upnp-only'(lab) {
    lab.build();
    lab.run('router', "nft 'table ip6 no_pcp { chain input { type filter hook input priority 0; udp dport 5351 reject; }; }'");
    await lab.openRouter({ enable_upnp: 'yes' });
    lab.startHost();
    await lab.reports({ ...mapped, v6: 'pinholed' });
    lab.reaches(HOST_V6, { ports: 'open' });
    lab.reaches(lab.temporaryAddress());
  },
  // A router that does not listen to the lasting address opens the temporary one
  async 'ipv6-upnp-temporary'(lab) {
    lab.build();
    // Names only the host's half of the address, or openings() would take the rule for a pinhole
    lab.run('router', "nft 'table ip6 deaf { chain input { type filter hook input priority 0; ip6 saddr & ::ffff:ffff:ffff:ffff == ::10 meta l4proto { tcp, udp } reject; }; }'");
    await lab.openRouter({ enable_upnp: 'yes' });
    lab.startHost();
    const temporary = lab.temporaryAddress();
    await lab.reports({ ...mapped, v6: 'pinholed', ipv6: temporary });
    lab.reaches(temporary, { ports: 'open' });
    lab.reaches(HOST_V6);
  },
  async conflict(lab) {
    lab.build();
    await lab.openRouter(UPNP);
    lab.start('other', 'other', ['node', '/lab.mjs', '--part', 'other']);
    lab.run('other', `upnpc -a ${OTHER} ${TCP[1]} ${TCP[1]} TCP`);
    lab.startHost();
    await lab.reports({ conflicts: [`TCP ${TCP[1]}`] });
    lab.reaches(ROUTER, { ports: 'open', [`TCP ${TCP[1]}`]: 'other' });
    await lab.finish();
    lab.reaches(ROUTER, { [`TCP ${TCP[1]}`]: 'other' }); // not ours to close
  },
  async restart(lab) {
    lab.build();
    await lab.openRouter(UPNP);
    lab.startHost();
    await lab.reports(mapped);
    lab.router.kill('SIGKILL');
    await lab.router.ended;
    lab.run('router', `ip addr del ${ROUTER}/24 dev wan; ip addr add ${NEW_ROUTER}/24 dev wan; ip route replace default via ${CLIENT}`);
    lab.loadRules();
    lab.reaches(NEW_ROUTER);
    await lab.openRouter(UPNP);
    await lab.reports({ ...mapped, external_ip: NEW_ROUTER }, 150); // the host looks every two minutes
    lab.reaches(NEW_ROUTER, { ports: 'open' });
  },
  async wireguard(lab) {
    lab.build();
    lab.run('client', `
      umask 077; wg genkey > ${lab.folder}/client.key; wg genkey > ${lab.folder}/host.key
      ip link add wg0 type wireguard; ip addr add 10.66.0.1/24 dev wg0
      wg set wg0 listen-port 51820 private-key ${lab.folder}/client.key peer $(wg pubkey < ${lab.folder}/host.key) allowed-ips ${VPN_HOST}/32
      ip link set wg0 up`);
    lab.run('host', `
      ip link add wg0 type wireguard; ip addr add ${VPN_HOST}/24 dev wg0
      wg set wg0 private-key ${lab.folder}/host.key peer $(wg pubkey < ${lab.folder}/client.key) allowed-ips 10.66.0.0/24 endpoint ${CLIENT}:51820 persistent-keepalive 1
      ip link set wg0 up`);
    await until('the tunnel is up', 20, () => /\t[1-9]\d*$/m.test(lab.run('client', 'wg show wg0 latest-handshakes')));
    lab.startHost();
    await lab.reports({});
    lab.reaches(ROUTER);
    lab.reaches(VPN_HOST, { ports: 'open', web: 'open', origin: 'local' });
  },
};

Object.assign(rows, {
  async 'tunnel-nat'(lab) {
    lab.buildTunnel();
    if (!lab.keepsPort() || !lab.keepsPort('away')) throw new Error('a router changes ports');
    await lab.opens();
  },
  async 'tunnel-carrier'(lab) {
    lab.buildTunnel({ carrier: true });
    if (!lab.keepsPort()) throw new Error('a router changes ports');
    await lab.opens();
  },
  async 'tunnel-ipv6'(lab) {
    lab.buildTunnel({ nat: CHANGES, awayNat: CHANGES, ipv6: true });
    await lab.opens(6, false);
  },
  async 'tunnel-changing-one'(lab) {
    lab.buildTunnel({ nat: CHANGES });
    if (lab.keepsPort() || !lab.keepsPort('away')) throw new Error('only the host may have a router that changes ports');
    await lab.fails();
  },
  async 'tunnel-changing-both'(lab) {
    lab.buildTunnel({ nat: CHANGES, awayNat: CHANGES });
    if (lab.keepsPort() || lab.keepsPort('away')) throw new Error('a router keeps ports');
    await lab.fails();
  },
  async 'tunnel-no-udp'(lab) {
    lab.buildTunnel({ awayUdp: false });
    const { client } = await lab.fails();
    if (client.candidates.length) throw new Error(`the client got out: ${JSON.stringify(client.candidates)}`);
  },
  async 'tunnel-forgets'(lab) {
    lab.buildTunnel();
    await lab.opens();
    lab.run('router', 'conntrack -F');
    await lab.move();
  },
});

// These two only report. The first packet of one side always arrives before that side sent anything: does a router that
// answers it, instead of dropping it in silence, then give the real connection another port?
for (const [name, unexpected] of Object.entries({ 'tunnel-rejecting': 'reject', 'tunnel-answering': 'accept' })) {
  rows[name] = async (lab) => {
    lab.buildTunnel({ unexpected });
    lab.start('client', 'mirror', ['node', '/lab.mjs', '--part', 'mirror', ROUTER, '40000']);
    await sleep(1000); // nothing tells when the router has seen it
    const port = lab.run('host', 'node /lab.mjs --part seen 40000').trim();
    const { host, client } = await lab.connect();
    console.log(`report ${name}: after an unexpected packet, port 40000 goes out as ${port}; the tunnel: host ${host.state} ${host.end}, client ${client.state} ${client.end}`);
  };
}

async function runRow(name) {
  const lab = name.startsWith('tunnel-') ? new TunnelLab(name) : new Lab(name);
  const started = Date.now();
  let error;
  try {
    await rows[name](lab);
    if (!existsSync(`${lab.folder}/stop`)) await lab.finish();
  } catch (reason) {
    error = reason;
  }
  for (const child of lab.processes) child.kill('SIGKILL');
  console.log(`${error ? 'FAILED' : 'ok    '} ${name} (${Math.round((Date.now() - started) / 1000)} s)`);
  if (error) {
    console.log(error.stderr || error.message);
    for (const log of ['host', 'test_sunshine', 'router', 'tunnel-host', 'tunnel-client']) {
      const file = `${lab.folder}/${log}.log`;
      if (existsSync(file)) console.log(`--- ${name}: end of ${log}.log\n${readFileSync(file, 'utf8').split('\n').slice(-40).join('\n')}`);
    }
  }
  return !error;
}

// --punch: a small stand-in plays both ends instead of the library, to check the network itself
const args = process.argv.slice(2).filter((arg) => arg !== '--punch');
if (args[0] === '--part') {
  await parts[args[1]](...args.slice(2));
} else {
  const unknown = args.filter((name) => !rows[name]);
  if (unknown.length) throw new Error(`no such row: ${unknown.join(', ')}. Rows: ${Object.keys(rows).join(', ')}`);
  // All at once: one of them waits two minutes for the host's next look at the router
  const results = await Promise.all((args.length ? args : Object.keys(rows)).map(runRow));
  process.exit(results.every(Boolean) ? 0 : 1);
}
