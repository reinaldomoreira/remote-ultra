# Tiny installers for TestUpdater, which installs one of them: only for a throwaway machine.
#   pwsh updater-installers.ps1 <new folder>
param([Parameter(Mandatory)][string]$Folder)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory $Folder | Out-Null
@'
<Wix xmlns="http://wixtoolset.org/schemas/v4/wxs">
  <Package Name="Updater test" Manufacturer="Test" Version="$(Version)" UpgradeCode="$(Code)">
    <MajorUpgrade DowngradeErrorMessage="Newer" />
    <Launch Condition="$(Works)" Message="Fails" />
    <Feature Id="All">
      <Component Directory="ProgramFiles6432Folder">
        <RegistryValue Root="HKLM" Key="Software\Updater test" Name="Installed" Value="1" KeyPath="yes" />
      </Component>
    </Feature>
  </Package>
</Wix>
'@ | Set-Content "$Folder\test.wxs"
dotnet tool install wix --version 5.0.2 --tool-path "$Folder\wix"
if ($LASTEXITCODE) { throw 'WiX is missing' }
foreach ($installer in
    @('new', '2.0.0', '5B0E3C0E-6C5E-4E0B-9C57-1D0B4C0B7A11', 1),
    @('fails', '2.0.0', '5B0E3C0E-6C5E-4E0B-9C57-1D0B4C0B7A11', 0),
    @('old', '1.0.0', '5B0E3C0E-6C5E-4E0B-9C57-1D0B4C0B7A11', 1),
    @('other', '2.0.0', '0F6A2C55-2B0C-4C39-8E0B-6E5A4B1D9C22', 1)) {
    & "$Folder\wix\wix.exe" build "$Folder\test.wxs" -d "Version=$($installer[1])" -d "Code=$($installer[2])" -d "Works=$($installer[3])" -out "$Folder\$($installer[0]).msi"
    if ($LASTEXITCODE) { throw "$($installer[0]).msi was not built" }
}
