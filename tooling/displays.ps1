# Prints the screens on the Windows desktop, as Windows itself reports them, as JSON:
# [{ "monitor": "MONITOR\\MTT1337\\...", "x", "y", "width", "height", "hz" }]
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

    public static List<object> Read() {
        const int Attached = 1, Current = -1;
        var found = new List<object>();
        var adapter = new Device { cb = Marshal.SizeOf(typeof(Device)) };
        for (int i = 0; EnumDisplayDevices(null, i, ref adapter, 0); i++) {
            var mode = new Mode { size = (short) Marshal.SizeOf(typeof(Mode)) };
            if ((adapter.flags & Attached) == 0 || !EnumDisplaySettingsEx(adapter.name, Current, ref mode, 0)) continue;
            var monitor = new Device { cb = Marshal.SizeOf(typeof(Device)) };
            // Windows keeps a desktop without any monitor, on an adapter that has none
            if (!EnumDisplayDevices(adapter.name, 0, ref monitor, 0)) continue;
            found.Add(new { monitor = monitor.id, mode.x, mode.y, mode.width, mode.height, mode.hz });
        }
        return found;
    }
}
'@
ConvertTo-Json -Compress @([Displays]::Read())
