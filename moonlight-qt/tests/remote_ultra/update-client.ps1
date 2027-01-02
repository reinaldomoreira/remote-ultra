# Links the client once more, as version 0.0.1 that takes its updates from this computer, signed with a key made here: what
# packaging/windows/test-update.ps1 installs and updates. The product has no switch for that: both are built in.
#   pwsh update-client.ps1 <new folder>    after scripts\build-arch.bat Release x64, with Qt's bin directory on PATH
param([Parameter(Mandatory)][string]$Out)
$ErrorActionPreference = 'Stop'
$root = Convert-Path "$PSScriptRoot\..\.."
$packaging = Convert-Path "$root\..\packaging"
$build = "$root\build\build-x64-release\app"
$changed = "$root\app\version.txt", "$packaging\brand.json", "$packaging\updates.json"
$Out = (New-Item -ItemType Directory $Out).FullName

# One whose text starts with a slash, as one in 64 does: Git Bash takes that for a path, and signing has to work with it too
do {
    openssl genpkey -algorithm ed25519 -out "$Out\key.pem"
    if ($LASTEXITCODE) { throw 'No key' }
    openssl pkey -in "$Out\key.pem" -pubout -outform DER -out "$Out\key.der"
    if ($LASTEXITCODE) { throw 'No public key' }
    $public = [Convert]::ToBase64String([IO.File]::ReadAllBytes("$Out\key.der")[-32..-1])
} until ($public.StartsWith('/'))

$before = $changed | ForEach-Object { , [IO.File]::ReadAllBytes($_) }
try {
    [IO.File]::WriteAllText($changed[0], '0.0.1')
    $brand = Get-Content $changed[1] -Raw | ConvertFrom-Json
    $brand.homepage = 'http://127.0.0.1:8098/ours'
    $brand | ConvertTo-Json | Set-Content $changed[1]
    $updates = Get-Content $changed[2] -Raw | ConvertFrom-Json
    $updates.publicKeys = @($public)
    $updates | ConvertTo-Json | Set-Content $changed[2]
    Copy-Item $changed[1], $changed[2] $Out

    # make doesn't see that their version has changed
    Get-ChildItem "$root\app" -Recurse -Filter *.cpp | Select-String VERSION_STR -List |
        ForEach-Object { Remove-Item "$build\release\$([IO.Path]::GetFileNameWithoutExtension($_.Path)).obj" }
    @"
@echo off
call "$root\scripts\find-vswhere.bat" || exit /b 1
for /f "usebackq delims=" %%i in (``%VSWHERE% -latest -property installationPath``) do call "%%i\VC\Auxiliary\Build\vcvarsall.bat" AMD64
set CFLAGS=/GL
set CXXFLAGS=/GL
set LDFLAGS=/LTCG
cd /d "$build" || exit /b 1
qmake "$root\app\app.pro" || exit /b 1
nmake /nologo release || exit /b 1
"@ | Set-Content "$Out\link.bat"
    cmd /c "$Out\link.bat"
    if ($LASTEXITCODE) { throw 'The client was not linked' }
} finally {
    for ($i = 0; $i -lt $changed.Count; $i++) { [IO.File]::WriteAllBytes($changed[$i], $before[$i]) }
}
Move-Item "$build\release\Moonlight.exe" $Out
Remove-Item "$Out\key.der", "$Out\link.bat"
if ((Get-Item "$Out\Moonlight.exe").VersionInfo.ProductVersion -notmatch '^0\.0\.1') { throw 'It has another version' }
