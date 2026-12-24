# Windows on top of all others that tell which clicks arrive on them. They never take the focus.
#   powershell -File tooling/click-probe.ps1 <x,y,width,height>...
# Prints a line once they show, { "ready": true }, and one for each press and release, counted from the first window:
# { "window": 0, "down": [x, y] } and { "window": 0, "up": [x, y] }, from the window's corner in pixels. Ends when killed.
$ErrorActionPreference = 'Stop'
Add-Type -ReferencedAssemblies System.Windows.Forms, System.Drawing -TypeDefinition @'
using System;
using System.Drawing;
using System.Linq;
using System.Runtime.InteropServices;
using System.Windows.Forms;

public class ClickProbe : Form {
    [DllImport("user32")] static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);

    ClickProbe(int number, int[] area) {
        FormBorderStyle = FormBorderStyle.None;
        StartPosition = FormStartPosition.Manual;
        Bounds = new Rectangle(area[0], area[1], area[2], area[3]);
        MouseDown += (sender, e) => Tell(number, "down", e);
        MouseUp += (sender, e) => Tell(number, "up", e);
    }

    static void Tell(int number, string what, MouseEventArgs e) {
        Console.WriteLine("{\"window\":" + number + ",\"" + what + "\":[" + e.X + "," + e.Y + "]}");
    }

    protected override bool ShowWithoutActivation { get { return true; } }

    protected override CreateParams CreateParams {
        get {
            const int TopMost = 0x8, ToolWindow = 0x80, NoActivate = 0x8000000;
            CreateParams cp = base.CreateParams;
            cp.ExStyle |= TopMost | ToolWindow | NoActivate;
            return cp;
        }
    }

    public static void Run(string[] areas) {
        SetThreadDpiAwarenessContext((IntPtr)(-4)); // per monitor: real pixels
        for (int i = 0; i < areas.Length; i++) new ClickProbe(i, areas[i].Split(',').Select(int.Parse).ToArray()).Show();
        Application.DoEvents();
        Console.WriteLine("{\"ready\":true}");
        Application.Run();
    }
}
'@
[ClickProbe]::Run($args)
