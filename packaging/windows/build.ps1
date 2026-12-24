# One .msi (x64) with host and client. WiX comes from NuGet, into a temporary folder of its own.
#   packaging/windows/build.ps1 -HostDir <installed host> -ClientDir <deployed client> -Out <file.msi> [-Version <x.y.z>]
# WiX 5, not a later one: from 6 on it asks for the acceptance of a maintenance fee.
param([Parameter(Mandatory)][string]$HostDir, [Parameter(Mandatory)][string]$ClientDir, [Parameter(Mandatory)][string]$Out, [string]$Version)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$brand = Get-Content "$root\packaging\brand.json" -Raw | ConvertFrom-Json
if (-not $Version) { $Version = (Get-Content "$root\moonlight-qt\app\version.txt" -Raw).Trim() }
$Out = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Out)
$HostDir = Convert-Path $HostDir
$ClientDir = Convert-Path $ClientDir
$wix = '5.0.2'
$extensions = 'WixToolset.UI.wixext', 'WixToolset.Util.wixext', 'WixToolset.Firewall.wixext'

function Invoke-Tool([string]$Program, [string[]]$Arguments) {
    & $Program @Arguments
    if ($LASTEXITCODE) { throw "$Program exited with $LASTEXITCODE" }
}
$tools = Join-Path ([IO.Path]::GetTempPath()) "remote-ultra-wix-$(New-Guid)"
New-Item -ItemType Directory $tools | Out-Null
Push-Location $tools # WiX keeps its extensions in the current folder
try {
    Invoke-Tool dotnet @('tool', 'install', 'wix', '--version', $wix, '--tool-path', $tools)
    foreach ($extension in $extensions) { Invoke-Tool "$tools\wix.exe" @('extension', 'add', "$extension/$wix") }
    Invoke-Tool "$tools\wix.exe" (@('build', '-wx', "$PSScriptRoot\App.wxs", '-arch', 'x64', '-out', $Out, '-pdbtype', 'none') +
        ($extensions | ForEach-Object { '-ext', $_ }) +
        @('-d', "Name=$($brand.name)", '-d', "Publisher=$($brand.publisher)", '-d', "Homepage=$($brand.homepage)", '-d', "Service=$($brand.windowsService)",
          '-d', "Scheme=$($brand.scheme)", '-d', "InviteLinks=$([bool]$brand.invitePage)",
          '-d', "UpgradeCode=$($brand.windowsUpgradeCode)", '-d', "Version=$Version", '-d', "Root=$root", '-d', "HostDir=$HostDir", '-d', "HostHasRun=$(Test-Path "$HostDir\config")", '-d', "ClientDir=$ClientDir"))
} finally {
    Pop-Location
    Remove-Item $tools -Recurse -Force -ErrorAction SilentlyContinue
}
