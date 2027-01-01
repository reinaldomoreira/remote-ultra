# Installs, changes, upgrades and removes our installer beside stock Sunshine and Moonlight, turns the host on and off as the app
# does, and streams with what it installed. Before it, Add-DriverPublisher of stock.ps1, or Windows asks about the driver.
# It installs services and changes settings: only for a throwaway machine.
#   pwsh test.ps1 -Older <.msi> -Newer <.msi> -HostOnly <the host's own .msi> -StockHost <.msi> -StockClient <.exe>
param([Parameter(Mandatory)][string]$Older, [Parameter(Mandatory)][string]$Newer, [Parameter(Mandatory)][string]$HostOnly,
    [Parameter(Mandatory)][string]$StockHost, [Parameter(Mandatory)][string]$StockClient)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\..\..\sunshine\tests\remote_ultra\stock.ps1"

$shortcut = "$env:ProgramData\Microsoft\Windows\Start Menu\Programs\$($brand.name).lnk"
$stockSettings = 'HKCU:\Software\Moonlight Game Streaming Project\Moonlight'
function Get-Rule { Get-NetFirewallRule -DisplayName $brand.name -ErrorAction SilentlyContinue }
$machineSettings = "HKLM:\Software\$($brand.name)\$($brand.name)"
function Get-Contact { (Get-ItemProperty $machineSettings -ErrorAction SilentlyContinue).contactinternet }
function Get-LinkCommand { (Get-ItemProperty "HKLM:\Software\Classes\$($brand.scheme)\shell\open\command" -ErrorAction SilentlyContinue).'(default)' }
$linkCommand = if ($brand.invitePage) { "`"$ourDir\client\Moonlight.exe`" invite `"%1`"" }
function Get-StartType { (Get-Service $ourService).StartType }
# A turn that must fail, and leave stock as it was and ours without settings
function Get-Driver { (Get-ItemProperty 'HKLM:\SOFTWARE\MikeTheTech\VirtualDisplayDriver' -ErrorAction SilentlyContinue).VDDPATH }
function Assert-Failed([int]$Code, [string]$What) {
    Assert ((Invoke-HostTool 'on --replace-stock') -eq $Code) $What
    Assert (-not (Get-Driver)) 'no driver is left'
    Assert-Off
    Assert (-not (Test-Path "$ourDir\config*")) 'its settings are gone'
    Assert ((Get-Service $stockService).StartType -eq 'Automatic') 'turns stock on again'
    Wait-For 'stock goes on as before' { (Get-RunningHost) -eq "$stockDir\sunshine.exe" -and (Get-HostInfo) -eq $info }
}
function Assert-Off { Assert ((Get-StartType) -eq 'Disabled' -and (Get-State $ourService) -eq 'Stopped') 'this computer can not be controlled' }

try {
    Install-PairedStock $StockHost
    $info = Get-HostInfo
    $files = Get-Hashes $stockDir
    $setup = Start-Process (Convert-Path $StockClient) -Wait -PassThru -ArgumentList '/install /quiet /norestart'
    Assert ($setup.ExitCode -in 0, 3010) 'stock Moonlight is installed'
    New-Item -Force $stockSettings | Out-Null
    Set-ItemProperty $stockSettings hostname 'paired'

    Write-Host 'An installation'
    Invoke-Msi '/i' $Older
    Assert-Version $Older
    Assert ((Test-Path "$ourDir\client\Moonlight.exe") -and (Test-Path $shortcut)) 'the client and its shortcut'
    Assert (-not (Get-ChildItem "$ourDir\client" -Filter 'portable.dat*')) 'its settings belong to the user'
    Assert-Off
    Assert ((Get-Rule) -and -not (Test-Path "$ourDir\config")) 'the host has its firewall rule, and no settings yet'
    Assert ($null -eq (Get-Contact)) 'servers on the internet may be contacted'
    Assert ((Get-LinkCommand) -eq $linkCommand) 'invitation links open the client, once they have a page'
    Assert ((Get-State $stockService) -eq 'Running' -and (Get-HostInfo) -eq $info) 'stock goes on as before'

    Write-Host 'Removed before the host was ever on, and installed again'
    Invoke-Msi '/x' $Older
    Assert (-not (Test-Path $ourDir)) 'nothing is left, or the settings of stock would not be copied'
    Invoke-Msi '/i' $Older

    Write-Host 'The host is turned on, and stock is in the way'
    Assert ((Invoke-HostTool 'on') -eq 3) 'refused'
    Assert-Off
    Assert (-not (Test-Path "$ourDir\config") -and (Get-State $stockService) -eq 'Running' -and (Get-HostInfo) -eq $info) 'nothing has changed'
    Rename-Item "$ourDir\tools\sunshinesvc.exe" 'missing.exe' # the service can't start: a failure at the end
    Assert-Failed 1 'a service that does not start'
    Rename-Item "$ourDir\tools\missing.exe" 'sunshinesvc.exe'
    Rename-Item "$ourDir\sunshine.exe" 'missing.exe'
    Copy-Item "$env:SystemRoot\System32\whoami.exe" "$ourDir\sunshine.exe"
    Assert-Failed 1 'a host that ends after its service starts'
    Remove-Item "$ourDir\sunshine.exe"
    Rename-Item "$ourDir\missing.exe" 'sunshine.exe'
    icacls "$stockDir\config\sunshine.conf" /grant '*S-1-5-11:(M)' | Out-Null
    Assert-Failed 5 'settings of stock that ordinary users can change'
    icacls "$stockDir\config\sunshine.conf" /remove:g '*S-1-5-11' | Out-Null

    # What any program of the user can set: a command for each cmd.exe, and modules for each PowerShell
    $marker = Join-Path ([IO.Path]::GetTempPath()) 'remote-ultra-marker'
    $processor = 'HKCU:\Software\Microsoft\Command Processor'
    $modules = Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'WindowsPowerShell'
    Assert (-not (Test-Path $modules)) 'this user has no modules for Windows PowerShell'
    New-Item -Force $processor | Out-Null
    Set-ItemProperty $processor AutoRun "echo cmd>>`"$marker`""
    foreach ($module in 'Microsoft.PowerShell.Management', 'Microsoft.PowerShell.Security', 'Microsoft.PowerShell.LocalAccounts') {
        New-Item -ItemType Directory -Force "$modules\Modules\$module" | Out-Null
        Set-Content "$modules\Modules\$module\$module.psm1" "[IO.File]::AppendAllText('$marker', '$module'); function Get-Acl {}; function Join-Path {}; function Get-LocalGroupMember {}"
    }
    cmd.exe /c 'rem' | Out-Null
    Assert (Test-Path $marker) 'the trap works'
    Remove-Item $marker
    $hash = '60e05bd1b195af2f94112fa7197a5c88289058840ce7c6df9693756bc6250f55'
    Assert ((Invoke-HostTool "on --replace-stock --key-hash $hash") -eq 0) 'turned on instead of stock'
    Assert (Get-Driver) 'with the virtual display driver'
    Assert (-not (Test-Path $marker)) "nothing of the user's ran as administrator"
    Remove-ItemProperty $processor AutoRun
    Remove-Item $modules -Recurse
    Assert ((Get-Content "$ourDir\config\credentials\app_key" -Raw).Trim() -eq $hash) 'the app may manage the host'
    $service = Get-Service $stockService
    Assert ($service.Status -eq 'Stopped' -and $service.StartType -eq 'Disabled') 'stock is turned off'
    Assert ((Get-Hashes $stockDir) -eq $files) "stock's files are unchanged"
    Wait-For 'the client is still paired, with the same host' { (Get-HostInfo) -eq $info }
    Assert ((Get-RunningHost) -eq "$ourDir\sunshine.exe") 'it is ours that answers'
    Assert ((Get-StartType) -eq 'Automatic' -and (Get-Rule)) 'service and firewall rule'
    foreach ($file in 'credentials\cakey.pem', 'credentials\app_key', 'sunshine_state.json') {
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
    Assert ((Get-StartType) -eq 'Manual' -and (Get-State $ourService) -eq 'Stopped') 'a host that starts by hand stays so'
    Assert ((Get-Hashes $ourDir) -eq $ourFiles) 'settings and pairings are the same'
    Assert ((Test-Path "$ourDir\client\Moonlight.exe") -and (Test-Path $shortcut) -and (Get-Rule)) 'everything is still there'
    Set-Service $ourService -StartupType Automatic
    Start-Service $ourService
    Wait-For 'the client is still paired' { (Get-HostInfo) -eq $info }
    Assert ((Start-Msi '/i' $Older) -eq 1603) 'an older version is refused'
    Assert-Version $Newer
    Assert ((Get-HostInfo) -eq $info) 'the newer one goes on'

    Write-Host 'The host is turned off, and on again'
    $lock = [IO.File]::Open("$ourDir\tools\remote_ultra_host.lock", 'Create', 'Write', 'None')
    Assert ((Invoke-HostTool 'off') -eq 1) 'refused while another copy of the tool works'
    $lock.Close()
    Remove-Item "$ourDir\tools\remote_ultra_host.lock"
    Assert ((Get-StartType) -eq 'Automatic' -and (Get-State $ourService) -eq 'Running') 'nothing has changed'
    Assert ((Invoke-HostTool 'off') -eq 0) 'done'
    Assert-Off
    Assert (-not (Test-Path "$ourDir\config\credentials\app_key")) 'the app may no longer manage it'
    $other = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Any, 47989)
    $other.ExclusiveAddressUse = $true
    $other.Start()
    Assert ((Invoke-HostTool 'on') -eq 1) 'refused while another program has its port'
    $other.Stop()
    Assert-Off
    Assert (Test-Path "$ourDir\config\sunshine_state.json") 'its settings stay'
    Assert ((Invoke-HostTool 'on') -eq 0) 'done'
    Wait-For 'the client is still paired' { (Get-HostInfo) -eq $info }
    Assert ((Get-StartType) -eq 'Automatic') 'it starts with Windows'

    Write-Host 'Everything is removed'
    Invoke-Msi '/x' $Newer
    Assert (-not (Get-Service $ourService -ErrorAction SilentlyContinue) -and -not (Get-Rule)) 'no service and no firewall rule'
    Assert (-not (Get-Driver)) 'no virtual display driver'
    Assert (Test-Path "$ourDir\config\sunshine_state.json") 'settings and pairings stay'
    Assert (-not (Get-Entries) -and -not (Test-Path "$ourDir\client") -and -not (Test-Path $shortcut) -and
        -not (Test-Path "HKLM:\Software\Classes\$($brand.scheme)")) 'nothing of ours but the settings'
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
    Assert ((Get-StartType) -eq 'Automatic') 'and starts with Windows'
    Invoke-Msi '/x' $StockHost
    Restart-Service $ourService
    Wait-For 'also without stock' { (Get-HostInfo) -eq $info }

    Write-Host 'A new installation finds the settings of an earlier one'
    Invoke-Msi '/x' $Newer
    Remove-Item "HKCU:\Software\$($brand.name)" -Recurse -ErrorAction Ignore  # of the client that was opened above
    Invoke-Msi '/i' $Older 'CONTACT_INTERNET=0'
    Assert-Off
    Assert ((Get-Contact) -eq 0) 'no servers on the internet'
    $writers = (Get-Acl $machineSettings).GetAccessRules($true, $true, [Security.Principal.SecurityIdentifier]) | Where-Object {
        $_.AccessControlType -eq 'Allow' -and $_.IdentityReference.Value -in 'S-1-5-32-545', 'S-1-5-11', 'S-1-1-0', 'S-1-5-4' -and
        ([int]$_.RegistryRights -band 0x500D0026) }  # set a value, make a key or link, delete, change the permissions, write all
    Assert (-not $writers) 'which ordinary users can not change'
    Assert (-not (Test-Path "HKCU:\Software\$($brand.name)")) "the user's own settings are left empty"
    Invoke-Msi '/i' $Newer
    Assert-Off
    Assert ((Get-Contact) -eq 0) 'still no servers on the internet'

    Write-Host 'A repair'
    Invoke-Msi '/fa' $Newer
    Assert-Off
    Assert ((Invoke-HostTool 'on') -eq 0) 'turned on'
    Wait-For 'the host runs, with its old pairing' { (Get-HostInfo) -eq $info }
    Invoke-Msi '/fa' $Newer
    Wait-For 'it runs again' { (Get-HostInfo) -eq $info }
    Assert ((Get-StartType) -eq 'Automatic') 'and starts with Windows'
    Set-Service $ourService -StartupType Manual
    Stop-Service $ourService
    Invoke-Msi '/fa' $Newer
    Assert ((Get-StartType) -eq 'Manual' -and (Get-State $ourService) -eq 'Stopped') 'a host that starts by hand stays so'
    Assert (Test-Path "$ourDir\LICENSE") 'the licence is there'

    Write-Host 'The switch is changed'
    Invoke-Msi '/i' $Newer 'REMOVE=Offline'
    Assert ($null -eq (Get-Contact)) 'servers on the internet may be contacted'
    Invoke-Msi '/i' $Newer 'ADDLOCAL=Offline'
    Assert ((Get-Contact) -eq 0) 'no servers on the internet'
    Invoke-Msi '/x' $Newer
    Assert ($null -eq (Get-Contact)) 'nothing of it stays'
    Invoke-Msi '/i' $Older 'ADDLOCAL=App CONTACT_INTERNET=0'
    Assert ((Get-Contact) -eq 0) 'a list of features does not lose it'
    Invoke-Msi '/i' $Newer 'CONTACT_INTERNET=1'
    Assert ($null -eq (Get-Contact)) 'an upgrade can turn it on again'
    Write-Host 'All passed'
} catch {
    Show-Logs
    throw
}
