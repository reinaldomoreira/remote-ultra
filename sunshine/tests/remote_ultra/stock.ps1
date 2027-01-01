# What the tests with installed programs share. To be dot-sourced, and only on a throwaway machine.
if ($env:RUNNER_ENVIRONMENT -ne 'github-hosted') { throw 'Only for a throwaway machine' }
# Restart Manager off: GitHub's own process (provjobd) opens every new program for some seconds; msiexec would end it for that, and the machine is lost
reg.exe add HKLM\SOFTWARE\Policies\Microsoft\Windows\Installer /v DisableAutomaticApplicationShutdown /t REG_DWORD /d 1 /f | Out-Null; if ($LASTEXITCODE) { throw "reg.exe exited with $LASTEXITCODE" }

$brand = Get-Content "$PSScriptRoot\..\..\..\packaging\brand.json" -Raw | ConvertFrom-Json
$stockService = 'SunshineService'
$ourService = $brand.windowsService
$stockDir = "$env:ProgramFiles\Sunshine"
$ourDir = "$env:ProgramFiles\$($brand.name)"
$work = Join-Path $env:RUNNER_TEMP 'beside-stock'
New-Item -ItemType Directory -Force $work | Out-Null

function Assert($Condition, [string]$What) { if (-not $Condition) { throw "FAILED: $What" }; Write-Host "  ok: $What" }
function Wait-For([string]$What, [scriptblock]$Test) {
    $deadline = (Get-Date).AddSeconds(90)
    while (-not (& $Test)) {
        if ((Get-Date) -gt $deadline) { throw "FAILED: $What (no result after 90 seconds)" }
        Start-Sleep 1
    }
    Write-Host "  ok: $What"
}
function Start-Msi([string]$Action, [string]$Msi, [string]$Options) {
    (Start-Process msiexec -Wait -PassThru -ArgumentList "$Action `"$(Convert-Path $Msi)`" /qn /norestart /l*v `"$work\msi.log`" $Options").ExitCode
}
function Invoke-Msi([string]$Action, [string]$Msi, [string]$Options) {
    $code = Start-Msi $Action $Msi $Options
    if ($code -notin 0, 3010) { Get-Content "$work\msi.log" -Tail 60; throw "msiexec $Action exited with $code" }
}
# Turns our installed host on or off, as the app does, and returns the exit code
function Invoke-HostTool([string]$Arguments) {
    # Not -Wait: that also waits for the installer of the driver, which the tool may leave behind
    $tool = Start-Process "$ourDir\tools\remote_ultra_host.exe" $Arguments -PassThru -WindowStyle Hidden
    $null = $tool.Handle # without it there is no exit code
    if (-not $tool.WaitForExit(180000)) { throw "remote_ultra_host.exe $Arguments did not end" }
    $tool.ExitCode
}
# A publisher that Windows doesn't know makes it ask, and nobody is here to answer
function Add-DriverPublisher([string]$HostDir) {
    $signature = Get-AuthenticodeSignature "$HostDir\drivers\virtual-display\MttVDD.cat"
    if ($signature.SignerCertificate.Thumbprint -ne '3CF8CF26D8BA266C3A483AB7D26D4A818E317D76') { throw 'Not the publisher we expect' }
    $store = [Security.Cryptography.X509Certificates.X509Store]::new('TrustedPublisher', 'LocalMachine')
    $store.Open('ReadWrite')
    $store.Add($signature.SignerCertificate)
    $store.Close()
}
function Get-Entries {
    @(Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*' | Where-Object DisplayName -EQ $brand.name)
}
function Assert-Version([string]$Msi) {
    $installer = New-Object -ComObject WindowsInstaller.Installer
    $version = $installer.OpenDatabase((Convert-Path $Msi), 0).OpenView("SELECT Value FROM Property WHERE Property='ProductVersion'")
    $version.Execute()
    $version = $version.Fetch().StringData(1)
    $entries = Get-Entries
    Assert ($entries.Count -eq 1 -and $entries[0].DisplayVersion -eq $version) "one entry in Apps, version $version"
}
function Get-State([string]$Name) { (Get-Service $Name -ErrorAction SilentlyContinue).Status }
# Not the logs, which every start replaces
function Get-Hashes([string]$Dir) {
    (Get-ChildItem "$Dir\config" -Recurse -File -Force | Where-Object Name -NotMatch '\.log' | Sort-Object FullName | Get-FileHash |
        ForEach-Object { "$($_.Path) $($_.Hash)" }) -join "`n"
}
# What the paired client sees: whether it is paired, the host's identity and its certificate
function Get-HostInfo {
    $js = @'
const [,, dir] = process.argv, fs = require('fs');
const req = require('https').get({ host: '127.0.0.1', port: 47984, path: '/serverinfo?uniqueid=0123456789ABCDEF', timeout: 5000,
  key: fs.readFileSync(dir + '/client.key'), cert: fs.readFileSync(dir + '/client.pem'), rejectUnauthorized: false }, (res) => {
  const cert = res.socket.getPeerCertificate().fingerprint256;
  let text = '';
  res.on('data', (part) => { text += part; });
  res.on('end', () => console.log(`${/<PairStatus>(\d)/.exec(text)?.[1]} ${/<uniqueid>([^<]*)/.exec(text)?.[1]} ${cert}`));
});
req.on('timeout', () => req.destroy(new Error('no answer')));
req.on('error', () => process.exit(1));
'@
    Set-Content "$work\info.cjs" $js
    node "$work\info.cjs" $work
}
function Get-RunningHost { (Get-Process sunshine -ErrorAction SilentlyContinue).Path }
# Pairs the client of Get-HostInfo with the host in this folder, which must have run once and be stopped
function Add-PairedClient([string]$Dir) {
    $key = [Security.Cryptography.RSA]::Create(2048)
    $request = [Security.Cryptography.X509Certificates.CertificateRequest]::new('CN=NVIDIA GameStream Client', $key, 'SHA256', [Security.Cryptography.RSASignaturePadding]::Pkcs1)
    $certificate = $request.CreateSelfSigned([DateTimeOffset]::Now.AddDays(-1), [DateTimeOffset]::Now.AddDays(1)).ExportCertificatePem() + "`n"
    Set-Content "$work\client.key" $key.ExportPkcs8PrivateKeyPem()
    Set-Content "$work\client.pem" $certificate
    $state = Get-Content "$Dir\config\sunshine_state.json" -Raw | ConvertFrom-Json -AsHashtable
    $state.root = @{
        uniqueid = (New-Guid).ToString().ToUpper()
        named_devices = @(@{ name = 'laptop'; cert = $certificate; uuid = (New-Guid).ToString().ToUpper(); enabled = 'true' })
    }
    [IO.File]::WriteAllText("$Dir\config\sunshine_state.json", ($state | ConvertTo-Json -Depth 9))
}
# Installs it with a setting of its own and a paired client, and leaves it running
function Install-PairedStock([string]$Msi) {
    Write-Host 'Stock Sunshine with a paired client'
    Invoke-Msi '/i' $Msi
    Wait-For 'stock runs' { Test-Path "$stockDir\config\credentials\cacert.pem" }
    Stop-Service $stockService
    & "$stockDir\sunshine.exe" --creds tester (New-Guid) | Out-Null
    Add-PairedClient $stockDir
    Add-Content "$stockDir\config\sunshine.conf" 'sunshine_name = Living room'
    Start-Service $stockService
    Wait-For 'stock knows the client' { "$(Get-HostInfo)".StartsWith('1 ') }
}
function Show-Logs {
    Write-Host '== what the last installer ran'
    Get-Content "$work\msi.log" -ErrorAction SilentlyContinue | Select-String 'WixQuietExec64:|returned actual error|Return value 3' | Out-String -Width 400 | Write-Host
    foreach ($log in "$ourDir\config\sunshine.log", "$stockDir\config\sunshine.log") {
        Write-Host "== $log"
        Get-Content $log -Tail 40 -ErrorAction SilentlyContinue
    }
    Get-Service $stockService, $ourService -ErrorAction SilentlyContinue | Format-Table | Out-String | Write-Host
}
