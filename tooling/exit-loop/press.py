# TEMPORARY: closes a host's console, sends it Ctrl+C, or chooses Quit in its tray menu.
import ctypes, sys, time
from ctypes import wintypes as w
u, k = ctypes.WinDLL('user32', use_last_error=True), ctypes.WinDLL('kernel32', use_last_error=True)
k.GetConsoleWindow.restype = w.HWND
u.PostMessageW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM]
pid, what = int(sys.argv[1]), sys.argv[2]
u.SetProcessDPIAware()
def windows():
    found = []
    @ctypes.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
    def each(h, _):
        owner = w.DWORD(); u.GetWindowThreadProcessId(w.HWND(h), ctypes.byref(owner))
        if owner.value == pid:
            name = ctypes.create_unicode_buffer(200); u.GetClassNameW(w.HWND(h), name, 200)
            found.append((h, name.value, bool(u.IsWindowVisible(w.HWND(h)))))
        return True
    u.EnumWindows(each, 0); return found
if what in ('close', 'ctrlc'):
    k.FreeConsole()
    if not k.AttachConsole(pid): sys.exit(f'no console: {ctypes.get_last_error()}')
    if what == 'close':
        window = k.GetConsoleWindow(); k.FreeConsole()
        if not window or not u.PostMessageW(window, 0x10, 0, 0): sys.exit(f'not closed: {window} {ctypes.get_last_error()} {windows()}')
        sys.exit(0)
    k.SetConsoleCtrlHandler(None, True); k.GenerateConsoleCtrlEvent(0, 0); sys.exit(0)
tray = [h for h, name, _ in windows() if 'TrayIcon' in name]
if not tray: sys.exit(f'no tray window: {windows()}')
u.PostMessageW(tray[0], 0x8000 + 101, 300 | 300 << 16, 0x7b)  # Qt's own tray message, WM_CONTEXTMENU
for _ in range(100):
    menu = [h for h, name, seen in windows() if seen and h not in tray and 'Console' not in name]
    if menu: break
    time.sleep(.05)
else: sys.exit(f'no menu: {windows()}')
time.sleep(.3)
for key, scan in ((0x26, 0x148), (0x0d, 0x1c)):  # up wraps to the last entry, then Enter
    u.PostMessageW(menu[0], 0x100, key, 1 | scan << 16); u.PostMessageW(menu[0], 0x101, key, 1 | scan << 16 | 0xc0000000); time.sleep(.1)
time.sleep(1.5)
if any(h == menu[0] and seen for h, _, seen in windows()):
    r = w.RECT(); u.GetWindowRect(w.HWND(menu[0]), ctypes.byref(r)); print('click on Quit', r.left, r.top, r.right, r.bottom)
    u.SetCursorPos((r.left + r.right) // 2, r.bottom - 14); time.sleep(.2); u.mouse_event(2, 0, 0, 0, 0); u.mouse_event(4, 0, 0, 0, 0)
