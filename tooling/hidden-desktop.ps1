# Runs a program on a separate Windows desktop: it gets a real window and GPU, but nobody sees it and it can't take the focus.
#   powershell -File tooling/hidden-desktop.ps1 <program> [arguments]
# With REMOTE_ULTRA_TEST_VISIBLE=1 it uses the user's own desktop: a program can't get the keyboard on a hidden one.
# It ends with the last process that the program started. Killing this script kills them all.
$ErrorActionPreference = 'Stop'
Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Text;

public static class HiddenDesktop {
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct StartupInfo {
        public int cb; public string reserved, desktop, title;
        public int x, y, xSize, ySize, xChars, yChars, fill, flags;
        public short show, reserved2; public IntPtr reserved3, stdIn, stdOut, stdErr;
    }
    [StructLayout(LayoutKind.Sequential)]
    struct ProcessInfo { public IntPtr process, thread; public int pid, tid; }
    [StructLayout(LayoutKind.Sequential)]
    struct JobLimits {
        public long processTime, jobTime; public uint flags; public UIntPtr minSet, maxSet;
        public uint processes; public UIntPtr affinity; public uint priority, scheduling;
        public ulong io1, io2, io3, io4, io5, io6; public UIntPtr processMemory, jobMemory, peakProcess, peakJob;
    }

    [DllImport("user32", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr CreateDesktop(string name, IntPtr device, IntPtr mode, int flags, uint access, IntPtr security);
    [DllImport("kernel32", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool CreateProcess(string app, StringBuilder line, IntPtr a, IntPtr b, bool inherit, uint flags, IntPtr env, string dir, ref StartupInfo si, out ProcessInfo pi);
    [DllImport("kernel32", SetLastError = true)] static extern IntPtr CreateJobObject(IntPtr security, string name);
    [DllImport("kernel32", SetLastError = true)] static extern bool SetInformationJobObject(IntPtr job, int kind, ref JobLimits limits, int size);
    [DllImport("kernel32", SetLastError = true)] static extern bool AssignProcessToJobObject(IntPtr job, IntPtr process);
    [DllImport("kernel32", SetLastError = true)] static extern bool QueryInformationJobObject(IntPtr job, int kind, int[] info, int size, IntPtr returned);
    [DllImport("kernel32")] static extern IntPtr GetStdHandle(int which);
    [DllImport("kernel32")] static extern uint ResumeThread(IntPtr thread);
    [DllImport("kernel32")] static extern uint WaitForSingleObject(IntPtr handle, uint ms);
    [DllImport("kernel32")] static extern bool GetExitCodeProcess(IntPtr process, out int code);
    [DllImport("kernel32")] static extern bool TerminateProcess(IntPtr process, uint code);

    static void Check(bool ok) { if (!ok) throw new Win32Exception(Marshal.GetLastWin32Error()); }

    public static int Run(string commandLine) {
        const uint GenericAll = 0x10000000, Suspended = 0x4, KillOnJobClose = 0x2000;
        const int UseStdHandles = 0x100, ExtendedLimits = 9;
        string name = null;
        if (Environment.GetEnvironmentVariable("REMOTE_ULTRA_TEST_VISIBLE") != "1") {
            name = "remote-ultra-" + System.Diagnostics.Process.GetCurrentProcess().Id;
            Check(CreateDesktop(name, IntPtr.Zero, IntPtr.Zero, 0, GenericAll, IntPtr.Zero) != IntPtr.Zero);
        }

        IntPtr job = CreateJobObject(IntPtr.Zero, null);
        Check(job != IntPtr.Zero);
        var limits = new JobLimits { flags = KillOnJobClose };
        Check(SetInformationJobObject(job, ExtendedLimits, ref limits, Marshal.SizeOf(limits)));

        var si = new StartupInfo { desktop = name, flags = UseStdHandles, stdIn = GetStdHandle(-10), stdOut = GetStdHandle(-11), stdErr = GetStdHandle(-12) };
        si.cb = Marshal.SizeOf(si);
        ProcessInfo pi;
        Check(CreateProcess(null, new StringBuilder(commandLine), IntPtr.Zero, IntPtr.Zero, true, Suspended, IntPtr.Zero, null, ref si, out pi));
        // Suspended until it is in the job, so it can't outlive this script
        if (!AssignProcessToJobObject(job, pi.process)) { int e = Marshal.GetLastWin32Error(); TerminateProcess(pi.process, 1); throw new Win32Exception(e); }
        ResumeThread(pi.thread);
        WaitForSingleObject(pi.process, 0xFFFFFFFF);
        int code;
        GetExitCodeProcess(pi.process, out code);
        // A stream that reconnects goes on in a new process. JobObjectBasicAccountingInformation, field ActiveProcesses.
        var accounting = new int[12];
        do {
            System.Threading.Thread.Sleep(100);
            Check(QueryInformationJobObject(job, 1, accounting, 48, IntPtr.Zero));
        } while (accounting[10] > 0);
        return code;
    }
}
'@
$line = ($args | ForEach-Object { if ($_ -match '[\s]') { '"' + $_ + '"' } else { $_ } }) -join ' '
exit [HiddenDesktop]::Run($line)
