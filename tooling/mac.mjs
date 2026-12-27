// A real Mac as the second computer of a stream test, over SSH. Nothing is installed there: it takes ssh and what macOS has.
//   node tooling/mac.mjs check <user@address> [program...]     what the Mac is and whether a test can run now; changes nothing
// The Mac needs its Remote Login, a key of this PC that it accepts, and its own key in this PC's known_hosts: a password is
// never asked for. The programs stay where they are, because macOS remembers its permissions for them. Programs are paths on the Mac, from the user's home unless they start with "/".
import { spawn, spawnSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { join, posix } from 'node:path';
import { createInterface } from 'node:readline';
import { fileURLToPath } from 'node:url';

export const quote = (text) => `'${String(text).replaceAll("'", `'\\''`)}'`;

// What to spawn for a script that it reads from its input. The input stays open for as long as the script may run.
export function ssh(to) {
  if (!/^[^\s@-][^\s@]*@[^\s@-][^\s@]*$/.test(to ?? '')) throw new Error(`expected user@address of the Mac, got ${to}`);
  return ['ssh', [
    '-T', '-4', '-o', 'BatchMode=yes', '-o', 'StrictHostKeyChecking=yes', '-o', 'ForwardAgent=no',
    '-o', 'ConnectTimeout=10', '-o', 'ServerAliveInterval=5', to, 'sh -s',
  ]];
}

function run(to, script, encoding = 'utf8') {
  const { status, stdout, stderr, error } = spawnSync(...ssh(to), { input: Buffer.from(script), encoding, timeout: 60_000, maxBuffer: 2 ** 28 });
  if (status !== 0) throw new Error(`on the Mac: ${error ?? (String(stderr).trim() || `code ${status}`)}`);
  return stdout;
}

const FACTS = `
printf 'system=macOS %s, %s\\n' "$(sw_vers -productVersion)" "$(uname -m)"
printf 'chip=%s\\n' "$(sysctl -n machdep.cpu.brand_string)"
printf 'sip=%s\\n' "$(csrutil status 2>&1 | head -n 1)"
printf 'free=%s\\n' "$(df -h "$HOME" | awk 'NR == 2 { print $4 }')"
printf 'firewall=%s\\n' "$(/usr/libexec/ApplicationFirewall/socketfilterfw --getglobalstate 2>&1 | head -n 1)"
printf 'user=%s\\n' "$(id -un)"
printf 'atScreen=%s\\n' "$(stat -f %Su /dev/console)"
printf 'locked=%s\\n' "$(ioreg -n Root -d1 -a | grep -A 1 CGSSessionScreenIsLocked | grep -c '<true/>')"
printf 'home=%s\\n' "$HOME"
printf 'connection=%s\\n' "$SSH_CONNECTION"
`;

export const parseFacts = (text) => Object.fromEntries(text.split('\n').filter((line) => line.includes('='))
  .map((line) => [line.slice(0, line.indexOf('=')), line.slice(line.indexOf('=') + 1).trim()]));

// Why no program can show or capture anything there now, as messages.
export function screenProblems({ user, atScreen, locked }) {
  if (atScreen !== user) return [`nobody is logged in as ${user} at the Mac's own screen (there: ${atScreen})`];
  return locked === '0' ? [] : ["the Mac's screen is locked"];
}

const PERMISSIONS = { screen_recording: 'Screen & System Audio Recording', input: 'Accessibility', microphone: 'Microphone' };

// What the host lacks, by the names in System Settings, from its answer to /api/permissions.
export const missingPermissions = ({ permissions }) => permissions
  .filter(({ required, verifiable, status }) => required && verifiable && status !== 'granted').map(({ id }) => PERMISSIONS[id] ?? id);

// macOS lets a host without this permission be reached, but not send: errno 65, no route to host.
export const localNetworkRefused = (hostLog) => /sendmsg\(\) failed: 65\b/.test(hostLog);

// `exe`: a program inside an .app folder, by whose name macOS lists it
export const allow = (permission, exe) => `on the Mac, turn on "${/.*\/(.+?)\.app\//.exec(exe)?.[1] ?? exe}" in System Settings > Privacy & Security > ${permission}, `
  + 'or answer what macOS asks on its screen, and run this again';

const xml = (text) => String(text).replaceAll('&', '&amp;').replaceAll('<', '&lt;').replaceAll('>', '&gt;');
const plistOf = (value) => {
  if (value === true) return '<true/>';
  if (typeof value === 'number') return `<integer>${value}</integer>`;
  if (Array.isArray(value)) return `<array>${value.map(plistOf).join('')}</array>`;
  if (typeof value === 'object') return `<dict>${Object.entries(value).map(([key, one]) => `<key>${xml(key)}</key>${plistOf(one)}`).join('')}</dict>`;
  return `<string>${xml(value)}</string>`;
};
export const plist = (value) => '<?xml version="1.0" encoding="UTF-8"?>\n<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" '
  + `"http://www.apple.com/DTDs/PropertyList-1.0.dtd">\n<plist version="1.0">${plistOf(value)}</plist>\n`;

// Runs a program as an agent of the user who is logged in at the screen: what SSH itself starts gets no screen. Prints what
// the program prints and ends with it. Ends the program when the input closes, so also when this PC is gone.
export function agentScript(dir, name, exe, args, { cwd = dir, env = {} } = {}) {
  const label = `${posix.basename(dir)}.${name}`;
  const output = `${dir}/${name}.out`;
  const agent = plist({
    Label: label,
    ProgramArguments: [exe, ...args],
    WorkingDirectory: cwd,
    EnvironmentVariables: env,
    StandardOutPath: output,
    StandardErrorPath: output,
    RunAtLoad: true,
    ProcessType: 'Interactive', // else macOS slows it down as background work
    ExitTimeOut: 8,
  });
  return `{
exec 3<&0
exe=${quote(exe)} job=gui/$(id -u)/${quote(label)} plist=${quote(`${dir}/${label}.plist`)} output=${quote(output)}
printf %s ${quote(agent)} > "$plist"
# So that macOS asks for, and remembers, the permissions of the app and not of a nameless agent
if id=$(plutil -extract CFBundleIdentifier raw -o - "$(dirname "$(dirname "$exe")")/Info.plist"); then
  plutil -insert AssociatedBundleIdentifiers -string "$id" "$plist"
fi
: >> "$output"
tail -n 0 -F "$output" &
tail=$!
launchctl bootstrap "gui/$(id -u)" "$plist" || { kill $tail; exit 1; }
{ cat; launchctl bootout "$job"; } <&3 > /dev/null 2>&1 &
ended=
while [ -z "$ended" ] && state=$(launchctl print "$job" 2> /dev/null); do
  ended=$(printf '%s\\n' "$state" | grep -E 'last (exit code = [0-9]|terminating signal = )')
  sleep 0.3
done
launchctl bootout "$job" 2> /dev/null
kill $tail
[ -z "$ended" ] || echo "$ended"
code=$(printf '%s\\n' "$ended" | sed -n 's/.*last exit code = \\([0-9]*\\).*/\\1/p' | head -n 1)
exit "\${code:-1}"
}
`;
}

// Holds the temporary folder: everything of the test is in it, and goes with it when the input closes, however this PC ends.
const FOLDER = `{
trap '' HUP
dir=$(mktemp -d -t remote-ultra-e2e) || exit 1
echo "$dir"
caffeinate -dimsu -w $$ < /dev/null > /dev/null 2>&1 &
cat > /dev/null
for plist in "$dir"/remote-ultra-e2e.*.plist; do
  [ -e "$plist" ] || continue
  job=gui/$(id -u)/$(basename "$plist" .plist)
  launchctl bootout "$job" 2> /dev/null
  tries=0
  while launchctl print "$job" > /dev/null 2>&1 && [ $tries -lt 30 ]; do sleep 0.5; tries=$((tries + 1)); done
done
rm -rf "$dir"
exit
}
`;

// `address`, `pcAddress`: how the two reach each other. `dir`: the temporary folder there, until close().
export async function macSide(to) {
  const facts = parseFacts(run(to, FACTS));
  const problems = screenProblems(facts);
  if (problems.length) throw new Error(problems.join('; '));
  const [pcAddress, , address] = facts.connection.split(' ');
  const keeper = spawn(...ssh(to), { stdio: ['pipe', 'pipe', 'inherit'] });
  const ended = new Promise((done) => { keeper.on('error', done).on('close', done); });
  keeper.stdin.on('error', () => {}); // the connection is gone, which `ended` tells
  keeper.stdin.write(FOLDER);
  const dir = await Promise.race([new Promise((done) => { createInterface(keeper.stdout).once('line', done); }), ended]);
  if (typeof dir !== 'string' || !dir.startsWith('/')) throw new Error(`the Mac gave no temporary folder: ${dir}`);
  for (const handle of [keeper, keeper.stdin, keeper.stdout]) handle.unref(); // a test that fails before close() must still end
  return {
    address,
    pcAddress,
    dir,
    path(program) {
      const exe = posix.resolve(facts.home, program);
      run(to, `[ -x ${quote(exe)} ] || { echo "there is no program" ${quote(exe)} >&2; exit 1; }`);
      return exe;
    },
    // Text files, from the folder `from` on this PC
    push(from, ...files) {
      run(to, files.map((file) => {
        const path = `${dir}/${file}`;
        return `mkdir -p ${quote(posix.dirname(path))} && printf %s ${quote(readFileSync(join(from, file), 'utf8'))} > ${quote(path)} || exit 1\n`;
      }).join(''));
    },
    // Settings, logs and records, into the folder `into` on this PC
    pull(into) {
      const input = run(to, `cd ${quote(dir)} && find . -type f \\( -name '*.ini' -o -name '*.log' -o -name '*.jsonl' \\) -print0 | COPYFILE_DISABLE=1 tar -cf - --null -T -`, 'buffer');
      const { status, stderr, error } = spawnSync('tar', ['-xf', '-'], { cwd: into, input, timeout: 60_000 });
      if (status !== 0) throw new Error(`the Mac's files: ${error ?? stderr}`);
    },
    // Under SSH macOS lets every program use the network, so this tells a firewall from a missing permission
    reaches(port) {
      return run(to, `nc -z -G 5 ${quote(pcAddress)} ${Number(port)} > /dev/null 2>&1 && echo yes; exit 0`).trim() === 'yes';
    },
    async close() {
      keeper.stdin.end();
      const timeout = setTimeout(() => keeper.kill(), 40_000);
      const code = await ended;
      clearTimeout(timeout);
      if (code !== 0) console.error(`look whether ${dir} is gone from the Mac: its connection ended with ${code}`);
    },
  };
}

// What `check` says of a program: whether it is there, starts on this system, is signed, and is stopped by Gatekeeper.
const programScript = (exe) => `
cd "$HOME" && exe=${quote(exe)}
[ -x "$exe" ] || { echo missing; exit 0; }
contents=$(dirname "$(dirname "$exe")")
printf '%s, needs macOS %s, signature %s, quarantine %s\\n' "$(lipo -archs "$exe" 2>&1)" \\
  "$(plutil -extract LSMinimumSystemVersion raw -o - "$contents/Info.plist" 2> /dev/null | tail -n 1)" \\
  "$(codesign --verify --deep --strict "$(dirname "$contents")" 2>&1 && echo valid)" \\
  "$(xattr -p com.apple.quarantine "$(dirname "$contents")" 2> /dev/null || echo no)"
`;

function main([command, to, ...programs]) {
  if (command !== 'check') throw new Error('expected: check <user@address> [program...]');
  const facts = parseFacts(run(to, FACTS));
  console.log(facts);
  for (const program of programs) console.log(`${program}:`, run(to, programScript(program)).trim());
  const problems = screenProblems(facts);
  if (problems.length) throw new Error(problems.join('; '));
  console.log('ready');
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  try {
    main(process.argv.slice(2));
  } catch (error) {
    console.error(`FAIL: ${error.message}`);
    process.exitCode = 1;
  }
}
