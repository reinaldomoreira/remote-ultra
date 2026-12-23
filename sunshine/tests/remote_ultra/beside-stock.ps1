# Installs our host next to stock Sunshine: settings and pairing copied, one runs at a time, and either can be uninstalled
# without harm to the other. It installs and removes services: only for a throwaway machine.
#   pwsh beside-stock.ps1 -Stock <stock's .msi> -Ours <our .msi>
param([Parameter(Mandatory)][string]$Stock, [Parameter(Mandatory)][string]$Ours)
$ErrorActionPreference = 'Stop'
if ($env:RUNNER_ENVIRONMENT -ne 'github-hosted') { throw 'Only for a throwaway machine' }

$brand = Get-Content "$PSScriptRoot\..\..\..\packaging\brand.json" -Raw | ConvertFrom-Json
$stockService = 'SunshineService'
$ourService = $brand.windowsService
$stockDir = "$env:ProgramFiles\Sunshine"
$ourDir = "$env:ProgramFiles\$($brand.name)"
$work = Join-Path $env:RUNNER_TEMP 'beside-stock'
New-Item -ItemType Directory $work | Out-Null

function Assert($Condition, [string]$What) { if (-not $Condition) { throw "FAILED: $What" }; Write-Host "  ok: $What" }
function Wait-For([string]$What, [scriptblock]$Test) {
    $deadline = (Get-Date).AddSeconds(90)
    while (-not (& $Test)) {
        if ((Get-Date) -gt $deadline) { throw "FAILED: $What (no result after 90 seconds)" }
        Start-Sleep 1
    }
    Write-Host "  ok: $What"
}
function Invoke-Msi([string]$Action, [string]$Msi) {
    $p = Start-Process msiexec -Wait -PassThru -ArgumentList "$Action `"$(Convert-Path $Msi)`" /qn /norestart /l*v `"$work\msi.log`""
    if ($p.ExitCode -notin 0, 3010) { Get-Content "$work\msi.log" -Tail 60; throw "msiexec $Action exited with $($p.ExitCode)" }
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

try {
    Write-Host 'Stock Sunshine with a paired client'
    Invoke-Msi '/i' $Stock
    Wait-For 'stock runs' { Test-Path "$stockDir\config\credentials\cacert.pem" }
    Stop-Service $stockService
    & "$stockDir\sunshine.exe" --creds tester (New-Guid) | Out-Null
    $key = [Security.Cryptography.RSA]::Create(2048)
    $request = [Security.Cryptography.X509Certificates.CertificateRequest]::new('CN=NVIDIA GameStream Client', $key, 'SHA256', [Security.Cryptography.RSASignaturePadding]::Pkcs1)
    $certificate = $request.CreateSelfSigned([DateTimeOffset]::Now.AddDays(-1), [DateTimeOffset]::Now.AddDays(1)).ExportCertificatePem() + "`n"
    Set-Content "$work\client.key" $key.ExportPkcs8PrivateKeyPem()
    Set-Content "$work\client.pem" $certificate
    $state = Get-Content "$stockDir\config\sunshine_state.json" -Raw | ConvertFrom-Json -AsHashtable
    $state.root = @{
        uniqueid = (New-Guid).ToString().ToUpper()
        named_devices = @(@{ name = 'laptop'; cert = $certificate; uuid = (New-Guid).ToString().ToUpper(); enabled = 'true' })
    }
    [IO.File]::WriteAllText("$stockDir\config\sunshine_state.json", ($state | ConvertTo-Json -Depth 9))
    Add-Content "$stockDir\config\sunshine.conf" 'sunshine_name = Living room'
    Start-Service $stockService
    Wait-For 'stock knows the client' { "$(Get-HostInfo)".StartsWith('1 ') }
    $info = Get-HostInfo
    $files = Get-Hashes $stockDir

    Write-Host 'Our host installed while stock runs'
    Invoke-Msi '/i' $Ours
    Assert (Get-Service $ourService) 'our service exists'
    Wait-For 'ours says why it does not start' { (Get-Content "$ourDir\config\sunshine.log" -Raw -ErrorAction SilentlyContinue) -match "can't run at the same time" }
    Wait-For 'our service stops' { (Get-State $ourService) -eq 'Stopped' }
    Assert ((Get-State $stockService) -eq 'Running' -and (Get-HostInfo) -eq $info) 'stock goes on as before'
    Assert ((Get-Hashes $stockDir) -eq $files) "stock's files are unchanged"
    Assert (Get-NetFirewallRule -DisplayName $brand.name) 'our firewall rule exists'
    Assert ((Get-Content "$ourDir\config\sunshine.conf" -Raw) -match 'Living room') 'the settings are copied'
    $acl = icacls "$ourDir\config\credentials\cakey.pem"
    Assert (-not ($acl -match 'Users|Everyone|Authenticated')) 'only administrators can read the key'

    Write-Host 'Our host instead of stock'
    Set-Service $stockService -StartupType Disabled
    Stop-Service $stockService
    Start-Service $ourService
    Wait-For 'the client is still paired, with the same host' { (Get-HostInfo) -eq $info }
    Assert ((Get-RunningHost) -eq "$ourDir\sunshine.exe") 'it is ours that answers'
    $second = Start-Process "$ourDir\sunshine.exe" -WindowStyle Hidden -PassThru
    Assert ($second.WaitForExit(30000) -and $second.ExitCode -ne 0) 'a second copy does not start'
    Assert ((Get-HostInfo) -eq $info) 'the first goes on'
    $version = (Get-Item "$ourDir\sunshine.exe").VersionInfo
    Assert ($version.FileDescription -eq $brand.name -and $version.CompanyName -eq $brand.publisher) 'the program has our name'

    Write-Host 'A second import'
    Stop-Service $ourService
    $ourFiles = Get-Hashes $ourDir
    powershell -NoProfile -ExecutionPolicy Bypass -File "$ourDir\scripts\import-stock-config.ps1"
    Assert ($LASTEXITCODE -eq 0 -and (Get-Hashes $ourDir) -eq $ourFiles) 'changes nothing'

    Write-Host 'Our host uninstalled'
    Invoke-Msi '/x' $Ours
    Assert (-not (Get-Service $ourService -ErrorAction SilentlyContinue)) 'our service is gone'
    Assert (-not (Get-NetFirewallRule -DisplayName $brand.name -ErrorAction SilentlyContinue)) 'our firewall rule is gone'
    Assert (Get-NetFirewallRule -DisplayName 'Sunshine') "stock's firewall rule is still there"
    Assert ((Get-Hashes $stockDir) -eq $files) "stock's files are unchanged"
    Set-Service $stockService -StartupType Automatic
    Start-Service $stockService
    Wait-For 'stock works, and knows the client' { (Get-HostInfo) -eq $info }

    Write-Host 'Stock uninstalled'
    Stop-Service $stockService
    Invoke-Msi '/i' $Ours
    Wait-For 'ours works with the settings it had' { (Get-HostInfo) -eq $info }
    Invoke-Msi '/x' $Stock
    Assert (-not (Get-Service $stockService -ErrorAction SilentlyContinue)) "stock's service is gone"
    Assert (Get-NetFirewallRule -DisplayName $brand.name) 'our firewall rule is still there'
    Restart-Service $ourService
    Wait-For 'ours works, and knows the client' { (Get-HostInfo) -eq $info }
    Assert ((Get-RunningHost) -eq "$ourDir\sunshine.exe") 'it is ours that answers'

    Write-Host 'Stock that Windows has yet to start'
    New-Service $stockService -BinaryPathName "$ourDir\tools\sunshinesvc.exe" -StartupType Automatic | Out-Null
    Restart-Service $ourService
    Wait-For 'our service leaves it the ports' { (Get-State $ourService) -eq 'Stopped' }
    sc.exe delete $stockService | Out-Null
    Write-Host 'All passed'
} catch {
    foreach ($log in "$ourDir\config\sunshine.log", "$stockDir\config\sunshine.log") {
        Write-Host "== $log"
        Get-Content $log -Tail 40 -ErrorAction SilentlyContinue
    }
    Get-Service $stockService, $ourService -ErrorAction SilentlyContinue | Format-Table | Out-String | Write-Host
    throw
}
