# Installs, changes, upgrades and removes our installer beside stock Sunshine and Moonlight, and streams with what it installed.
# It installs services and changes settings: only for a throwaway machine.
#   pwsh test.ps1 -Older <.msi> -Newer <.msi> -HostOnly <the host's own .msi> -StockHost <.msi> -StockClient <.exe>
param([Parameter(Mandatory)][string]$Older, [Parameter(Mandatory)][string]$Newer, [Parameter(Mandatory)][string]$HostOnly,
    [Parameter(Mandatory)][string]$StockHost, [Parameter(Mandatory)][string]$StockClient)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\..\..\sunshine\tests\remote_ultra\stock.ps1"

$shortcut = "$env:ProgramData\Microsoft\Windows\Start Menu\Programs\$($brand.name).lnk"
$stockSettings = 'HKCU:\Software\Moonlight Game Streaming Project\Moonlight'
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
function Get-Rule { Get-NetFirewallRule -DisplayName $brand.name -ErrorAction SilentlyContinue }
$machineSettings = "HKLM:\Software\$($brand.name)\$($brand.name)"
function Get-Contact { (Get-ItemProperty $machineSettings -ErrorAction SilentlyContinue).contactinternet }
function Get-StartType { (Get-Service $ourService).StartType }

try {
    Install-PairedStock $StockHost
    $info = Get-HostInfo
    $files = Get-Hashes $stockDir
    $setup = Start-Process (Convert-Path $StockClient) -Wait -PassThru -ArgumentList '/install /quiet /norestart'
    Assert ($setup.ExitCode -in 0, 3010) 'stock Moonlight is installed'
    New-Item -Force $stockSettings | Out-Null
    Set-ItemProperty $stockSettings hostname 'paired'

    Write-Host 'A silent installation says nothing about the host'
    Invoke-Msi '/i' $Older
    Assert-Version $Older
    Assert ((Test-Path "$ourDir\client\Moonlight.exe") -and (Test-Path $shortcut)) 'the client and its shortcut'
    Assert (-not (Get-ChildItem "$ourDir\client" -Filter 'portable.dat*')) 'its settings belong to the user'
    Assert (-not (Get-Service $ourService -ErrorAction SilentlyContinue) -and -not (Get-Rule)) 'no host'
    Assert ($null -eq (Get-Contact)) 'servers on the internet may be contacted'
    Assert ((Get-State $stockService) -eq 'Running' -and (Get-HostInfo) -eq $info) 'stock goes on as before'

    Write-Host 'The host is added, and stock is in the way'
    Assert ((Start-Msi '/i' $Older 'ADDLOCAL=Host') -eq 1603) 'refused'
    Assert ((Get-Content "$work\msi.log" -Raw) -match 'Add REPLACE_STOCK=1') 'the log says what to do'
    Assert (-not (Get-Service $ourService -ErrorAction SilentlyContinue) -and (Get-HostInfo) -eq $info) 'nothing has changed'
    Assert ((Start-Msi '/i' $Older 'ADDLOCAL=Host REPLACE_STOCK=1 WIXFAILWHENDEFERRED=1') -eq 1603) 'an installation that fails at its end'
    Assert (Test-Path "$ourDir\config\sunshine_state.json") 'had come as far as the copy'
    Assert ((Get-Service $stockService).StartType -eq 'Automatic' -and -not (Get-Service $ourService -ErrorAction SilentlyContinue)) 'turns stock on again'
    Wait-For 'stock goes on as before' { (Get-RunningHost) -eq "$stockDir\sunshine.exe" -and (Get-HostInfo) -eq $info }
    Remove-Item "$ourDir\config" -Recurse -Force
    Invoke-Msi '/i' $Older 'ADDLOCAL=Host REPLACE_STOCK=1'
    $service = Get-Service $stockService
    Assert ($service.Status -eq 'Stopped' -and $service.StartType -eq 'Disabled') 'stock is turned off'
    Assert ((Get-Hashes $stockDir) -eq $files) "stock's files are unchanged"
    Wait-For 'the client is still paired, with the same host' { (Get-HostInfo) -eq $info }
    Assert ((Get-RunningHost) -eq "$ourDir\sunshine.exe") 'it is ours that answers'
    Assert ((Get-StartType) -eq 'Automatic' -and (Get-Rule)) 'service and firewall rule'
    foreach ($file in 'credentials\cakey.pem', 'sunshine_state.json') {
        Assert (-not ((icacls "$ourDir\config\$file") -match 'Users|Everyone|Authenticated')) "only administrators can read $file"
    }

    Write-Host 'A stream with the installed programs'
    node "$PSScriptRoot\..\..\tooling\e2e-stream.mjs" --encoder software --decoder software --host "$ourDir\sunshine.exe" --client "$ourDir\client\Moonlight.exe"
    Assert ($LASTEXITCODE -eq 0) 'streams'

    Write-Host 'An upgrade'
    Set-Service $ourService -StartupType Manual
    Stop-Service $ourService
    $ourFiles = Get-Hashes $ourDir
    Invoke-Msi '/i' $Newer 'REOPEN=1'
    Assert-Version $Newer
    Wait-For 'the client opens again' { Get-Process Moonlight -ErrorAction SilentlyContinue }
    Stop-Process -Name Moonlight -Force
    Assert ((Get-StartType) -eq 'Manual' -and (Get-State $ourService) -eq 'Stopped') 'a host that was turned off stays off'
    Assert ((Get-Hashes $ourDir) -eq $ourFiles) 'settings and pairings are the same'
    Assert ((Test-Path "$ourDir\client\Moonlight.exe") -and (Test-Path $shortcut) -and (Get-Rule)) 'everything is still there'
    Set-Service $ourService -StartupType Automatic
    Start-Service $ourService
    Wait-For 'the client is still paired' { (Get-HostInfo) -eq $info }
    Assert ((Start-Msi '/i' $Older) -eq 1603) 'an older version is refused'
    Assert-Version $Newer
    Assert ((Get-HostInfo) -eq $info) 'the newer one goes on'

    Write-Host 'The host is removed, the client stays'
    Invoke-Msi '/i' $Newer 'REMOVE=Host'
    Assert (-not (Get-Service $ourService -ErrorAction SilentlyContinue) -and -not (Get-Rule)) 'no service and no firewall rule'
    Assert ((Test-Path "$ourDir\client\Moonlight.exe") -and (Get-Hashes $ourDir) -eq $ourFiles) 'client and settings stay'

    Write-Host 'Everything is removed'
    Invoke-Msi '/x' $Newer
    Assert (-not (Get-Entries) -and -not (Test-Path "$ourDir\client") -and -not (Test-Path $shortcut)) 'nothing of ours but the settings'
    Assert ((Get-ItemProperty $stockSettings).hostname -eq 'paired') "stock Moonlight's settings are unchanged"
    Set-Service $stockService -StartupType Automatic
    Start-Service $stockService
    Wait-For 'stock works, and knows the client' { (Get-HostInfo) -eq $info }
    Assert ((Get-Hashes $stockDir) -eq $files) "stock's files are unchanged"
    Stop-Service $stockService

    Write-Host "From the host's own installer"
    Invoke-Msi '/i' $HostOnly
    Invoke-Msi '/i' $Newer
    Assert-Version $Newer
    Assert (Test-Path "$ourDir\client\Moonlight.exe") 'the client is there'
    Wait-For 'the host stays, with its pairing' { (Get-HostInfo) -eq $info }
    Assert ((Get-RunningHost) -eq "$ourDir\sunshine.exe") 'it is ours that answers'
    Invoke-Msi '/x' $StockHost
    Restart-Service $ourService
    Wait-For 'also without stock' { (Get-HostInfo) -eq $info }

    Write-Host 'An upgrade adds the host'
    Invoke-Msi '/x' $Newer
    Remove-Item "HKCU:\Software\$($brand.name)" -Recurse -ErrorAction Ignore  # of the client that was opened above
    Invoke-Msi '/i' $Older 'CONTACT_INTERNET=0'
    Assert (-not (Get-Service $ourService -ErrorAction SilentlyContinue)) 'the client alone'
    Assert ((Get-Contact) -eq 0) 'no servers on the internet'
    $writers = (Get-Acl $machineSettings).GetAccessRules($true, $true, [Security.Principal.SecurityIdentifier]) | Where-Object {
        $_.AccessControlType -eq 'Allow' -and $_.IdentityReference.Value -in 'S-1-5-32-545', 'S-1-5-11', 'S-1-1-0', 'S-1-5-4' -and
        ([int]$_.RegistryRights -band 0x500D0026) }  # set a value, make a key or link, delete, change the permissions, write all
    Assert (-not $writers) 'which ordinary users can not change'
    Assert (-not (Test-Path "HKCU:\Software\$($brand.name)")) "the user's own settings are left empty"
    Invoke-Msi '/i' $Newer 'HOST=1'
    Wait-For 'the host runs, with its old pairing' { (Get-HostInfo) -eq $info }
    Assert ((Get-Contact) -eq 0) 'still no servers on the internet'

    Write-Host 'A repair'
    Set-Service $ourService -StartupType Disabled
    Stop-Service $ourService
    Invoke-Msi '/fa' $Newer
    Assert ((Get-StartType) -eq 'Disabled') 'a disabled host stays disabled'
    Assert ((Get-State $ourService) -eq 'Stopped') 'and off'
    Assert (Test-Path "$ourDir\LICENSE") 'the licence is there'

    Write-Host 'The switch is changed'
    Invoke-Msi '/i' $Newer 'REMOVE=Offline'
    Assert ($null -eq (Get-Contact)) 'servers on the internet may be contacted'
    Invoke-Msi '/i' $Newer 'ADDLOCAL=Offline'
    Assert ((Get-Contact) -eq 0) 'no servers on the internet'
    Invoke-Msi '/x' $Newer
    Assert ($null -eq (Get-Contact)) 'nothing of it stays'
    Invoke-Msi '/i' $Older 'ADDLOCAL=Client CONTACT_INTERNET=0'
    Assert ((Get-Contact) -eq 0) 'a list of features does not lose it'
    Invoke-Msi '/i' $Newer 'CONTACT_INTERNET=1'
    Assert ($null -eq (Get-Contact)) 'an upgrade can turn it on again'
    Write-Host 'All passed'
} catch {
    Show-Logs
    throw
}
