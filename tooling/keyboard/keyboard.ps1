# The two ends of e2e-keyboard.mjs on Windows.
#   keyboard.ps1 field <layout>: a text field in front; prints as JSON its text and the keys that are down
#   keyboard.ps1 press <process id of hidden-desktop.ps1>: posts key messages to the program's window. Reads lines:
#     focus | leave | layout <layout> | keys as scan codes in hex, 0x100 for extended ones: 2a+ 1e+ 1e- 2a-
$ErrorActionPreference = 'Stop'
Add-Type -ReferencedAssemblies System.Windows.Forms, System.Drawing -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Drawing;
using System.Globalization;
using System.Linq;
using System.Runtime.InteropServices;
using System.Threading;
using System.Windows.Forms;

public static class Keyboard {
    delegate bool Visit(IntPtr window, IntPtr data);
    [DllImport("user32", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr OpenDesktop(string name, int flags, bool inherit, uint access);
    [DllImport("user32", SetLastError = true)] static extern bool SetThreadDesktop(IntPtr desktop);
    [DllImport("user32")] static extern bool EnumDesktopWindows(IntPtr desktop, Visit visit, IntPtr data);
    [DllImport("user32")] static extern bool IsWindowVisible(IntPtr window);
    [DllImport("user32", SetLastError = true)] static extern bool PostMessage(IntPtr window, uint message, IntPtr w, IntPtr l);
    [DllImport("user32", CharSet = CharSet.Unicode)] static extern IntPtr LoadKeyboardLayout(string name, uint flags);
    [DllImport("user32")] static extern uint MapVirtualKeyEx(uint code, uint kind, IntPtr layout);
    [DllImport("user32")] static extern uint GetWindowThreadProcessId(IntPtr window, IntPtr process);
    [DllImport("user32", SetLastError = true)] static extern bool AttachThreadInput(uint thread, uint to, bool attach);
    [DllImport("user32")] static extern bool SetKeyboardState(byte[] state);
    [DllImport("user32")] static extern short GetAsyncKeyState(int key);
    [DllImport("user32")] static extern bool SetForegroundWindow(IntPtr window);
    [DllImport("user32")] static extern IntPtr GetForegroundWindow();
    [DllImport("user32")] static extern void mouse_event(uint flags, uint x, uint y, uint data, UIntPtr extra);
    [DllImport("kernel32")] static extern uint GetCurrentThreadId();
    [DllImport("kernel32")] static extern IntPtr OpenThread(uint access, bool inherit, uint thread);
    [DllImport("kernel32")] static extern uint SuspendThread(IntPtr thread);
    [DllImport("kernel32")] static extern uint ResumeThread(IntPtr thread);

    static void Say(string name, string value) {
        Console.WriteLine("{\"" + name + "\":\"" + string.Concat(value.Select(c => "\\u" + ((int)c).ToString("x4"))) + "\"}");
    }

    public static void Field(string layout) {
        LoadKeyboardLayout(layout, 1);
        var box = new TextBox { Dock = DockStyle.Fill };
        var form = new Form { TopMost = true, StartPosition = FormStartPosition.CenterScreen, Size = new Size(400, 200) };
        form.Controls.Add(box);
        box.TextChanged += (sender, args) => Say("text", box.Text);
        string held = "";
        bool ready = false;
        var timer = new System.Windows.Forms.Timer { Interval = 50 };
        timer.Tick += (sender, args) => {
            if (!ready && GetForegroundWindow() == form.Handle && box.Focused) {
                ready = true;
                Console.WriteLine("{\"ready\":true}");
            }
            // From the keyboard's state, so that keys no window saw count too. Without mouse buttons
            string now = string.Join(" ", Enumerable.Range(8, 247).Where(key => GetAsyncKeyState(key) < 0).Select(key => ((Keys)key).ToString()));
            if (now != held) Say("held", held = now);
        };
        form.Shown += (sender, args) => {
            // Windows lets only the program with the last input come to the front
            Cursor.Position = box.PointToScreen(new Point(20, 5));
            mouse_event(2, 0, 0, 0, UIntPtr.Zero);
            mouse_event(4, 0, 0, 0, UIntPtr.Zero);
            timer.Start();
        };
        Application.Run(form);
    }

    static IntPtr window, layout;
    static uint thread;
    static byte[] state = new byte[256];

    static void Key(uint scan, bool down) {
        bool extended = scan >= 0x100;
        uint code = scan & 0xff;
        byte sided = (byte)MapVirtualKeyEx(extended ? 0xe000 | code : code, 3, layout);
        byte key = sided == 0xa0 || sided == 0xa1 ? (byte)0x10 : sided == 0xa2 || sided == 0xa3 ? (byte)0x11 : sided == 0xa4 || sided == 0xa5 ? (byte)0x12 : sided;
        bool altGr = sided == 0xa5 && ((long)layout & 0xffff) != 0x409;
        IntPtr suspended = IntPtr.Zero;
        if (altGr) { // comes with a left Ctrl of the same instant, which is how SDL tells it from a real one
            suspended = OpenThread(2, false, thread);
            SuspendThread(suspended);
            Post(0xa2, 0x11, 0x1d, false, down);
        }
        Post(sided, key, code, extended, down);
        if (altGr) ResumeThread(suspended);
        Thread.Sleep(30);
    }

    static void Post(byte sided, byte key, uint code, bool extended, bool down) {
        bool alt = state[0x12] != 0 || key == 0x12, control = state[0x11] != 0;
        state[sided] = state[key] = (byte)(down ? 0x80 : 0);
        SetKeyboardState(state); // what the window's thread makes characters with
        uint message = (alt && !control ? 0x104u : 0x100u) + (down ? 0u : 1u);
        long data = 1 | code << 16 | (extended ? 1L << 24 : 0) | (alt && !control ? 1L << 29 : 0) | (down ? 0 : 3L << 30);
        if (!PostMessage(window, message, (IntPtr)key, (IntPtr)(int)data)) throw new Win32Exception();
    }

    static void Front(IntPtr target) {
        SetForegroundWindow(target);
        Thread.Sleep(500);
        Application.DoEvents();
        if (GetForegroundWindow() != target) Console.WriteLine("the window did not come to the front");
    }

    static void Press(string name) {
        IntPtr desktop = OpenDesktop(name, 0, false, 0x10000000);
        if (desktop == IntPtr.Zero || !SetThreadDesktop(desktop)) throw new Win32Exception();
        EnumDesktopWindows(desktop, (found, data) => {
            if (IsWindowVisible(found)) window = found;
            return !IsWindowVisible(found);
        }, IntPtr.Zero);
        if (window == IntPtr.Zero) throw new Exception("the program has no window");
        thread = GetWindowThreadProcessId(window, IntPtr.Zero);
        layout = LoadKeyboardLayout("00000409", 0);
        if (!AttachThreadInput(GetCurrentThreadId(), thread, true)) throw new Win32Exception();
        string line;
        while ((line = Console.ReadLine()) != null) {
            string[] words = line.Split(' ');
            if (words[0] == "focus") Front(window);
            else if (words[0] == "leave") { var other = new Form(); other.Show(); Front(other.Handle); }
            else if (words[0] == "layout") {
                layout = LoadKeyboardLayout(words[1], 0);
                PostMessage(window, 0x50, IntPtr.Zero, layout);
                Thread.Sleep(300);
            }
            else foreach (string word in words) Key(uint.Parse(word.TrimEnd('+', '-'), NumberStyles.HexNumber), word.EndsWith("+"));
            Console.WriteLine("ok");
        }
    }

    // Both on a thread of their own: one needs a single-threaded apartment, the other a thread without windows
    public static void Run(string what, string argument) {
        Exception error = null;
        var worker = new Thread(() => {
            try { if (what == "field") Field(argument); else Press("remote-ultra-" + argument); }
            catch (Exception e) { error = e; }
        });
        worker.SetApartmentState(ApartmentState.STA);
        worker.Start();
        worker.Join();
        if (error != null) throw error;
    }
}
'@
[Keyboard]::Run($args[0], $args[1])
