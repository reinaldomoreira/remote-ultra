import ctypes, subprocess, sys, time, glob, os, re
lib = glob.glob('squashfs-root/usr/lib/libSDL2-2.0.so*')[0]
s = ctypes.CDLL(os.path.abspath(lib))
s.SDL_CreateWindow.restype = ctypes.c_void_p
s.SDL_CreateWindow.argtypes = [ctypes.c_char_p] + [ctypes.c_int]*4 + [ctypes.c_uint32]
s.SDL_GetWindowPosition.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p]
s.SDL_DestroyWindow.argtypes = [ctypes.c_void_p]
s.SDL_GetCurrentVideoDriver.restype = ctypes.c_char_p
print('init', s.SDL_Init(0x20), s.SDL_GetCurrentVideoDriver())
os.environ.pop('LD_LIBRARY_PATH')
def sh(c):
    r = subprocess.run(c, shell=True, capture_output=True, text=True)
    if r.stderr: print('   !', r.stderr.strip()[:300])
    return r.stdout
def pump(sec):
    end = time.time() + sec
    ev = ctypes.create_string_buffer(256)
    while time.time() < end:
        while s.SDL_PollEvent(ev):
            t = int.from_bytes(ev.raw[:4], 'little')
            if t == 0x200: print('   window event', ev.raw[12], int.from_bytes(ev.raw[16:20],'little',signed=True), int.from_bytes(ev.raw[20:24],'little',signed=True))
        time.sleep(0.005)
def xid():
    t = sh('xwininfo -root -tree'); m = re.findall(r'(0x[0-9a-f]+) "probe"', t)
    if not m: print(t[:3000])
    return m[-1]
def show(w, what):
    x, y = ctypes.c_int(), ctypes.c_int()
    s.SDL_GetWindowPosition(w, ctypes.byref(x), ctypes.byref(y))
    i = re.findall(r'Absolute upper-left .: +(-?\d+)', sh('xwininfo -id ' + xid()))
    print(what, 'SDL', x.value, y.value, 'X', *i, sh('xprop -id %s _NET_FRAME_EXTENTS' % xid()).strip())
for n in range(5):
    print('--', n)
    w = s.SDL_CreateWindow(b'probe', 320, 180, 1280, 720, 0x20 | 0x2000)
    pump(1); show(w, 'created')
    subprocess.Popen('xdotool windowsize --sync %s 1100 620; xdotool windowmove --sync %s 150 120' % ((xid(),) * 2), shell=True)
    pump(2); show(w, 'moved')
    s.SDL_DestroyWindow(w); pump(0.5)
