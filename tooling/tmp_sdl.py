import ctypes, subprocess, sys, time, glob, os
lib = glob.glob('squashfs-root/usr/lib/libSDL2-2.0.so*')[0]
s = ctypes.CDLL(os.path.abspath(lib))
s.SDL_CreateWindow.restype = ctypes.c_void_p
s.SDL_CreateWindow.argtypes = [ctypes.c_char_p] + [ctypes.c_int]*4 + [ctypes.c_uint32]
s.SDL_GetWindowPosition.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p]
s.SDL_DestroyWindow.argtypes = [ctypes.c_void_p]
s.SDL_GetCurrentVideoDriver.restype = ctypes.c_char_p
print('init', s.SDL_Init(0x20), s.SDL_GetCurrentVideoDriver())
os.environ.pop('LD_LIBRARY_PATH')
def pump(sec):
    end = time.time() + sec
    ev = ctypes.create_string_buffer(256)
    while time.time() < end:
        while s.SDL_PollEvent(ev):
            t = int.from_bytes(ev.raw[:4], 'little')
            if t == 0x200: print('   window event', ev.raw[12], int.from_bytes(ev.raw[16:20],'little',signed=True), int.from_bytes(ev.raw[20:24],'little',signed=True))
        time.sleep(0.005)
def show(w, what):
    x, y = ctypes.c_int(), ctypes.c_int()
    s.SDL_GetWindowPosition(w, ctypes.byref(x), ctypes.byref(y))
    i = subprocess.run("xwininfo -id $(xdotool search --name '^probe$' | tail -1) | grep -i 'absolute' | grep -o '[-0-9]*$' | xargs; xprop -id $(xdotool search --name '^probe$' | tail -1) _NET_FRAME_EXTENTS", shell=True, capture_output=True, text=True).stdout.split('\n')
    print(what, 'SDL', x.value, y.value, 'X', i[0], i[1])
for n in range(4):
    print('--', n)
    w = s.SDL_CreateWindow(b'probe', 320, 180, 1280, 720, 0x20)
    pump(1); show(w, 'created')
    id = subprocess.run(['xdotool', 'search', '--name', '^probe$'], capture_output=True, text=True).stdout.split()[-1]
    subprocess.Popen(f'xdotool windowsize --sync {id} 1100 620; xdotool windowmove --sync {id} 150 120', shell=True)
    pump(2); show(w, 'moved')
    s.SDL_DestroyWindow(w); pump(0.5)
