# Prints the screens on the Windows desktop, as Windows itself reports them, as JSON:
# [{ "monitor": "MONITOR\\MTT1337\\...", "x", "y", "width", "height", "hz" }]
# -Off <text> first takes the screens whose "monitor" starts with it off the desktop, which needs another one to stay.
param([string]$Off, [switch]$Watch)
$ErrorActionPreference = 'Stop'
Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;

public static class Displays {
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct Device {
        public int cb;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string name;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string text;
        public int flags;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string id;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string key;
    }
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct Mode {
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string device;
        public short specVersion, driverVersion, size, driverExtra; public int fields;
        public int x, y, orientation, fixedOutput;
        public short color, duplex, yResolution, ttOption, collate;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string form;
        public short logPixels; public int bitsPerPel, width, height, flags, hz;
        public int icmMethod, icmIntent, mediaType, ditherType, reserved1, reserved2, panningWidth, panningHeight;
    }
    [DllImport("user32", CharSet = CharSet.Unicode)] static extern bool EnumDisplayDevices(string device, int index, ref Device found, int flags);
    [DllImport("user32", CharSet = CharSet.Unicode)] static extern bool EnumDisplaySettingsEx(string device, int mode, ref Mode found, int flags);

    [DllImport("user32", CharSet = CharSet.Unicode)] static extern int ChangeDisplaySettingsEx(string device, ref Mode mode, IntPtr window, int flags, IntPtr data);

    public static List<object> Read(string off) {
        const int Attached = 1, Current = -1, Position = 0x20, Width = 0x80000, Height = 0x100000;
        var found = new List<object>();
        var adapter = new Device { cb = Marshal.SizeOf(typeof(Device)) };
        for (int i = 0; EnumDisplayDevices(null, i, ref adapter, 0); i++) {
            var mode = new Mode { size = (short) Marshal.SizeOf(typeof(Mode)) };
            if ((adapter.flags & Attached) == 0 || !EnumDisplaySettingsEx(adapter.name, Current, ref mode, 0)) continue;
            var monitor = new Device { cb = Marshal.SizeOf(typeof(Device)) };
            // Windows keeps a desktop without any monitor, on an adapter that has none
            if (!EnumDisplayDevices(adapter.name, 0, ref monitor, 0)) continue;
            if (off != "" && monitor.id.StartsWith(off)) {
                // No size at all is how Windows is told to take it off
                var none = new Mode { size = mode.size, fields = Position | Width | Height };
                int error = ChangeDisplaySettingsEx(adapter.name, ref none, IntPtr.Zero, 0, IntPtr.Zero);
                if (error != 0) throw new Exception("Could not turn " + monitor.id + " off: " + error);
                continue;
            }
            found.Add(new { monitor = monitor.id, mode.x, mode.y, mode.width, mode.height, mode.hz });
        }
        return found;
    }
}
'@
if ($Watch) {
    $last = ''
    while ($true) {
        $now = ConvertTo-Json -Compress @([Displays]::Read(''))
        if ($now -ne $last) { [Console]::Out.WriteLine((Get-Date).ToUniversalTime().ToString('HH:mm:ss.fff') + ' ' + $now); $last = $now }
        Start-Sleep -Milliseconds 30
    }
}
ConvertTo-Json -Compress @([Displays]::Read($Off))
