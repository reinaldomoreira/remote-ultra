# Shows a small window of flickering noise at the top left of the primary display, one new image per screen refresh:
# gives a stream frames to capture that don't compress. Clicks go through it and it never takes the focus.
#   powershell -File tooling/motion.ps1 <pid>
# Closes when that process ends.
param([int]$ParentId)
$ErrorActionPreference = 'Stop'
Add-Type -ReferencedAssemblies System.Windows.Forms, System.Drawing -TypeDefinition @'
using System;
using System.Diagnostics;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
using System.Windows.Forms;

public class NoiseWindow : Form {
    const int Side = 640, Images = 16;

    [DllImport("dwmapi")] static extern int DwmFlush();
    [DllImport("user32")] static extern bool SetLayeredWindowAttributes(IntPtr window, uint key, byte alpha, uint flags);

    NoiseWindow() {
        FormBorderStyle = FormBorderStyle.None;
        StartPosition = FormStartPosition.Manual;
        Location = Screen.PrimaryScreen.Bounds.Location;
        ClientSize = new Size(Side, Side);
    }

    protected override bool ShowWithoutActivation { get { return true; } }

    protected override CreateParams CreateParams {
        get {
            const int TopMost = 0x8, Transparent = 0x20, ToolWindow = 0x80, Layered = 0x80000, NoActivate = 0x8000000;
            CreateParams cp = base.CreateParams;
            cp.ExStyle |= TopMost | Transparent | ToolWindow | Layered | NoActivate;
            return cp;
        }
    }

    static Bitmap Noise(int seed) {
        var pixels = new byte[Side * Side * 4];
        new Random(seed).NextBytes(pixels);
        var image = new Bitmap(Side, Side, PixelFormat.Format32bppRgb);
        BitmapData data = image.LockBits(new Rectangle(0, 0, Side, Side), ImageLockMode.WriteOnly, image.PixelFormat);
        Marshal.Copy(pixels, 0, data.Scan0, pixels.Length);
        image.UnlockBits(data);
        return image;
    }

    public static void Run(int parentId) {
        var images = new Bitmap[Images];
        for (int i = 0; i < Images; i++) images[i] = Noise(i);
        using (Process parent = Process.GetProcessById(parentId))
        using (var window = new NoiseWindow()) {
            window.Show();
            SetLayeredWindowAttributes(window.Handle, 0, 255, 2); // opaque
            using (Graphics canvas = window.CreateGraphics()) {
                canvas.CompositingMode = CompositingMode.SourceCopy;
                for (int i = 0; !parent.HasExited; i++) {
                    Application.DoEvents();
                    canvas.DrawImage(images[i % Images], 0, 0, Side, Side);
                    Marshal.ThrowExceptionForHR(DwmFlush());
                }
            }
        }
    }
}
'@
[NoiseWindow]::Run($ParentId)
