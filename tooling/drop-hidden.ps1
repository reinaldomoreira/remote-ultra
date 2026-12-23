# Drops a file on the windows of a program that hidden-desktop.ps1 runs, as the Explorer would.
#   powershell -File tooling/drop-hidden.ps1 <process id of hidden-desktop.ps1> <file>
$ErrorActionPreference = 'Stop'
Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

public static class HiddenDrop {
    delegate bool Visit(IntPtr window, IntPtr data);
    [DllImport("user32", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr OpenDesktop(string name, int flags, bool inherit, uint access);
    [DllImport("user32", SetLastError = true)] static extern bool SetThreadDesktop(IntPtr desktop);
    [DllImport("user32")] static extern bool EnumDesktopWindows(IntPtr desktop, Visit visit, IntPtr data);
    [DllImport("user32")] static extern bool IsWindowVisible(IntPtr window);
    [DllImport("user32", SetLastError = true)] static extern bool PostMessage(IntPtr window, uint message, IntPtr w, IntPtr l);
    [DllImport("kernel32", SetLastError = true)] static extern IntPtr GlobalAlloc(uint flags, UIntPtr size);
    [DllImport("kernel32")] static extern IntPtr GlobalLock(IntPtr memory);
    [DllImport("kernel32")] static extern bool GlobalUnlock(IntPtr memory);

    // DROPFILES: where the names start, a point, whether that is outside the client area, whether the names are UTF-16
    static IntPtr Files(string path) {
        byte[] names = Encoding.Unicode.GetBytes(path + "\0\0");
        IntPtr memory = GlobalAlloc(0x42, (UIntPtr)(20 + names.Length));
        if (memory == IntPtr.Zero) throw new Win32Exception();
        IntPtr start = GlobalLock(memory);
        Marshal.WriteInt32(start, 0, 20);
        Marshal.WriteInt32(start, 16, 1);
        Marshal.Copy(names, 0, IntPtr.Add(start, 20), names.Length);
        GlobalUnlock(memory);
        return memory;
    }

    public static int Drop(string name, string path) {
        int dropped = 0, error = 0;
        // Messages only reach windows on the desktop of the thread, and this one may have windows on another
        var thread = new Thread(() => {
            IntPtr desktop = OpenDesktop(name, 0, false, 0x10000000);
            if (desktop == IntPtr.Zero || !SetThreadDesktop(desktop)) { error = Marshal.GetLastWin32Error(); return; }
            EnumDesktopWindows(desktop, (window, data) => {
                if (IsWindowVisible(window) && PostMessage(window, 0x0233, Files(path), IntPtr.Zero)) dropped++;
                return true;
            }, IntPtr.Zero);
            Thread.Sleep(3000); // the memory must last until the windows have read it
        });
        thread.Start();
        thread.Join();
        if (error != 0) throw new Win32Exception(error);
        return dropped;
    }
}
'@
$dropped = [HiddenDrop]::Drop("remote-ultra-$($args[0])", $args[1])
"dropped on $dropped windows"
if (!$dropped) { exit 1 }
