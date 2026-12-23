# Copies the settings and pairings of stock Sunshine into this program's config folder, once: only while ours has no files.
# Run it as administrator, before the first start and with stock Sunshine stopped. It never changes stock's files.
#   powershell -NoProfile -ExecutionPolicy Bypass -File import-stock-config.ps1 [-Target <our folder>] [-Source <stock's folder>]
# Exit code 0: copied, or nothing to do. 1: failed; ours is still empty, so it can run again until the first start,
# which creates files there.
param(
    [string]$Target = (Split-Path -Parent $PSScriptRoot),
    [string]$Source
)
$ErrorActionPreference = 'Stop'

function Find-Stock {
    $service = Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Services\SunshineService' -ErrorAction SilentlyContinue
    if ($service -and $service.ImagePath -match '^"?(.+?)\\tools\\sunshinesvc\.exe') { return $Matches[1] }
    Join-Path $env:ProgramW6432 'Sunshine'
}

function Test-Link([string]$Path) {
    [bool]([IO.File]::GetAttributes($Path) -band [IO.FileAttributes]::ReparsePoint)
}

# As migrate-config.bat, by identifier because the names of the groups are translated.
function New-CredentialsFolder([string]$Path) {
    [void][IO.Directory]::CreateDirectory($Path)
    icacls $Path /inheritance:r /grant:r '*S-1-5-32-544:(OI)(CI)(F)' '*S-1-5-32-545:(R)' | Out-Null
    if ($LASTEXITCODE) { throw "Couldn't protect $Path" }
}

function Copy-File([string]$From, [string]$To) {
    [IO.File]::Copy($From, $To)
    [IO.File]::SetAttributes($To, 'Normal')  # a read-only copy could be neither changed nor deleted
}

function Copy-Folder([string]$From, [string]$To) {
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
            Copy-File $file (Join-Path $Staging $ours)
        }
        $Text = $Text.Remove($match.Index, $match.Length).Insert($match.Index, "$key = $ours")
    }
    $Text
}

try {
    $Target = [IO.Path]::GetFullPath($Target).TrimEnd('\')
    if (-not $Source) { $Source = Find-Stock }
    $Source = [IO.Path]::GetFullPath($Source).TrimEnd('\')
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

    if (Test-Path -LiteralPath $config) { [IO.Directory]::Delete($config, $true) }  # it holds no files
    [IO.Directory]::Move($staging, $config)
    Write-Output "Copied the settings and pairings of $Source"
    exit 0
} catch {
    Write-Output "Couldn't copy the settings of stock Sunshine: $_"
    exit 1
}
