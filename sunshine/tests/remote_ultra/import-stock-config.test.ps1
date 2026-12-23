# Tests import-stock-config.ps1 on throwaway folders. It installs nothing.
#   powershell -NoProfile -ExecutionPolicy Bypass -File import-stock-config.test.ps1
$ErrorActionPreference = 'Stop'
$script = "$PSScriptRoot\..\..\src_assets\windows\remote_ultra\import-stock-config.ps1"
$root = Join-Path ([IO.Path]::GetTempPath()) "remote-ultra-import-$PID"
$ourName = 'Our Host'
$stock = "$root\2024 (x) `$1"  # signs that mean something in a pattern

function Assert($Condition, [string]$What) { if (-not $Condition) { throw "FAILED: $What" } }
function Write-File([string]$Path, [string]$Text) {
    [void][IO.Directory]::CreateDirectory((Split-Path -Parent $Path))
    [IO.File]::WriteAllText($Path, $Text)
}
function Get-Hashes([string]$Path) {
    (Get-ChildItem -LiteralPath $Path -Recurse -File -Force | Sort-Object FullName | Get-FileHash | ForEach-Object { "$($_.Path) $($_.Hash)" }) -join "`n"
}
function Import([string]$Target, [string]$From = $stock) {
    $output = powershell -NoProfile -ExecutionPolicy Bypass -File $script -Target $Target -Source $From
    Write-Host "  $output"
    $LASTEXITCODE
}

try {
    $unusual = [string][char]0xE9
    Write-File "$stock\config\sunshine_state.json" '{"root":{"uniqueid":"stock"}}'
    Write-File "$stock\config\credentials\cakey.pem" 'stock key'
    Write-File "$stock\config\covers\1.png" 'cover'
    Write-File "$stock\config\sunshine.log" 'log'
    Write-File "$stock\config\sunshine.log.1" 'log'
    Write-File "$root\elsewhere\cert.pem" 'certificate elsewhere'
    Write-File "$stock\config\sunshine.conf" "sunshine_name = Caf$unusual`r`nupdate_command_enabled = enabled`r`nupdate_command = winget.exe install`r`ncert = $root\elsewhere\cert.pem # mine`r`nfile_apps = $root\elsewhere\apps.json`r`nlog_path = $root\elsewhere\my.log`r`npkey = credentials/cakey.pem`r`n"
    $json = "$stock".Replace('\', '\\')
    Write-File "$stock\config\apps.json" "{`"a`":`"$json\\config\/covers\/1.png`",`"b`":`"$($stock.Replace('\', '\/'))\/assets\/steam.png`",`"c`":`"$json\\my script.bat`"}"
    Write-File "$root\elsewhere\apps.json" "{`"a`":`"$json\\config\/covers\/2.png`"}"
    Write-File "$stock\config\display_device.state" 'screens'
    [IO.File]::SetAttributes("$stock\config\apps.json", 'ReadOnly')
    $before = Get-Hashes $stock

    Write-Host 'copies everything but the logs'
    $ours = "$root\$ourName"
    [void][IO.Directory]::CreateDirectory("$ours\config\credentials")  # an empty tree counts as no settings
    Assert ((Import $ours) -eq 0) 'exit code'
    Assert ([IO.File]::ReadAllText("$ours\config\sunshine_state.json") -match 'stock') 'pairings'
    Assert ([IO.File]::Exists("$ours\config\covers\1.png")) 'covers'
    Assert (-not [IO.File]::Exists("$ours\config\sunshine.log") -and -not [IO.File]::Exists("$ours\config\sunshine.log.1")) 'logs stay behind'
    Assert (-not [IO.File]::Exists("$ours\config\display_device.state")) 'so do the screens of a stream'
    Assert ([IO.File]::ReadAllText("$ours\config\credentials\cert-cert.pem") -eq 'certificate elsewhere') 'files kept elsewhere'
    Assert (-not (Test-Path "$ours\config.importing")) 'nothing left over'

    Write-Host 'protects the credentials'
    $acl = Get-Acl "$ours\config\credentials"
    Assert $acl.AreAccessRulesProtected 'the folder inherits nothing'
    $users = $acl.Access | Where-Object { $_.IdentityReference.Translate([Security.Principal.SecurityIdentifier]).Value -eq 'S-1-5-32-545' }
    Assert (@($users).Count -eq 1 -and $users.InheritanceFlags -eq 'None') 'users get no right on the files'

    Write-Host 'points the paths at our copies'
    $apps = [IO.File]::ReadAllText("$ours\config\apps.json")
    $json = $ours.Replace('\', '\\')
    Assert $apps.Contains("`"$json\\config\/covers\/1.png`"") 'cover'
    Assert ([IO.File]::ReadAllText("$ours\config\credentials\file_apps-apps.json").Contains("$json\\config\/covers\/2.png")) 'cover in apps kept elsewhere'
    Assert $apps.Contains("`"$($ours.Replace('\', '\/'))\/assets\/steam.png`"") 'asset'
    Assert $apps.Contains('\\my script.bat') 'own files stay where they are'
    Assert (-not $apps.Contains("$json\\my script.bat")) 'own files stay where they are'
    $conf = [IO.File]::ReadAllText("$ours\config\sunshine.conf")
    Assert ($conf -ceq "sunshine_name = Caf$unusual`r`ncert = credentials/cert-cert.pem # mine`r`nfile_apps = credentials/file_apps-apps.json`r`nlog_path = sunshine.log`r`npkey = credentials/cakey.pem`r`n") "settings: $conf"

    Write-Host 'leaves the files of stock Sunshine alone'
    Assert ((Get-Hashes $stock) -eq $before) 'stock files'

    Write-Host 'does nothing the second time'
    Write-File "$ours\config\sunshine_state.json" 'ours by now'
    $now = Get-Hashes $ours
    Assert ((Import $ours) -eq 0) 'exit code'
    Assert ((Get-Hashes $ours) -eq $now) 'our files'

    Write-Host 'starts over after an interrupted run'
    $cut = "$root\cut"
    Write-File "$cut\config.importing\half" 'a part'
    Assert ((Import $cut) -eq 0) 'exit code'
    Assert (-not (Test-Path "$cut\config\half") -and [IO.File]::Exists("$cut\config\apps.json")) 'complete copy'

    Write-Host 'fails without touching ours, then works'
    $retry = "$root\retry"
    $lock = [IO.File]::Open("$stock\config\covers\1.png", 'Open', 'Read', 'None')
    try { Assert ((Import $retry) -eq 1) 'exit code' } finally { $lock.Dispose() }
    Assert (-not (Test-Path "$retry\config")) 'no half settings'
    Assert ((Import $retry) -eq 0) 'exit code'

    Write-Host 'does not follow links'
    $linked = "$root\linked"
    Write-File "$linked\config\sunshine.conf" "credentials_file = $root\not-created-yet.json"
    New-Item -ItemType Junction -Path "$linked\config\link" -Target "$root\elsewhere" | Out-Null
    Assert ((Import "$root\from-linked" $linked) -eq 0) 'exit code'
    Assert (-not (Test-Path "$root\from-linked\config\link")) 'no copy of what the link leads to'
    Assert ([IO.File]::ReadAllText("$root\from-linked\config\sunshine.conf") -eq 'credentials_file = credentials/credentials_file-not-created-yet.json') 'a file that stock has yet to create'
    [IO.Directory]::Delete("$linked\config\link")

    # Stock is found by its service, or in Program Files, which this test moves.
    if (Get-Service SunshineService -ErrorAction SilentlyContinue) { Write-Host 'skipped, as stock Sunshine is installed: who can change the source' }
    else {
        $programFiles = $env:ProgramW6432
        $env:ProgramW6432 = "$root\programs"
        $found = "$root\programs\Sunshine"
        $outside = "$root\outside"
        Write-File "$outside\key.pem" 'key'
        Write-File "$found\config\sunshine.conf" "pkey = $outside\key.pem"
        function Import-Found([string]$Target) {
            $script:output = powershell -NoProfile -ExecutionPolicy Bypass -File $script -Target $Target
            Write-Host "  $output"
            $LASTEXITCODE
        }
        try {
            Write-Host 'copies what only administrators can change'
            Assert ((Import-Found "$root\from-found") -eq 0) 'exit code'
            Assert ([IO.File]::Exists("$root\from-found\config\credentials\pkey-key.pem")) 'files'

            function Test-Refusal([string]$Path) {
                Write-Host "refuses what others can change: $Path"
                $refused = "$root\refused"
                Assert ((Import-Found $refused) -eq 1) 'exit code'
                Assert "$output".Contains("can change $Path.") 'reason'
                Assert (-not (Test-Path "$refused\config*")) 'nothing copied'
                Assert ("$output" -match 'as administrator: (.+)$') 'command'
                cmd /c $Matches[1] | Out-Null
                Assert ($LASTEXITCODE -eq 0 -and [IO.File]::Exists("$refused\config\sunshine.conf")) 'the command copies'
                [IO.Directory]::Delete($refused, $true)
            }
            foreach ($path in "$root\programs", $found, "$found\config", "$found\config\sunshine.conf", $outside, "$outside\key.pem") {
                icacls $path /grant '*S-1-5-11:(M)' | Out-Null
                Test-Refusal $path
                icacls $path /remove:g '*S-1-5-11' | Out-Null
            }
            icacls "$found\config\sunshine.conf" /setowner '*S-1-5-32-545' | Out-Null
            if ($LASTEXITCODE) { Write-Host 'skipped, as it needs an administrator: a file that belongs to others' }
            else { Test-Refusal "$found\config\sunshine.conf" }
        } finally { $env:ProgramW6432 = $programFiles }
    }

    Write-Host 'has nothing to do without stock Sunshine'
    Assert ((Import "$root\alone" "$root\missing") -eq 0) 'exit code'
    Assert (-not (Test-Path "$root\alone\config")) 'no folder'
    Write-Host 'All passed'
} finally {
    if ([IO.File]::Exists("$stock\config\apps.json")) { [IO.File]::SetAttributes("$stock\config\apps.json", 'Normal') }
    if (Test-Path -LiteralPath $root) { [IO.Directory]::Delete($root, $true) }
}
