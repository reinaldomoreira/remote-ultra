import ctypes, subprocess, time, glob, os, re
lib = glob.glob('squashfs-root/usr/lib/libSDL2-2.0.so*')[0]
s = ctypes.CDLL(os.path.abspath(lib))
P = ctypes.c_void_p; I = ctypes.c_int
s.SDL_CreateWindow.restype = P
s.SDL_CreateWindow.argtypes = [ctypes.c_char_p, I, I, I, I, ctypes.c_uint32]
s.SDL_CreateRenderer.restype = P
s.SDL_CreateRenderer.argtypes = [P, I, ctypes.c_uint32]
s.SDL_DestroyRenderer.argtypes = [P]
s.SDL_GetWindowPosition.argtypes = [P, P, P]
s.SDL_SetWindowPosition.argtypes = [P, I, I]
s.SDL_GetWindowBordersSize.argtypes = [P] * 5
s.SDL_DestroyWindow.argtypes = [P]
print('init', s.SDL_Init(0x20))
os.environ.pop('LD_LIBRARY_PATH')
sh = lambda c: subprocess.run(c, shell=True, capture_output=True, text=True).stdout
ev = ctypes.create_string_buffer(256)
def pump(sec, until=None):
    end = time.time() + sec
    while time.time() < end:
        while s.SDL_PollEvent(ev):
            t = int.from_bytes(ev.raw[:4], 'little')
            if t == 0x200:
                e = [ev.raw[12]] + [int.from_bytes(ev.raw[i:i+4], 'little', signed=True) for i in (16, 20)]
                if e[0] in (1, 4, 5, 6): print('     event', *e)
                if e[0] == until: return
        time.sleep(0.002)
def show(w, what):
    v = [I() for _ in range(6)]
    s.SDL_GetWindowPosition(w, *[ctypes.byref(a) for a in v[:2]])
    s.SDL_GetWindowBordersSize(w, *[ctypes.byref(a) for a in v[2:]])
    ids = re.findall(r'(0x[0-9a-f]+) "probe"', sh('xwininfo -root -tree'))
    x = [re.findall(r'Absolute upper-left .: +(-?\d+)', sh('xwininfo -id ' + i)) for i in ids]
    print('  ', what, 'SDL', v[0].value, v[1].value, 'borders', *[a.value for a in v[2:]], 'X', ids, x)
for mode in ('twice',):
    for n in range(5):
        print('--', mode, n)
        w = s.SDL_CreateWindow(b'probe', 320, 180, 1280, 720, 0x20 | 0x2000)
        pump(2, 1)
        if n % 2: show(w, 'shown')
        r = s.SDL_CreateRenderer(w, -1, 2)
        if mode == 'after a pump': pump(0.3); show(w, 'pumped')
        s.SDL_SetWindowPosition(w, 320, 181)
        if mode != 'not': s.SDL_SetWindowPosition(w, 320, 180)
        pump(0.5); show(w, 'end')
        s.SDL_DestroyRenderer(r); s.SDL_DestroyWindow(w); pump(0.3)
