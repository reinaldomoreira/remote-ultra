# The two ends of e2e-keyboard.mjs on Windows.
#   keyboard.ps1 field <layout>: a text field in front; prints as JSON its text and the keys that are down
#   keyboard.ps1 post <process id of hidden-desktop.ps1>: posts key messages to the program's window
#   keyboard.ps1 press <process id>: presses keys as a keyboard does
#     Both read lines: layout <layout> | keys as scan codes in hex, 0x100 for extended ones: 2a+ 1e+ 1e- 2a-
#     and `press` also: front | leave
$ErrorActionPreference = 'Stop'
Add-Type -ReferencedAssemblies System.Windows.Forms, System.Drawing -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Drawing;
using System.Globalization;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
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
    [DllImport("user32")] static extern uint GetWindowThreadProcessId(IntPtr window, out uint process);
    [DllImport("user32", CharSet = CharSet.Unicode)] static extern int GetClassName(IntPtr window, StringBuilder name, int size);
    [DllImport("user32")] static extern bool GetClientRect(IntPtr window, out Rectangle area);
    [DllImport("user32")] static extern bool ClientToScreen(IntPtr window, ref Point point);
    [DllImport("user32")] static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
    [DllImport("user32")] static extern bool SetWindowPos(IntPtr window, IntPtr after, int x, int y, int width, int height, uint flags);
    [DllImport("user32")] static extern IntPtr GetKeyboardLayout(uint thread);
    [DllImport("user32")] static extern IntPtr ActivateKeyboardLayout(IntPtr layout, uint flags);
    [DllImport("user32")] static extern void keybd_event(byte key, byte scan, uint flags, UIntPtr extra);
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

    // Moves, presses and releases in one event: a host on this computer moves the pointer away as soon as the client tells it of the first
    static void Click(int x, int y) {
        Rectangle all = SystemInformation.VirtualScreen;
        mouse_event(0xC007, (uint)Math.Ceiling((x - all.X) * 65536.0 / all.Width), (uint)Math.Ceiling((y - all.Y) * 65536.0 / all.Height), 0, UIntPtr.Zero);
    }

    static void Field(string name) {
        IntPtr layout = LoadKeyboardLayout(name, 0);
        var box = new RichTextBox { Dock = DockStyle.Fill };
        var form = new Form { TopMost = true, StartPosition = FormStartPosition.CenterScreen, Size = new Size(400, 200) };
        form.Controls.Add(box);
        box.TextChanged += (sender, args) => Say("text", box.Text.TrimEnd('\n')); // pasting adds one
        string held = "";
        bool ready = false;
        var timer = new System.Windows.Forms.Timer { Interval = 50 };
        timer.Tick += (sender, args) => {
            if (!ready && GetForegroundWindow() == form.Handle && box.Focused) {
                // Not before: a window that comes to the front takes over the layout of the one before
                if (GetKeyboardLayout(0) != layout) { ActivateKeyboardLayout(layout, 0x100); return; }
                ready = true;
                Console.WriteLine("{\"ready\":true}");
            }
            // From the keyboard's state, so that keys no window saw count too. Without mouse buttons
            string now = string.Join(" ", Enumerable.Range(8, 247).Where(key => GetAsyncKeyState(key) < 0).Select(key => ((Keys)key).ToString()));
            if (now != held) Say("held", held = now);
        };
        form.Shown += (sender, args) => {
            // Windows lets only the program with the last input come to the front
            Point inside = box.PointToScreen(new Point(20, 5));
            Click(inside.X, inside.Y);
            timer.Start();
        };
        Application.Run(form);
    }

    static IntPtr window, layout;
    static uint thread;
    static Form other;
    static byte[] state = new byte[256];

    static void PostKey(uint code, bool extended, bool down) {
        byte sided = (byte)MapVirtualKeyEx(extended ? 0xe000 | code : code, 3, layout);
        byte key = sided == 0xa0 || sided == 0xa1 ? (byte)0x10 : sided == 0xa2 || sided == 0xa3 ? (byte)0x11 : sided == 0xa4 || sided == 0xa5 ? (byte)0x12 : sided;
        uint own = GetCurrentThreadId();
        if (!AttachThreadInput(own, thread, true)) throw new Win32Exception();
        if (sided == 0xa5 && ((long)layout & 0xffff) != 0x409) {
            // AltGr comes with a left Ctrl of the same instant, by which SDL tells it from a real one
            IntPtr suspended = OpenThread(2, false, thread);
            SuspendThread(suspended);
            Post(0xa2, 0x11, 0x1d, false, down);
            Post(sided, key, code, extended, down);
            ResumeThread(suspended);
        }
        else Post(sided, key, code, extended, down);
        Thread.Sleep(30);
        AttachThreadInput(own, thread, false);
    }

    static void Post(byte sided, byte key, uint code, bool extended, bool down) {
        bool alt = state[0x12] != 0 || key == 0x12, control = state[0x11] != 0;
        state[sided] = state[key] = (byte)(down ? 0x80 : 0);
        SetKeyboardState(state); // what the window's thread makes characters with
        uint message = (alt && !control ? 0x104u : 0x100u) + (down ? 0u : 1u);
        long data = 1 | code << 16 | (extended ? 1L << 24 : 0) | (alt && !control ? 1L << 29 : 0) | (down ? 0 : 3L << 30);
        if (!PostMessage(window, message, (IntPtr)key, (IntPtr)(int)data)) throw new Win32Exception();
    }

    static bool IsStream(IntPtr found) {
        var name = new StringBuilder(64);
        GetClassName(found, name, name.Capacity);
        return IsWindowVisible(found) && name.ToString() == "SDL_app";
    }

    static void Type(bool post, string argument) {
        IntPtr desktop = IntPtr.Zero;
        if (post) {
            desktop = OpenDesktop("remote-ultra-" + argument, 0, false, 0x10000000);
            if (desktop == IntPtr.Zero || !SetThreadDesktop(desktop)) throw new Win32Exception();
        }
        EnumDesktopWindows(desktop, (found, data) => {
            uint process;
            thread = GetWindowThreadProcessId(found, out process);
            if (IsStream(found) && (post || process == uint.Parse(argument))) window = found;
            return window == IntPtr.Zero;
        }, IntPtr.Zero);
        if (window == IntPtr.Zero) throw new Exception("the program has no window");
        layout = LoadKeyboardLayout("00000409", 0);
        string line;
        while ((line = Console.ReadLine()) != null) {
            string[] words = line.Split(' ');
            if (words[0] == "front") {
                Rectangle area;
                GetClientRect(window, out area);
                var middle = new Point(area.Width / 2, area.Height / 2);
                ClientToScreen(window, ref middle);
                SetWindowPos(window, (IntPtr)(-1), 0, 0, 0, 0, 3); // above all others, for the click
                Thread.Sleep(500);
                Click(middle.X, middle.Y); // makes the client capture the system's keys
                Thread.Sleep(500);
                if (GetForegroundWindow() != window) throw new Exception("the client is not in front");
            }
            else if (words[0] == "leave") {
                other = new Form();
                other.Show();
                AttachThreadInput(GetCurrentThreadId(), thread, true); // only the thread with the focus may give it away
                SetForegroundWindow(other.Handle);
                AttachThreadInput(GetCurrentThreadId(), thread, false);
                for (int i = 0; i < 10; i++) { Application.DoEvents(); Thread.Sleep(50); }
                if (GetForegroundWindow() == window) Console.WriteLine("the client is still in front");
            }
            else if (words[0] == "layout") {
                layout = LoadKeyboardLayout(words[1], 0);
                PostMessage(window, 0x50, IntPtr.Zero, layout);
                Thread.Sleep(300);
            }
            else foreach (string word in words) {
                uint scan = uint.Parse(word.TrimEnd('+', '-'), NumberStyles.HexNumber);
                bool extended = scan >= 0x100, down = word.EndsWith("+");
                if (post) PostKey(scan & 0xff, extended, down);
                else {
                    keybd_event(0, (byte)scan, 8u | (extended ? 1u : 0) | (down ? 0u : 2u), UIntPtr.Zero);
                    Thread.Sleep(30);
                }
            }
            Console.WriteLine("ok");
        }
    }

    public static void Run(string what, string argument) {
        Exception error = null;
        // On a new thread: SetThreadDesktop refuses one that has windows
        var worker = new Thread(() => {
            SetThreadDpiAwarenessContext((IntPtr)(-4)); // per monitor: real pixels
            try { if (what == "field") Field(argument); else Type(what == "post", argument); }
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
