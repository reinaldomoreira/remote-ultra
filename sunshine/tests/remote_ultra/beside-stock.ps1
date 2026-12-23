# Installs our host next to stock Sunshine: settings and pairing copied, one runs at a time, and either can be uninstalled
# without harm to the other. It installs and removes services: only for a throwaway machine.
#   pwsh beside-stock.ps1 -Stock <stock's .msi> -Ours <our .msi>
param([Parameter(Mandatory)][string]$Stock, [Parameter(Mandatory)][string]$Ours)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\stock.ps1"

try {
    Install-PairedStock $Stock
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
    $acl = icacls "$ourDir\config\sunshine_state.json"
    Assert (-not ($acl -match 'Users|Everyone|Authenticated')) "and the web password's hash"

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
    Show-Logs
    throw
}
