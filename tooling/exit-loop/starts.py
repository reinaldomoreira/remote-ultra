# TEMPORARY: starts the host many times without a display, sound or D-Bus and records the starts that die.
import collections, concurrent.futures as cf, os, ssl, subprocess, sys, tempfile, time, urllib.error, urllib.request
exe, count, workers = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
tls = ssl._create_unverified_context()
def answers(port):
    try: urllib.request.urlopen(f'https://127.0.0.1:{port}/', timeout=5, context=tls)
    except urllib.error.HTTPError: return True
    except Exception: return False
    return True
def one(i):
    d = tempfile.mkdtemp(prefix='start-'); port = 41000 + (i % workers) * 100
    p = lambda n: os.path.join(d, n)
    open(p('sunshine.conf'), 'w').write(f'port = {port}\n' if workers > 1 else '')
    env = {k: v for k, v in os.environ.items() if k not in ('DISPLAY', 'WAYLAND_DISPLAY', 'DBUS_SESSION_BUS_ADDRESS', 'XDG_RUNTIME_DIR')} | {'HOME': d}
    out = open(p('out.txt'), 'w'); began = time.monotonic(); ready = False
    host = subprocess.Popen([exe, p('sunshine.conf')], cwd=d, env=env, stdin=subprocess.DEVNULL, stdout=out, stderr=out)
    while host.poll() is None and time.monotonic() - began < 60:
        if answers((port if workers > 1 else 47989) + 1): ready = True; time.sleep(1); break
        time.sleep(.2)
    code = host.poll()
    if code is None: host.kill(); host.wait(); code = 'ran' if ready else 'never ready'
    return i, code, host.pid, time.monotonic() - began, open(p('out.txt'), errors='replace').read()
ends, shown = collections.Counter(), 0
with cf.ThreadPoolExecutor(workers) as pool:
    for i, code, pid, took, text in pool.map(one, range(count)):
        ends[code] += 1
        if (code != 'ran' or i == 0) and shown < 12:
            shown += 1; print(f'--- {i}: {code}, pid {pid}, after {took:.1f} s\n' + '\n'.join(text.splitlines()[-(60 if i == 0 else 16):]), flush=True)
print(f'== {exe} x{count}, {workers} at a time: {dict(ends)}', flush=True)
