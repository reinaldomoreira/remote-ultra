# The stream's window of a client that hidden-desktop.ps1 runs and this computer's screens, in pixels, as JSON:
# { "window": { "x", "y", "width", "height" }, "process", "screens": [{ "x", "y", "width", "height", "scale" }] }
#   powershell -File tooling/window-hidden.ps1 <process id of hidden-desktop.ps1> [<x> <y> <width> <height>]
# With a rectangle, first moves the window there, frame included. `window`, its content, is null while none is visible.
#   powershell -File tooling/window-hidden.ps1 -Title <text> [-X <x> -Y <y> -Width <width> -Height <height>]
# the same for the stream's window on this desktop whose title begins with that text. `process` is the client's id.
#   powershell -File tooling/window-hidden.ps1 -Virtual 2
# first sets the number of screens that our virtual display driver, already installed, adds. It needs an administrator.
#   powershell -File tooling/window-hidden.ps1 -Scale
# first gives the last screen, counted from the left, the highest scaling that its resolution allows.
param([int]$Program, [int]$X, [int]$Y, [int]$Width, [int]$Height, [switch]$Scale, [int]$Virtual = -1, [string]$Title)
$ErrorActionPreference = 'Stop'
Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

public static class HiddenWindow {
    [StructLayout(LayoutKind.Sequential)] public struct Rect { public int left, top, right, bottom; }
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct MonitorInfo { public int size; public Rect all, work; public int flags; [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string device; }
    delegate bool VisitWindow(IntPtr window, IntPtr data);
    delegate bool VisitMonitor(IntPtr monitor, IntPtr dc, IntPtr rect, IntPtr data);
    [DllImport("user32", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr OpenDesktop(string name, int flags, bool inherit, uint access);
    [DllImport("user32", SetLastError = true)] static extern bool SetThreadDesktop(IntPtr desktop);
    [DllImport("user32")] static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
    [DllImport("user32")] static extern bool EnumDesktopWindows(IntPtr desktop, VisitWindow visit, IntPtr data);
    [DllImport("user32")] static extern bool EnumDisplayMonitors(IntPtr dc, IntPtr clip, VisitMonitor visit, IntPtr data);
    [DllImport("user32", CharSet = CharSet.Unicode)] static extern bool GetMonitorInfo(IntPtr monitor, ref MonitorInfo info);
    [DllImport("shcore")] static extern int GetDpiForMonitor(IntPtr monitor, int type, out int x, out int y);
    [DllImport("user32")] static extern bool IsWindowVisible(IntPtr window);
    [DllImport("user32", CharSet = CharSet.Unicode)] static extern int GetClassName(IntPtr window, StringBuilder name, int size);
    [DllImport("user32", CharSet = CharSet.Unicode)] static extern int GetWindowText(IntPtr window, StringBuilder text, int size);
    [DllImport("user32")] static extern int GetWindowThreadProcessId(IntPtr window, out int process);
    [DllImport("user32")] static extern bool GetClientRect(IntPtr window, out Rect rect);
    [DllImport("user32")] static extern int MapWindowPoints(IntPtr from, IntPtr to, ref Rect points, int count);
    [DllImport("user32", SetLastError = true)] static extern bool SetWindowPos(IntPtr window, IntPtr after, int x, int y, int width, int height, uint flags);
    [DllImport("user32")] static extern int GetDisplayConfigBufferSizes(int flags, out int paths, out int modes);
    [DllImport("user32")] static extern int QueryDisplayConfig(int flags, ref int paths, [Out] byte[] path, ref int modes, [Out] byte[] mode, IntPtr topology);
    [DllImport("user32")] static extern int DisplayConfigGetDeviceInfo([In, Out] int[] packet);
    [DllImport("user32")] static extern int DisplayConfigSetDeviceInfo(int[] packet);

    public static object Describe(Rect r) { return new { x = r.left, y = r.top, width = r.right - r.left, height = r.bottom - r.top }; }

    static List<Tuple<MonitorInfo, int>> Monitors() {
        var found = new List<Tuple<MonitorInfo, int>>();
        EnumDisplayMonitors(IntPtr.Zero, IntPtr.Zero, (monitor, dc, rect, data) => {
            var info = new MonitorInfo { size = Marshal.SizeOf(typeof(MonitorInfo)) };
            GetMonitorInfo(monitor, ref info);
            int x, y;
            GetDpiForMonitor(monitor, 0, out x, out y);
            found.Add(Tuple.Create(info, x * 100 / 96));
            return true;
        }, IntPtr.Zero);
        return found.OrderBy(one => one.Item1.all.left).ToList();
    }

    public static object Look(string name, string title, int x, int y, int width, int height) {
        object result = null;
        int error = 0, process = 0;
        // This thread may have windows on another desktop
        var thread = new Thread(() => {
            SetThreadDpiAwarenessContext((IntPtr) (-4)); // per monitor: real pixels
            object content = null;
            IntPtr desktop = name == "" ? IntPtr.Zero : OpenDesktop(name, 0, false, 0x10000000);
            // Not found: the program has not made its desktop yet
            if (title != "" || name != "" && (desktop != IntPtr.Zero || Marshal.GetLastWin32Error() != 2)) {
                if (name != "" && (desktop == IntPtr.Zero || !SetThreadDesktop(desktop))) { error = Marshal.GetLastWin32Error(); return; }
                EnumDesktopWindows(desktop, (window, data) => {
                    Rect rect;
                    var kind = new StringBuilder(32);
                    GetClassName(window, kind, 32);
                    if (!IsWindowVisible(window) || kind.ToString() != "SDL_app") return true; // not the app's own window
                    var text = new StringBuilder(256);
                    GetWindowText(window, text, 256);
                    if (!text.ToString().StartsWith(title, StringComparison.Ordinal)) return true;
                    if (width > 0 && !SetWindowPos(window, IntPtr.Zero, x, y, width, height, 0x14)) error = Marshal.GetLastWin32Error();
                    GetClientRect(window, out rect);
                    MapWindowPoints(window, IntPtr.Zero, ref rect, 2);
                    content = Describe(rect);
                    GetWindowThreadProcessId(window, out process);
                    return true;
                }, IntPtr.Zero);
            }
            result = new { window = content, process, screens = Monitors().Select(one => {
                var r = one.Item1.all;
                return new { x = r.left, y = r.top, width = r.right - r.left, height = r.bottom - r.top, scale = one.Item2 };
            }).ToArray() };
        });
        thread.Start();
        thread.Join();
        if (error != 0) throw new Win32Exception(error);
        return result;
    }

    // What the Settings app does, for which there is no documented call: steps away from the recommended scaling
    public static void SetHighestScale() {
        int paths, modes;
        GetDisplayConfigBufferSizes(2, out paths, out modes);
        var path = new byte[paths * 72];
        var mode = new byte[modes * 64];
        int e = QueryDisplayConfig(2, ref paths, path, ref modes, mode, IntPtr.Zero);
        if (e != 0) throw new Win32Exception(e);
        int best = -1, right = int.MinValue;
        for (int i = 0; i < modes; i++) {
            // DISPLAYCONFIG_MODE_INFO: type, id, adapter, then for a source its width, height, format and place
            int left = BitConverter.ToInt32(mode, i * 64 + 28);
            if (BitConverter.ToInt32(mode, i * 64) == 1 && left > right) { right = left; best = i * 64; }
        }
        int id = BitConverter.ToInt32(mode, best + 4), low = BitConverter.ToInt32(mode, best + 8), high = BitConverter.ToInt32(mode, best + 12);
        var get = new[] { -3, 32, low, high, id, 0, 0, 0 }; // lowest, current and highest step from the recommended one
        e = DisplayConfigGetDeviceInfo(get);
        if (e != 0) throw new Win32Exception(e);
        e = DisplayConfigSetDeviceInfo(new[] { -4, 24, low, high, id, get[7] });
        if (e != 0) throw new Win32Exception(e);
    }
}
'@
if ($Virtual -ge 0) {
    $folder = (Get-ItemProperty 'HKLM:/SOFTWARE/MikeTheTech/VirtualDisplayDriver').VDDPATH
    Set-Content "$folder/vdd_settings.xml" ('<?xml version="1.0" encoding="utf-8"?><vdd_settings>' +
        "<monitors><count>$Virtual</count></monitors><gpu><friendlyname>default</friendlyname></gpu>" +
        '<resolutions><resolution><width>1920</width><height>1080</height><refresh_rate>60</refresh_rate></resolution></resolutions></vdd_settings>')
    $adapter = Get-PnpDevice -Class Display | Where-Object InstanceId -like 'ROOT\MTTVDD*'
    # The host leaves it disabled
    if ($adapter.Status -eq 'OK') { $adapter | Disable-PnpDevice -Confirm:$false }
    if ($Virtual) { $adapter | Enable-PnpDevice -Confirm:$false }
}
if ($Scale) { [HiddenWindow]::SetHighestScale() }
$name = if ($Program) { "remote-ultra-$Program" } else { "" }
ConvertTo-Json -Compress -Depth 4 ([HiddenWindow]::Look($name, $Title, $X, $Y, $Width, $Height))
