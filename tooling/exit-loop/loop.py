# TEMPORARY: starts the host, waits until it runs, closes it, records how it ended.
import collections, ctypes, glob, os, signal, socket, subprocess, sys, time
exe, how, count = os.path.abspath(sys.argv[1]), sys.argv[2], int(sys.argv[3])
WIN = os.name == 'nt'
work = os.path.abspath(os.path.join('exit-loop', how)); os.makedirs(work, exist_ok=True)
port, log = 41000, os.path.join(work, 'sunshine.log')
conf = os.path.join(work, 'sunshine.conf')
p = lambda n: os.path.join(work, n).replace('\\', '/')
open(p('apps.json'), 'w').write('{"env":{},"apps":[{"name":"Desktop"}]}')
open(conf, 'w').write('\n'.join(f'{k} = {v}' for k, v in dict(port=port, file_apps=p('apps.json'), file_state=p('state.json'),
    credentials_file=p('state.json'), pkey=p('key.pem'), cert=p('cert.pem'), log_path=p('sunshine.log'), encoder='software',
    install_steam_audio_drivers='disabled', keyboard='disabled', mouse='disabled', controller='disabled', nvenc_opengl_vulkan_on_dxgi='disabled',
    min_log_level='info').items()) + '\n')
text = lambda: open(log, encoding='utf-8', errors='replace').read() if os.path.exists(log) else ''
def until(check, seconds):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if check(): return True
        time.sleep(.05)
    return False
def helper(pid, what): subprocess.run([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'press.py'), str(pid), what], timeout=40)
def hold_pairing():
    s = socket.create_connection(('127.0.0.1', port))
    cert = open(p('cert.pem'), 'rb').read().hex()
    s.sendall(f'GET /pair?uniqueid=0123456789ABCDEF&phrase=getservercert&devicename=loop&salt={"ab"*16}&clientcert={cert} HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\n\r\n'.encode())
    s.settimeout(1.5)
    try: print('pairing answered at once:', s.recv(300))
    except socket.timeout: pass
    return s
if WIN: ctypes.windll.kernel32.SetConsoleCtrlHandler(None, False)  # a child inherits 'ignore Ctrl+C'
ends, times, bad, restored = collections.Counter(), [], 0, 0
want = {'tray-nowindow': 1115}.get(how, 0)
for i in range(count):
    if os.path.exists(log): os.remove(log)
    flags = 0
    if WIN: flags = 0x04000000 | (0x08000000 if how == 'tray-nowindow' else 0x10)  # CREATE_DEFAULT_ERROR_MODE, and no window or a new console
    out = open(p('out.txt'), 'w')
    host = subprocess.Popen([exe, conf], cwd=os.path.dirname(exe) if WIN else work, creationflags=flags, stdin=subprocess.DEVNULL if how == 'tray-nowindow' or not WIN else None,
                            stdout=out if how == 'tray-nowindow' or not WIN else None, stderr=out if how == 'tray-nowindow' or not WIN else None) if WIN else \
           subprocess.Popen([exe, conf], cwd=work, stdin=subprocess.DEVNULL, stdout=out, stderr=out)
    ready = ['Configuration UI available'] + (['Registered Sunshine mDNS'] if WIN else []) + (['System tray created'] if 'tray' in how else [])
    if not until(lambda: host.poll() is not None or all(r in text() for r in ready), 90) or host.poll() is not None:
        print(i, 'not ready', host.poll(), '\n', text()[-3000:]); ends['not ready'] += 1; bad += 1
        if host.poll() is None: host.kill()
        if bad > 3: break
        continue
    if not WIN and how != 'early': time.sleep(1)  # a signal while the main thread creates the tray never ends: that is 'early'
    held = hold_pairing() if how.startswith('pair') else None
    began = time.monotonic()
    if how in ('ctrlc+ctrlc', 'close+close', 'ctrlc+close'):
        first, second = how.split('+'); helper(host.pid, first); time.sleep(.5); helper(host.pid, second)
    elif how in ('close', 'pair', 'ctrlc') and WIN: helper(host.pid, 'ctrlc' if how == 'ctrlc' else 'close')
    elif 'tray' in how: helper(host.pid, 'tray')
    else: host.send_signal(signal.SIGINT if how == 'int' else signal.SIGTERM)
    try: code = host.wait(40)
    except subprocess.TimeoutExpired: host.kill(); host.wait(); time.sleep(1); code = 'hung'
    took = time.monotonic() - began; times.append(took)
    if isinstance(code, int) and WIN: code &= 0xffffffff
    ends[hex(code) if isinstance(code, int) and code >= 0 else code] += 1
    if held: held.close()
    restored += 'EXIT LOOP: displays restored' in text()
    if code != want or i == 0:
        bad += code != want
        print(f'--- {i}: ended with {code if isinstance(code, str) else hex(code)} after {took:.1f} s\n' + '\n'.join([l for l in text().splitlines() if 'still restoring' not in l][-14:]), flush=True)
print(f'== {how} old={os.environ.get("EXIT_LOOP_OLD")} slow={os.environ.get("EXIT_LOOP_SLOW_MS")}: restored the displays {restored} of {len(times)}, {dict(ends)}, close to end: median {sorted(times)[len(times)//2] if times else 0:.2f} s, longest {max(times, default=0):.2f} s', flush=True)
