# The whole update, as somebody without administrator rights goes through it: the installed client finds the next version in a
# feed signed by sign-update.sh, asks, downloads, checks, and Windows asks for an administrator. Before that, all that must
# change nothing: downloads, folders and feeds that are not right, a stream from this computer, and two times "no".
# It adds users, relaxes the permission prompt and installs a service: only for a throwaway machine with a desktop.
#   pwsh test-update.ps1 -Older <.msi with the client of update-client.ps1> -Newer <.msi> -Feed <folder made by update-client.ps1>
#     -StockClient <Moonlight.exe>
param([string]$Older, [string]$Newer, [string]$Feed, [string]$StockClient, [string]$AnswerPrompt)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\..\..\sunshine\tests\remote_ultra\stock.ps1"
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, System.Windows.Forms, System.Drawing

# The windows of a program, as assistive technology sees them
function Get-Elements([int[]]$Ids) {
    foreach ($id in $Ids) {
        $condition = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ProcessIdProperty, $id)
        foreach ($window in [Windows.Automation.AutomationElement]::RootElement.FindAll('Children', $condition)) {
            $window
            $window.FindAll('Descendants', [Windows.Automation.Condition]::TrueCondition)
        }
    }
}
function Get-Texts([int[]]$Ids) { @(Get-Elements $Ids | ForEach-Object { $_.Current.Name }) -join "`n" }
function Invoke-Button([int[]]$Ids, [string]$Name) {
    $button = Get-Elements $Ids | Where-Object { $_.Current.Name -eq $Name -and $_.Current.ControlType.ProgrammaticName -eq 'ControlType.Button' } | Select-Object -First 1
    if (-not $button) { return $false }
    $button.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
    $true
}
function Save-Screen {
    $area = [Windows.Forms.SystemInformation]::VirtualScreen
    $image = [Drawing.Bitmap]::new($area.Width, $area.Height)
    [Drawing.Graphics]::FromImage($image).CopyFromScreen($area.Location, [Drawing.Point]::Empty, $area.Size)
    $image.Save("$work\failure.png")
}

# In a process of the system's own: Windows lets no other program type into its permission prompt
if ($AnswerPrompt) {
    Start-Transcript "$work\prompt.log" | Out-Null
    $windows = Add-Type -PassThru -Name Windows -Namespace Test -MemberDefinition @'
[DllImport("user32", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindow(string kind, string title);
[DllImport("user32")] public static extern IntPtr GetForegroundWindow();
'@
    # Not over the elements, as in the client: the list of windows leaves this one out
    $prompt = { $windows::FindWindow([NullString]::Value, 'User Account Control') }
    Wait-For 'the prompt' { (& $prompt) -ne [IntPtr]::Zero -and (& $prompt) -eq $windows::GetForegroundWindow() }
    Start-Sleep 2 # until it takes keys
    # The administrator made last is the one it proposes
    [Windows.Forms.SendKeys]::SendWait($(if ($AnswerPrompt -eq 'Yes') { "$(Get-Content "$work\admin.txt"){ENTER}" } else { '{ESC}' }))
    Wait-For "answered $AnswerPrompt" { (& $prompt) -eq [IntPtr]::Zero }
    exit
}

Add-Type @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Text;
public static class AsSystem {
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct StartupInfo {
        public int cb; public string reserved, desktop, title;
        public int x, y, xSize, ySize, xChars, yChars, fill, flags;
        public short show, reserved2; public IntPtr reserved3, stdIn, stdOut, stdErr;
    }
    [StructLayout(LayoutKind.Sequential)] struct ProcessInfo { public IntPtr process, thread; public int pid, tid; }
    [DllImport("kernel32", SetLastError = true)] static extern IntPtr OpenProcess(uint access, bool inherit, int pid);
    [DllImport("advapi32", SetLastError = true)] static extern bool OpenProcessToken(IntPtr process, uint access, out IntPtr token);
    [DllImport("advapi32", SetLastError = true)] static extern bool DuplicateTokenEx(IntPtr token, uint access, IntPtr security, int level, int type, out IntPtr copy);
    [DllImport("advapi32", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool CreateProcessWithTokenW(IntPtr token, uint logon, string app, StringBuilder line, uint flags, IntPtr env, string dir, ref StartupInfo si, out ProcessInfo pi);
    static void Check(bool ok) { if (!ok) throw new Win32Exception(Marshal.GetLastWin32Error()); }
    // With the token of this program, which runs as the system in the session of the desktop
    public static int Start(int like, string commandLine) {
        IntPtr token, copy;
        IntPtr process = OpenProcess(0x1000, false, like);
        Check(process != IntPtr.Zero);
        Check(OpenProcessToken(process, 0x2, out token));
        Check(DuplicateTokenEx(token, 0x2000000, IntPtr.Zero, 2, 1, out copy));
        var si = new StartupInfo { desktop = "winsta0\\default" };
        si.cb = Marshal.SizeOf(si);
        ProcessInfo pi;
        Check(CreateProcessWithTokenW(copy, 0, null, new StringBuilder(commandLine), 0x08000000, IntPtr.Zero, null, ref si, out pi));
        return pi.pid;
    }
}
'@
$session = (Get-Process -Id $PID).SessionId
function Start-Answer([string]$Answer) {
    [Diagnostics.Process]::EnterDebugMode()
    $like = (Get-Process winlogon | Where-Object SessionId -EQ $session).Id
    # It starts without our environment
    $command = "`$env:RUNNER_ENVIRONMENT = '$env:RUNNER_ENVIRONMENT'; `$env:RUNNER_TEMP = '$env:RUNNER_TEMP'; & '$PSCommandPath' -AnswerPrompt $Answer"
    [AsSystem]::Start($like, "`"$((Get-Process -Id $PID).Path)`" -NoProfile -Command `"$command`"") | Out-Null
}
function New-User([string]$Name, [string]$Group) {
    $password = "Aa1!$(New-Guid)"
    New-LocalUser $Name -Password (ConvertTo-SecureString $password -AsPlainText -Force) -PasswordNeverExpires | Out-Null
    Add-LocalGroupMember -SID $Group -Member $Name
    $password
}

$client = "$ourDir\client\Moonlight.exe"
$name = 'visitor'
$site = "$work\site"
$requests = "$work\requests.txt"

# What GitHub does: the latest release sends on to its version. A file called "cut" makes it break off the installer half way.
function Start-Site {
    New-Item -ItemType Directory -Force $site | Out-Null
    @'
const http = require('http'), fs = require('fs'), [,, site, log] = process.argv;
http.createServer((req, res) => {
  fs.appendFileSync(log, req.url + '\n');
  const name = req.url.split('/').pop();
  if (req.url.startsWith('/ours/releases/latest/download/')) {
    res.writeHead(302, { Location: '/ours/releases/download/v0/' + name }).end();
    return;
  }
  const file = site + '/' + name;
  if (!req.url.startsWith('/ours/releases/download/') || !fs.existsSync(file)) { res.writeHead(404).end(); return; }
  const data = fs.readFileSync(file);
  res.writeHead(200, { 'Content-Length': data.length });
  if (name.endsWith('.msi') && fs.existsSync(site + '/cut')) res.write(data.subarray(0, data.length / 2), () => res.destroy());
  else res.end(data);
}).listen(8098, '127.0.0.1');
'@ | Set-Content "$work\site.cjs"
    Start-Process node -PassThru -WindowStyle Hidden -ArgumentList "`"$work\site.cjs`" `"$site`" `"$requests`""
}
# Signs the newer installer as a release does, but as this version and with this key
function Publish-Feed([string]$Version, [string]$Folder = $Feed) {
    $copy = "$work\signing"
    New-Item -ItemType Directory -Force "$copy\packaging", "$copy\moonlight-qt\app" | Out-Null
    Copy-Item "$PSScriptRoot\..\sign-update.sh", "$Feed\brand.json" "$copy\packaging"
    [IO.File]::WriteAllText("$copy\moonlight-qt\app\version.txt", $Version)
    $env:UPDATE_KEY = Get-Content "$Folder\key.pem" -Raw
    # jq for Windows ends its lines as Windows does unless told not to
    & "$env:ProgramFiles\Git\bin\bash.exe" -c 'jq() { command jq -b "$@"; }; export -f jq; "$@"' - "$copy\packaging\sign-update.sh".Replace('\', '/') $installer.Replace('\', '/') "$Folder\updates.json".Replace('\', '/')
    if ($LASTEXITCODE) { throw 'The feed was not signed' }
    $env:UPDATE_KEY = $null
}
function Get-Client { Get-Process Moonlight -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $client } }
# As if a day had passed since the last look
function Open-Client {
    Remove-ItemProperty $settings lastupdatecheck -ErrorAction Ignore
    Set-Content $requests ''
    # Without them the client would look for its folders in our profile
    Start-Process $client -Credential $visitor -LoadUserProfile -WorkingDirectory (Split-Path $client) -RedirectStandardError "$work\client-$((Get-Date).Ticks).log" -Environment @{
        USERNAME = $name; USERPROFILE = $profileDir; APPDATA = "$profileDir\AppData\Roaming"; LOCALAPPDATA = "$profileDir\AppData\Local"
        TEMP = "$profileDir\AppData\Local\Temp"; TMP = "$profileDir\AppData\Local\Temp"
    }
}
function Get-Owner($Process) { (Get-CimInstance Win32_Process -Filter "ProcessId=$($Process.Id)" | Invoke-CimMethod -MethodName GetOwner).User }
function Close-Client {
    Get-Client | Stop-Process -Force
    Wait-For 'the client is closed' { -not (Get-Client) }
}
function Wait-Offer {
    Wait-For "version $newVersion is offered" { (Get-Texts (Get-Client).Id) -match "$([regex]::Escape("$($brand.name) $newVersion")) is available" }
}
# The installer, or what waits for it
function Test-Installing {
    [bool](Get-CimInstance Win32_Process -Filter "(Name='msiexec.exe' OR Name='powershell.exe') AND CommandLine LIKE '%REOPEN%'")
}
function Get-Settings {
    $values = Get-ItemProperty $settings
    ($values.PSObject.Properties | Where-Object Name -In 'certificate', 'key', 'uniqueid', 'bitrate' | ForEach-Object { "$($_.Name)=$($_.Value)" }) -join "`n"
}
function Assert-Unchanged {
    Assert-Version $Older
    Assert ((Get-FileHash $client).Hash -eq $clientHash -and -not (Get-ChildItem $downloads)) 'the same client, and no download is left'
    Assert ((Get-State $ourService) -eq 'Running' -and (Get-HostInfo) -eq $info) 'the host goes on'
}
function Test-NoOffer([string]$What, [bool]$Signed = $true) {
    Write-Host $What
    Open-Client
    Wait-For 'the feed and its signature were read' { (Get-Content $requests -Raw) -match 'v0/\S+\.json\.sig' }
    Start-Sleep 3 # an offer takes a moment
    $texts = Get-Texts (Get-Client).Id
    Assert ($texts -match 'Computers' -and $texts -notmatch 'is available') 'nothing is offered'
    Close-Client
    $said = Get-ChildItem "$work\client-*.log" | Select-Object -Last 1 | Select-String 'not signed with our key' -Quiet
    Assert ([bool]$said -ne $Signed) "the signature is $(if (-not $Signed) { 'not ' })ours"
    Assert-Unchanged
}
function Test-Failure([string]$What, [bool]$Begun = $true) {
    Write-Host $What
    Open-Client
    Wait-Offer
    Assert (Invoke-Button (Get-Client).Id 'Yes') 'the user says yes'
    Wait-For 'the client says that it failed' { (Get-Texts (Get-Client).Id) -match 'The update could not be installed' }
    Assert (((Get-Content $requests -Raw) -match '\.msi') -eq $Begun) "a download was $(if (-not $Begun) { 'not ' })begun"
    Assert (-not (Get-Process consent -ErrorAction SilentlyContinue)) 'Windows was not asked'
    Close-Client
    Assert-Unchanged
}

try {
    $policies = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\System'
    Get-ItemProperty $policies | Select-Object EnableLUA, Consent*, PromptOnSecureDesktop | Out-String | Write-Host
    Assert ((Get-ItemProperty $policies).EnableLUA -eq 1) 'Windows asks before it installs'
    Set-ItemProperty $policies PromptOnSecureDesktop 0 # its own desktop, where no test can reach it
    Set-ItemProperty $policies ConsentPromptBehaviorUser 3 # as Windows comes: asks for the password of an administrator

    if (Get-Entries) { Invoke-Msi '/x' $Newer }
    Remove-Item "$ourDir\config" -Recurse -Force -ErrorAction Ignore
    Write-Host 'The older version, with a paired host'
    Invoke-Msi '/i' $Older
    Assert ((Invoke-HostTool 'on') -eq 0) 'the host is turned on'
    Wait-For 'the host runs' { Test-Path "$ourDir\config\credentials\cacert.pem" }
    Stop-Service $ourService
    & "$ourDir\sunshine.exe" --creds tester (New-Guid) | Out-Null
    Add-PairedClient $ourDir
    Add-Content "$ourDir\config\sunshine.conf" 'sunshine_name = Living room'
    Start-Service $ourService
    Wait-For 'the host knows the client' { "$(Get-HostInfo)".StartsWith('1 ') }
    $info = Get-HostInfo
    $clientHash = (Get-FileHash $client).Hash

    New-User 'keeper' 'S-1-5-32-544' | Set-Content "$work\admin.txt"
    $visitor = [pscredential]::new($name, (ConvertTo-SecureString (New-User $name 'S-1-5-32-545') -AsPlainText -Force))
    # Keeps the user's settings loaded
    Start-Process cmd -Credential $visitor -LoadUserProfile -WindowStyle Hidden -WorkingDirectory C:\ -ArgumentList '/c ping -n 7200 127.0.0.1 > nul'
    $sid = (Get-LocalUser $name).SID.Value
    $settings = "Registry::HKEY_USERS\$sid\Software\$($brand.name)\$($brand.name)"
    Wait-For 'the user has a profile' { Test-Path "Registry::HKEY_USERS\$sid\Software" }
    $profileDir = (Get-ItemProperty "HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\ProfileList\$sid").ProfileImagePath
    $downloads = "$profileDir\AppData\Local\$($brand.name)\$($brand.name)\updates"

    $newVersion = (Get-Content "$PSScriptRoot\..\..\moonlight-qt\app\version.txt" -Raw).Trim()
    $server = Start-Site
    $installer = "$site\$($brand.slug)-$newVersion-windows-x64.msi"
    Copy-Item $Newer $installer
    Publish-Feed $newVersion
    $stranger = (New-Item -ItemType Directory "$work\stranger").FullName
    openssl genpkey -algorithm ed25519 -out "$stranger\key.pem"
    openssl pkey -in "$stranger\key.pem" -pubout -outform DER -out "$stranger\key.der"
    $updates = Get-Content "$Feed\updates.json" -Raw | ConvertFrom-Json
    $updates.publicKeys = @([Convert]::ToBase64String([IO.File]::ReadAllBytes("$stranger\key.der")[-32..-1]))
    $updates | ConvertTo-Json | Set-Content "$stranger\updates.json"

    Write-Host 'The user says no to the client'
    Open-Client
    Wait-Offer
    Assert ((Get-Owner (Get-Client)) -eq $name) "it is $name's client"
    Assert (Invoke-Button (Get-Client).Id 'No') 'no'
    Start-Sleep 3 # a download would first ask the host
    Assert ((Get-Content $requests -Raw) -notmatch '\.msi') 'nothing is downloaded'
    Set-ItemProperty $settings bitrate 12345
    Close-Client
    New-Item -ItemType Directory -Force $downloads | Out-Null
    Assert-Unchanged
    $own = Get-Settings
    Assert ($own -match 'bitrate=12345' -and $own -match 'certificate=.') 'the client has settings, and a key to pair with'

    Set-Content "$site\cut" ''
    Test-Failure 'A download that breaks off'
    Remove-Item "$site\cut"

    $bytes = [IO.File]::ReadAllBytes($installer)
    $bytes[$bytes.Length / 2] = $bytes[$bytes.Length / 2] -bxor 1
    [IO.File]::WriteAllBytes($installer, $bytes)
    Test-Failure 'An installer in which one bit was changed'
    Copy-Item $Newer $installer

    icacls $downloads /deny "${name}:(WD,AD)" | Out-Null
    Test-Failure 'A folder in which the user must not write' $false
    icacls $downloads /remove:d $name | Out-Null

    "create vdisk file=`"$work\small.vhd`" maximum=16", 'attach vdisk', 'create partition primary', 'format fs=ntfs quick', 'assign letter=R', "assign mount=`"$downloads`"" |
        Set-Content "$work\attach.txt"
    diskpart /s "$work\attach.txt" | Write-Host
    icacls R:\ /grant "${name}:(OI)(CI)F" | Out-Null
    Test-Failure 'A full disk'
    "select vdisk file=`"$work\small.vhd`"", 'select partition 1', "remove mount=`"$downloads`"", 'remove letter=R', 'detach vdisk' | Set-Content "$work\detach.txt"
    diskpart /s "$work\detach.txt" | Write-Host

    Write-Host 'Somebody uses this computer from another one'
    Open-Client
    Wait-Offer
    Stop-Service $ourService # the test's own host takes its place, with the installed program
    $flag = "$work\streaming"
    # A stock client: ours would also leave a mark on this computer, and then the host's answer would not be needed
    @"
import { existsSync, writeFileSync } from 'node:fs';
import { setTimeout as sleep } from 'node:timers/promises';
import { stream } from '$(([uri](Convert-Path "$PSScriptRoot\..\..\tooling\e2e-stream.mjs")).AbsoluteUri)';
const [,, flag, host, client] = process.argv;
await stream({ seconds: 1, codec: 'H.264', encoder: 'software', decoder: 'software', host, client, stockClient: true, port: 47989, onStreaming: async () => {
  writeFileSync(flag, '');
  while (existsSync(flag)) await sleep(250);
} });
"@ | Set-Content "$work\stream.mjs"
    $stream = Start-Process node -PassThru -NoNewWindow -ArgumentList "`"$work\stream.mjs`" `"$flag`" `"$ourDir\sunshine.exe`" `"$StockClient`""
    Wait-For 'the stream runs' { if ($stream.HasExited) { throw 'It ended' }; Test-Path $flag }
    Assert (Invoke-Button (Get-Client).Id 'Yes') 'the user says yes'
    Wait-For 'the client says that it has to wait' { (Get-Texts (Get-Client).Id) -match 'has to wait until nobody uses this computer' }
    Assert ((Get-Content $requests -Raw) -notmatch '\.msi') 'nothing is downloaded'
    Close-Client
    Open-Client
    Wait-For 'a client that is opened now shows its window' { (Get-Texts (Get-Client).Id) -match 'Computers' }
    Start-Sleep 3 # as long as an offer may take
    Assert ((Get-Content $requests -Raw).Trim() -eq '') 'it does not even look'
    Remove-Item $flag
    $stream.WaitForExit()
    Assert ($stream.ExitCode -eq 0) 'the stream was not disturbed'
    Close-Client
    Start-Service $ourService
    Wait-For 'the host is back' { (Get-HostInfo) -eq $info }
    Assert-Unchanged

    Publish-Feed $newVersion $stranger
    Test-NoOffer 'A feed signed with another key' $false
    Publish-Feed '0.0.1'
    Test-NoOffer 'The feed of the installed version, sent again'
    Publish-Feed '0.0.0'
    Test-NoOffer 'The feed of an older version'
    Publish-Feed $newVersion

    Write-Host 'The user says no to Windows'
    Open-Client
    Wait-Offer
    $asked = (Get-Client).Id
    Start-Answer 'No'
    Assert (Invoke-Button $asked 'Yes') 'the user says yes to the client'
    Wait-For 'Windows was asked' { (Get-Content "$work\prompt.log" -Raw -ErrorAction Ignore) -match 'answered No' }
    Assert (-not (Get-Process -Id $asked -ErrorAction Ignore)) 'the client had closed'
    Wait-For 'it opens again, and says that nothing was installed' { (Get-Texts (Get-Client).Id) -match 'The update could not be installed' }
    Assert ((Get-Owner (Get-Client)) -eq $name) "it is $name's, without rights of an administrator"
    Wait-For 'the installer is gone' { -not (Test-Installing) }
    # Another message, about the missing decoder, has the same button
    Wait-For 'the user closes the message' {
        Invoke-Button (Get-Client).Id 'OK' | Out-Null
        $texts = Get-Texts (Get-Client).Id
        $texts -match 'Computers' -and $texts -notmatch 'The update could not'
    }
    Close-Client

    Write-Host 'The next day the user says yes'
    Open-Client
    Wait-Offer
    Assert ((Get-Texts (Get-Client).Id) -notmatch 'The update could not') 'it does not say it again'
    Assert-Unchanged
    $config = Get-Hashes $ourDir
    Remove-Item "$work\prompt.log"
    Start-Answer 'Yes'
    Assert (Invoke-Button (Get-Client).Id 'Yes') 'the user says yes to the client'
    Wait-For 'the client closes' { -not (Get-Client) }
    Wait-For 'the installer is done, and the client opens again' { Get-Client }
    Wait-For 'the installer is gone' { -not (Test-Installing) }
    Assert-Version $Newer
    Assert ((Get-Item $client).VersionInfo.ProductVersion -match "^$([regex]::Escape($newVersion))") "the client is version $newVersion"
    Assert ((Get-Owner (Get-Client)) -eq $name) "it is $name's again, without rights of an administrator"
    Wait-For 'it shows its window' { (Get-Texts (Get-Client).Id) -match 'Computers' }
    Assert (@(Get-Client).Count -eq 1 -and (Get-Texts (Get-Client).Id) -notmatch 'The update could not') 'once, and without an error'
    Close-Client
    Assert ((Get-Settings) -eq $own) "the client's settings and its key are the same"
    Wait-For 'the host runs again, with its pairing' { (Get-State $ourService) -eq 'Running' -and (Get-HostInfo) -eq $info }
    Assert ((Get-Service $ourService).StartType -eq 'Automatic' -and (Get-RunningHost) -eq "$ourDir\sunshine.exe") 'it is ours, and starts with Windows'
    Assert ((Get-Hashes $ourDir) -eq $config) "the host's settings are the same"

    Write-Host 'The same version, downloaded by hand, changes what was chosen'
    $choice = "HKLM:\Software\$($brand.name)\$($brand.name)"
    Invoke-Msi '/i' $installer 'ADDLOCAL=Offline'
    Assert ((Get-ItemProperty $choice).contactinternet -eq 0) 'no servers on the internet'
    Invoke-Msi '/i' $installer 'REMOVE=Offline'
    Assert ($null -eq (Get-ItemProperty $choice -ErrorAction Ignore).contactinternet) 'and back'
    Assert ((Get-State $ourService) -eq 'Running' -and (Get-HostInfo) -eq $info) 'the host goes on'
    Assert-Version $Newer
    Write-Host 'All passed'
} catch {
    Save-Screen
    Write-Host '== windows'
    Get-Elements @(Get-Process Moonlight, consent, msiexec -ErrorAction SilentlyContinue | ForEach-Object Id) |
        ForEach-Object { "$($_.Current.ProcessId) $($_.Current.ControlType.ProgrammaticName) '$($_.Current.Name)'" } | Write-Host
    foreach ($log in @("$work\prompt.log", $requests) + @(Get-ChildItem "$work\client-*.log" | Select-Object -Last 2 | ForEach-Object FullName)) {
        Write-Host "== $log"
        Get-Content $log -ErrorAction SilentlyContinue | Where-Object { $_ -notmatch ' - (FFmpeg|SDL)' } | Select-Object -Last 60
    }
    Show-Logs
    throw
} finally {
    if ($server) { $server | Stop-Process -Force }
}
