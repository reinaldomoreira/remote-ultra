# Shows, minimizes or restores the stream window of a program that hidden-desktop.ps1 runs, and prints its state.
#   powershell -File tooling/window-hidden.ps1 <process id of hidden-desktop.ps1> <ShowWindow command, or -1>
$ErrorActionPreference = 'Stop'
Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
public static class HiddenState {
    delegate bool Visit(IntPtr window, IntPtr data);
    [StructLayout(LayoutKind.Sequential)] public struct Rect { public int l, t, r, b; }
    [DllImport("user32", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr OpenDesktop(string name, int flags, bool inherit, uint access);
    [DllImport("user32", SetLastError = true)] static extern bool SetThreadDesktop(IntPtr desktop);
    [DllImport("user32")] static extern bool EnumDesktopWindows(IntPtr desktop, Visit visit, IntPtr data);
    [DllImport("user32")] static extern bool IsWindowVisible(IntPtr window);
    [DllImport("user32")] static extern bool IsIconic(IntPtr window);
    [DllImport("user32")] static extern bool IsZoomed(IntPtr window);
    [DllImport("user32")] static extern bool ShowWindow(IntPtr window, int command);
    [DllImport("user32")] static extern bool GetWindowRect(IntPtr window, out Rect rect);
    [DllImport("user32")] static extern uint GetWindowThreadProcessId(IntPtr window, out int pid);
    [DllImport("user32", CharSet = CharSet.Unicode)] static extern int GetClassName(IntPtr window, StringBuilder name, int size);
    public static string Run(string name, int command) {
        var text = new StringBuilder();
        var thread = new Thread(() => {
            IntPtr desktop = OpenDesktop(name, 0, false, 0x10000000);
            if (desktop == IntPtr.Zero || !SetThreadDesktop(desktop)) { text.Append("error " + Marshal.GetLastWin32Error()); return; }
            EnumDesktopWindows(desktop, (window, data) => {
                var kind = new StringBuilder(100);
                GetClassName(window, kind, 100);
                if (!IsWindowVisible(window) || kind.ToString().StartsWith("Qt")) return true;
                if (command >= 0) { ShowWindow(window, command); Thread.Sleep(1000); }
                Rect r; int pid;
                GetWindowRect(window, out r);
                GetWindowThreadProcessId(window, out pid);
                text.AppendFormat("{0} {1} {2} {3},{4},{5},{6}\n", kind, pid, IsIconic(window) ? "minimized" : IsZoomed(window) ? "maximized" : "normal", r.l, r.t, r.r, r.b);
                return true;
            }, IntPtr.Zero);
        });
        thread.Start();
        thread.Join();
        return text.ToString();
    }
}
'@
[HiddenState]::Run("remote-ultra-$($args[0])", [int]$args[1])
