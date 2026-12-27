# What e2e-secure-desktop.mjs does with Windows itself. It adds an administrator and changes how Windows signs in:
# only for a throwaway machine.
#   powershell -File tooling/secure-desktop.ps1 prepare <user> <password> <file> | state | leave | lock | elevate | ask | dontask | signout
param([Parameter(Mandatory)][string]$Action, [string]$User, [string]$Password, [string]$File)
$ErrorActionPreference = 'Stop'
if ($env:RUNNER_ENVIRONMENT -ne 'github-hosted') { throw 'Only for a throwaway machine' }
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;

public static class Sessions {
    [DllImport("kernel32")] public static extern int WTSGetActiveConsoleSessionId();
    [DllImport("wtsapi32", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool WTSQuerySessionInformation(IntPtr server, int session, int kind, out IntPtr data, out int size);

    public static string User(int session) {
        IntPtr data; int size;
        return WTSQuerySessionInformation(IntPtr.Zero, session, 5, out data, out size) ? Marshal.PtrToStringUni(data) : "";
    }
    // WTSINFOEX: Level, padding, SessionId, SessionState, SessionFlags, which is 0 for a locked session
    public static bool Locked(int session) {
        IntPtr data; int size;
        return WTSQuerySessionInformation(IntPtr.Zero, session, 25, out data, out size) && Marshal.ReadInt32(data, 16) == 0;
    }
}
'@
$policies = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\System'
$console = [Sessions]::WTSGetActiveConsoleSessionId()
switch ($Action) {
    'prepare' {
        New-LocalUser $User -Password (ConvertTo-SecureString $Password -AsPlainText -Force) -PasswordNeverExpires | Out-Null
        Add-LocalGroupMember -SID S-1-5-32-544 -Member $User
        # Nobody is signed in on their own, and the sign-in screen asks for the name instead of listing people
        $winlogon = 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Winlogon'
        foreach ($name in 'AutoAdminLogon', 'ForceAutoLogon') { Set-ItemProperty $winlogon $name '0' }
        # A server asks for Ctrl+Alt+Del; here only between 'ask' and 'dontask'
        foreach ($name in 'DisableCAD', 'dontdisplaylastusername', 'PromptOnSecureDesktop') { Set-ItemProperty $policies $name 1 -Type DWord }
        $who = New-ScheduledTaskPrincipal -UserId $User -LogonType Interactive -RunLevel Limited
        $lock = New-ScheduledTaskAction -Execute rundll32.exe -Argument 'user32.dll,LockWorkStation'
        $elevate = New-ScheduledTaskAction -Execute powershell.exe `
            -Argument "-NoProfile -Command `"Start-Process cmd.exe -Verb RunAs -ArgumentList '/c whoami /groups > $File'`""
        Register-ScheduledTask -TaskName e2e-lock -Action $lock -Principal $who | Out-Null
        Register-ScheduledTask -TaskName e2e-elevate -Action $elevate -Principal $who | Out-Null
    }
    'state' {
        [pscustomobject]@{
            session = $console
            user = [Sessions]::User($console)
            locked = [Sessions]::Locked($console)
            host = @(Get-Process sunshine -ErrorAction SilentlyContinue | ForEach-Object SessionId)
            programs = @(Get-Process explorer, consent, LogonUI -ErrorAction SilentlyContinue | Where-Object SessionId -EQ $console | ForEach-Object Name)
        } | ConvertTo-Json -Compress
    }
    # This session goes on without a screen, and a new one, with nobody in it, gets the console
    'leave' { tsdiscon $console; if ($LASTEXITCODE) { throw "tsdiscon: $LASTEXITCODE" } }
    'lock' { Start-ScheduledTask e2e-lock }
    'elevate' {
        # Only now: Windows itself starts a program with more rights when somebody signs in, and would ask then
        Set-ItemProperty $policies ConsentPromptBehaviorAdmin 2 -Type DWord
        Start-ScheduledTask e2e-elevate
    }
    'ask' { Set-ItemProperty $policies DisableCAD 0 -Type DWord }
    'dontask' { Set-ItemProperty $policies DisableCAD 1 -Type DWord }
    'signout' { logoff $console; if ($LASTEXITCODE) { throw "logoff: $LASTEXITCODE" } }
    default { throw "Unknown action $Action" }
}
