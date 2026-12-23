# Gives this machine two sound cards without hardware: outputs whose sound can be recorded. The driver is Scream, free and
# open (MS-PL). Its publisher's certificate has expired, so this signs its catalog again and makes the machine trust that:
# only for a machine that is thrown away.
$ErrorActionPreference = 'Stop'
if ($env:RUNNER_ENVIRONMENT -ne 'github-hosted') { throw 'Only for a GitHub-hosted runner' }

$dir = "$env:RUNNER_TEMP/scream"
gh release download 4.0 --repo duncanthrax/scream --pattern Scream4.0.zip --output "$dir.zip"
if ($LASTEXITCODE -or (Get-FileHash "$dir.zip").Hash -ne 'FA33E25F9A46C61E4E0CD83362C51C3D2A45C6FE4091AAD7507E240E40F1A520') { throw 'Not the driver we expect' }
Expand-Archive "$dir.zip" $dir
$driver = "$dir/Install/driver/x64"

$cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject 'CN=Test sound cards' -CertStoreLocation Cert:/LocalMachine/My
Export-Certificate -Cert $cert -FilePath "$dir/test.cer" | Out-Null
foreach ($store in 'Root', 'TrustedPublisher') { Import-Certificate -FilePath "$dir/test.cer" -CertStoreLocation "Cert:/LocalMachine/$store" | Out-Null }
$signed = Set-AuthenticodeSignature "$driver/scream.cat" $cert -HashAlgorithm SHA256
if ($signed.Status -ne 'Valid') { throw "The driver's catalog: $($signed.StatusMessage)" }

foreach ($card in 1, 2) {
  $devcon = Start-Process "$dir/Install/helpers/devcon-x64.exe" "install `"$driver/Scream.inf`" *Scream" -PassThru -NoNewWindow
  if (-not $devcon.WaitForExit(60000)) { $devcon.Kill(); throw 'The driver was not installed within a minute' } # it may ask
}
Start-Service AudioEndpointBuilder, AudioSrv
$deadline = (Get-Date).AddSeconds(60)
while (@(Get-PnpDevice -Class AudioEndpoint -Status OK -ErrorAction SilentlyContinue).Count -lt 2) {
  if ((Get-Date) -gt $deadline) { throw 'Windows did not list the sound cards' }
  Start-Sleep 1
}
