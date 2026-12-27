# The stream window of a client that hidden-desktop.ps1 runs: types in it, or saves what it shows.
#   powershell -File tooling/hidden-stream.ps1 <process id of hidden-desktop.ps1> type <text or {key}>...   ({menu}: Ctrl+Alt+Shift+O)
#   powershell -File tooling/hidden-stream.ps1 <process id of hidden-desktop.ps1> picture <file.bmp>
# A picture needs SDL_RENDER_DRIVER=software in the client's environment.
$ErrorActionPreference = 'Stop'
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

public static class HiddenStream {
    delegate bool Visit(IntPtr window, IntPtr data);
    [DllImport("user32", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr OpenDesktop(string name, int flags, bool inherit, uint access);
    [DllImport("user32", SetLastError = true)] static extern bool SetThreadDesktop(IntPtr desktop);
    [DllImport("user32")] static extern bool EnumDesktopWindows(IntPtr desktop, Visit visit, IntPtr data);
    [DllImport("user32", CharSet = CharSet.Unicode)] static extern int GetClassName(IntPtr window, StringBuilder name, int size);
    [DllImport("user32", SetLastError = true)] static extern bool PostMessage(IntPtr window, uint message, IntPtr w, IntPtr l);
    [DllImport("user32")] static extern uint MapVirtualKeyEx(uint key, uint kind, IntPtr layout);
    [DllImport("user32", CharSet = CharSet.Unicode)] static extern short VkKeyScanEx(char letter, IntPtr layout);
    [DllImport("user32", CharSet = CharSet.Unicode)] static extern IntPtr LoadKeyboardLayout(string name, uint flags);
    // The client sends the position of a key, and Windows signs in with the US layout; this session may have another by now
    static readonly IntPtr US = LoadKeyboardLayout("00000409", 0);

    [StructLayout(LayoutKind.Sequential)] struct Rect { public int left, top, right, bottom; }
    [DllImport("user32")] static extern bool GetClientRect(IntPtr window, out Rect rect);
    [DllImport("user32")] static extern IntPtr GetDC(IntPtr window);
    [DllImport("user32")] static extern int ReleaseDC(IntPtr window, IntPtr dc);
    [DllImport("gdi32", SetLastError = true)] static extern bool BitBlt(IntPtr to, int x, int y, int width, int height, IntPtr from, int fromX, int fromY, uint operation);

    static void Save(IntPtr window, string file) {
        Rect size;
        GetClientRect(window, out size);
        using (var image = new Bitmap(size.right, size.bottom, PixelFormat.Format24bppRgb)) {
            using (Graphics canvas = Graphics.FromImage(image)) {
                IntPtr to = canvas.GetHdc(), from = GetDC(window);
                bool done = BitBlt(to, 0, 0, size.right, size.bottom, from, 0, 0, 0x00CC0020);
                int error = Marshal.GetLastWin32Error();
                ReleaseDC(window, from);
                canvas.ReleaseHdc(to);
                if (!done) throw new Win32Exception(error);
            }
            image.Save(file, ImageFormat.Bmp);
        }
    }

    [DllImport("user32")] static extern uint GetWindowThreadProcessId(IntPtr window, IntPtr process);
    [DllImport("kernel32")] static extern uint GetCurrentThreadId();
    [DllImport("user32", SetLastError = true)] static extern bool AttachThreadInput(uint thread, uint to, bool attach);
    [DllImport("user32", SetLastError = true)] static extern bool SetKeyboardState(byte[] keys);

    static uint Key(string name) {
        switch (name) {
            case "{enter}": return 0x0D;
            case "{esc}": return 0x1B;
            case "{tab}": return 0x09;
            case "{left}": return 0x25;
            case "{up}": return 0x26;
        }
        short key = VkKeyScanEx(name[0], US);
        if (name.Length > 1 || (key & 0xFF00) != 0) throw new ArgumentException("No key for " + name);
        return (uint)key;
    }

    static void Post(IntPtr window, uint key, uint up) {
        uint bits = 1 | MapVirtualKeyEx(key, 0, US) << 16 | (key == 0x25 || key == 0x26 ? 1u << 24 : 0);
        if (!PostMessage(window, 0x0100 + up, (IntPtr)key, (IntPtr)(long)(bits | up * 0xC0000000))) throw new Win32Exception();
        Thread.Sleep(40);
    }

    static void Press(IntPtr window, uint key) {
        foreach (uint up in new uint[] { 0, 1 }) Post(window, key, up);
    }

    // SDL releases a Shift that Windows doesn't count as held, and a posted key doesn't count: the window's thread shares
    // its keyboard state with this one meanwhile
    static void OpenMenu(IntPtr window) {
        uint stream = GetWindowThreadProcessId(window, IntPtr.Zero), own = GetCurrentThreadId();
        uint[] keys = { 0x11, 0x12, 0x10, 0x4F };
        if (!AttachThreadInput(own, stream, true)) throw new Win32Exception();
        try {
            var held = new byte[256];
            held[0x10] = held[0xA0] = 0x80;
            if (!SetKeyboardState(held)) throw new Win32Exception();
            foreach (uint key in keys) Post(window, key, 0);
            Array.Reverse(keys);
            foreach (uint key in keys) Post(window, key, 1);
            SetKeyboardState(new byte[256]);
        } finally { AttachThreadInput(own, stream, false); }
    }

    public static void Run(string desktopName, string action, string[] parts) {
        Exception failure = null;
        // Messages only reach windows on the desktop of the thread, and this one may have windows on another
        var thread = new Thread(() => {
            try {
                IntPtr desktop = OpenDesktop(desktopName, 0, false, 0x10000000), stream = IntPtr.Zero;
                if (desktop == IntPtr.Zero || !SetThreadDesktop(desktop)) throw new Win32Exception();
                // It opens a moment after the client has the first packet
                for (int i = 0; stream == IntPtr.Zero && i < 40; i++) {
                    if (i > 0) Thread.Sleep(250);
                    EnumDesktopWindows(desktop, (window, data) => {
                        var name = new StringBuilder(64);
                        GetClassName(window, name, name.Capacity);
                        if (name.ToString() == "SDL_app") stream = window;
                        return true;
                    }, IntPtr.Zero);
                }
                if (stream == IntPtr.Zero) throw new InvalidOperationException("The client has no stream window");
                if (action == "picture") Save(stream, parts[0]);
                else foreach (string part in parts) {
                    if (part == "{menu}") OpenMenu(stream);
                    else if (part[0] == '{') Press(stream, Key(part));
                    else foreach (char letter in part) Press(stream, Key(letter.ToString()));
                }
            } catch (Exception error) { failure = error; }
        });
        thread.Start();
        thread.Join();
        if (failure != null) throw failure;
    }
}
'@
[HiddenStream]::Run("remote-ultra-$($args[0])", $args[1], [string[]]$args[2..($args.Count - 1)])
