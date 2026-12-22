# Closes the windows of a program that hidden-desktop.ps1 runs, as a click on their X would.
#   powershell -File tooling/close-hidden.ps1 <process id of hidden-desktop.ps1>
$ErrorActionPreference = 'Stop'
Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Threading;

public static class HiddenWindows {
    delegate bool Visit(IntPtr window, IntPtr data);
    [DllImport("user32", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr OpenDesktop(string name, int flags, bool inherit, uint access);
    [DllImport("user32", SetLastError = true)] static extern bool SetThreadDesktop(IntPtr desktop);
    [DllImport("user32")] static extern bool EnumDesktopWindows(IntPtr desktop, Visit visit, IntPtr data);
    [DllImport("user32")] static extern bool IsWindowVisible(IntPtr window);
    [DllImport("user32")] static extern bool PostMessage(IntPtr window, uint message, IntPtr w, IntPtr l);

    public static int Close(string name) {
        int closed = 0, error = 0;
        // Messages only reach windows on the desktop of the thread, and this one may have windows on another
        var thread = new Thread(() => {
            IntPtr desktop = OpenDesktop(name, 0, false, 0x10000000);
            if (desktop == IntPtr.Zero || !SetThreadDesktop(desktop)) { error = Marshal.GetLastWin32Error(); return; }
            EnumDesktopWindows(desktop, (window, data) => {
                if (IsWindowVisible(window) && PostMessage(window, 0x0010, IntPtr.Zero, IntPtr.Zero)) closed++;
                return true;
            }, IntPtr.Zero);
        });
        thread.Start();
        thread.Join();
        if (error != 0) throw new Win32Exception(error);
        return closed;
    }
}
'@
$closed = [HiddenWindows]::Close("remote-ultra-$($args[0])")
"closed $closed windows"
if (!$closed) { exit 1 }
