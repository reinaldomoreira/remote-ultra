# Copies the settings and pairings of stock Sunshine into this program's config folder, once: only while ours has no files.
# Run it as administrator, before the first start and with stock Sunshine stopped. It never changes stock's files.
#   powershell -NoProfile -ExecutionPolicy Bypass -File import-stock-config.ps1 [-Target <our folder>] [-Source <stock's folder>]
# Without -Source it refuses a stock folder that ordinary users can change: this program runs with full rights, and anybody could
# have put a pairing or a command there. With -Source, whoever runs it vouches for the folder.
# Exit code 0: copied, or nothing to do. 1: failed, and nothing was copied. remote_ultra_host.exe then undoes everything. The
# scripts of the host's own installer go on and create files in ours, so there another try needs our config folder deleted first.
param(
    [string]$Target,
    [string]$Source
)
# Before the first cmdlet, and so none in a default above: cmdlets come from modules, and this runs with full rights, while the
# user's own modules, and the cache of what each one has, are files that any program of the user can change.
# Started from PowerShell 7 through a .bat file, Windows PowerShell also inherits a path to modules that it can't load.
if ($PSVersionTable.PSVersion.Major -lt 6) { $env:PSModulePath = "$PSHOME\Modules"; $env:PSModuleAnalysisCachePath = 'nul' }
$ErrorActionPreference = 'Stop'
if (-not $Target) { $Target = [IO.Path]::GetDirectoryName($PSScriptRoot) }
$icacls = [IO.Path]::Combine([Environment]::SystemDirectory, 'icacls.exe')

function Find-Stock {
    $service = Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Services\SunshineService' -ErrorAction SilentlyContinue
    if ($service -and $service.ImagePath -match '^"?(.+?)\\tools\\sunshinesvc\.exe') { return $Matches[1] }
    Join-Path $env:ProgramW6432 'Sunshine'
}

function Test-Link([string]$Path) {
    [bool]([IO.File]::GetAttributes($Path) -band [IO.FileAttributes]::ReparsePoint)
}

# WriteData, AppendData, DeleteSubdirectoriesAndFiles, Delete, ChangePermissions, TakeOwnership, and the generic all and write
function Assert-AdministratorsOnly([string]$Path, [int]$Rights = 0x500D0046) {
    if (-not $checkWriters) { return }
    $acl = Get-Acl -LiteralPath $Path
    $sid = [Security.Principal.SecurityIdentifier]
    $writers = @($acl.GetOwner($sid)) + @($acl.GetAccessRules($true, $true, $sid) | Where-Object {
        $_.AccessControlType -eq 'Allow' -and ([int]$_.FileSystemRights -band $Rights) -and $_.PropagationFlags -notmatch 'InheritOnly'
    } | ForEach-Object IdentityReference)
    foreach ($writer in $writers) {
        # S-1-15 are sandboxed apps, which never may more than their user
        if ($writer.Value -notin $administrators -and $writer.Value -notlike 'S-1-15-*') { throw "ordinary users ($writer) can change $Path.$vouch" }
    }
}

# Nor may they swap the folder: by a link, or by renaming a folder above it. New files up there do no harm.
function Assert-FolderStays([string]$Path) {
    if (-not $checkWriters) { return }
    Assert-AdministratorsOnly $Path
    for ($folder = $Path; $folder -and $folder -ne [IO.Path]::GetPathRoot($folder); $folder = [IO.Path]::GetDirectoryName($folder)) {
        if (Test-Link $folder) { throw "$folder is a link.$vouch" }
        Assert-AdministratorsOnly $folder 0x500D0040
    }
}

# As migrate-config.bat, by identifier because the names of the groups are translated.
function New-CredentialsFolder([string]$Path) {
    [void][IO.Directory]::CreateDirectory($Path)
    & $icacls $Path /inheritance:r /grant:r '*S-1-5-32-544:(OI)(CI)(F)' '*S-1-5-32-545:(R)' | Out-Null
    if ($LASTEXITCODE) { throw "Couldn't protect $Path" }
}

function Copy-File([string]$From, [string]$To) {
    Assert-AdministratorsOnly $From
    [IO.File]::Copy($From, $To)
    [IO.File]::SetAttributes($To, 'Normal')  # a read-only copy could be neither changed nor deleted
}

function Copy-Folder([string]$From, [string]$To) {
    Assert-AdministratorsOnly $From
    [void][IO.Directory]::CreateDirectory($To)
    foreach ($item in Get-ChildItem -LiteralPath $From -Force) {
        # This runs with full rights: a link could lead it to a file that its author may not read.
        if (Test-Link $item.FullName) { Write-Output "Skipped the link $($item.FullName)"; continue }
        $path = Join-Path $To $item.Name
        if ($item.PSIsContainer) { Copy-Folder $item.FullName $path }
        # display_device.state undoes what stock's own stream changed on the screens.
        elseif ($item.Name -notmatch '\.log(\.\d+)?$|^display_device\.state$') { Copy-File $item.FullName $path }
    }
}

# Files that the settings keep outside of the config folder: ours get copies, or both programs would write to the same ones.
function Copy-OutsideFiles([string]$Text, [string]$StockConfig, [string]$Staging) {
    foreach ($key in 'file_state', 'credentials_file', 'file_apps', 'pkey', 'cert', 'log_path') {
        $line = [regex]"(?m)^[ \t]*$key[ \t]*=[ \t]*([^#\r\n]*?)(?=[ \t]*(#|\r?$))"
        $match = $line.Match($Text)
        if (-not $match.Success -or -not $match.Groups[1].Value) { continue }
        $file = [IO.Path]::GetFullPath([IO.Path]::Combine($StockConfig, $match.Groups[1].Value))
        if ($file.StartsWith("$StockConfig\", 'OrdinalIgnoreCase')) { continue }
        $ours = "credentials/$key-$([IO.Path]::GetFileName($file))"
        if ($key -eq 'log_path') { $ours = 'sunshine.log' }
        # Sunshine creates these two when it needs them. The others hold pairings: without them the copy fails.
        elseif ($key -notin 'credentials_file', 'file_apps' -or [IO.File]::Exists($file)) {
            if (Test-Link $file) { throw "$file is a link" }
            Assert-FolderStays (Split-Path -Parent $file)
            Copy-File $file (Join-Path $Staging $ours)
        }
        $Text = $Text.Remove($match.Index, $match.Length).Insert($match.Index, "$key = $ours")
    }
    $Text
}

try {
    $Target = [IO.Path]::GetFullPath($Target).TrimEnd('\')
    $checkWriters = -not $Source
    if (-not $Source) { $Source = Find-Stock }
    $Source = [IO.Path]::GetFullPath($Source).TrimEnd('\')
    if ($checkWriters) {
        # Administrators, SYSTEM, TrustedInstaller, and the accounts in the first
        $administrators = @('S-1-5-32-544', 'S-1-5-18', 'S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464')
        try { $administrators += (Get-LocalGroupMember -SID 'S-1-5-32-544').SID.Value } catch { Write-Output "Couldn't list the administrators: $_" }
        $vouch = " If you trust these settings, stop our service, delete `"$Target\config`" and run as administrator:" +
            " powershell -NoProfile -ExecutionPolicy Bypass -File `"$PSCommandPath`" -Target `"$Target`" -Source `"$Source`""
    }
    $config = "$Target\config"
    $staging = "$Target\config.importing"
    $stockConfig = "$Source\config"

    if ($Source -eq $Target) { Write-Output 'No other Sunshine to copy settings from'; exit 0 }
    # What an interrupted run left. Directory.Delete doesn't follow links; Remove-Item may.
    if (Test-Path -LiteralPath $staging) { [IO.Directory]::Delete($staging, $true) }
    if ((Test-Path -LiteralPath $config) -and (Get-ChildItem -LiteralPath $config -Recurse -Force -File | Select-Object -First 1)) {
        Write-Output 'There are settings already: nothing copied'
        exit 0
    }
    if (-not (Test-Path -LiteralPath $stockConfig -PathType Container)) { Write-Output 'No settings of stock Sunshine found'; exit 0 }
    if (Test-Link $stockConfig) { throw "$stockConfig is a link" }

    Assert-FolderStays $Source
    New-CredentialsFolder "$staging\credentials"
    Copy-Folder $stockConfig $staging

    # Covers and assets are stored with their full path: C:\a, C:/a, or in JSON C:\\a and C:\/a.
    $parts = $Source.Split('\') | ForEach-Object { [regex]::Escape($_) }
    $stockPath = [regex]"(?i)$($parts[0])(\\\\|\\/|\\|/)$($parts[1..$parts.Count] -join '\k<1>')(?=(\\\\|\\/|\\|/)(config|assets)(\\|/))"
    $ourPath = { param($match) $Target.Replace('\', $match.Groups[1].Value) }
    $conf = "$staging\sunshine.conf"
    if (Test-Path -LiteralPath $conf) {
        $text = Copy-OutsideFiles ([IO.File]::ReadAllText($conf)) $stockConfig $staging
        # The update settings would have our host install stock Sunshine.
        [IO.File]::WriteAllText($conf, ($text -replace '(?m)^[ \t]*update_\w+[ \t]*=.*\n?'))
    }
    foreach ($file in Get-ChildItem -LiteralPath $staging, "$staging\credentials" -File -Force | Where-Object { $_.Extension -in '.conf', '.json' }) {
        $text = [IO.File]::ReadAllText($file.FullName)
        $new = $stockPath.Replace($text, [Text.RegularExpressions.MatchEvaluator]$ourPath)
        if ($new -cne $text) { [IO.File]::WriteAllText($file.FullName, $new) }
    }

    # It has the hash of the web password. As migrate-config.bat, for whoever runs only this script.
    if (Test-Path -LiteralPath "$staging\sunshine_state.json") {
        & $icacls "$staging\sunshine_state.json" /inheritance:r /grant:r '*S-1-5-32-544:F' '*S-1-5-18:F' | Out-Null
        if ($LASTEXITCODE) { throw "Couldn't protect sunshine_state.json" }
    }

    if (Test-Path -LiteralPath $config) { [IO.Directory]::Delete($config, $true) }  # it holds no files
    [IO.Directory]::Move($staging, $config)
    Write-Output "Copied the settings and pairings of $Source"
    exit 0
} catch {
    Write-Output "Couldn't copy the settings of stock Sunshine: $_"
    try { [IO.Directory]::Delete($staging, $true) } catch { Write-Verbose "Nothing to clean up: $_" }
    exit 1
}
