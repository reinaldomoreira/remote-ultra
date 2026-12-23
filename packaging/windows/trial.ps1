$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\..\..\sunshine\tests\remote_ultra\stock.ps1"
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, System.Windows.Forms, System.Drawing
$logs = (New-Item -ItemType Directory -Force "$env:RUNNER_TEMP\msi-again").FullName
$newVersion = (Get-Content "$PSScriptRoot\..\..\moonlight-qt\app\version.txt" -Raw).Trim()
$public = "$($brand.slug)-$newVersion-windows-x64.msi"
$source = (Get-Item installer/*.msi).FullName
$d = "$env:RUNNER_TEMP\d"
'updates', 'Downloads', 'Desktop' | ForEach-Object { New-Item -ItemType Directory -Force "$d\$_" | Out-Null }
$installed = "$d\updates\$public"
$again = "$d\Downloads\$public"
$copy = "$d\Desktop\$($public.Replace('.msi', ' (1).msi'))"
$script:n = 0

function Show-State {
    $list = Get-ChildItem HKLM:\SOFTWARE\Classes\Installer\Products | Where-Object { $_.GetValue('ProductName') -eq $brand.name }
    foreach ($product in $list) {
        $key = Get-ItemProperty "$($product.PSPath)\SourceList"
        Write-Host "     registered: $($key.PackageName) | $($key.LastUsedSource) | host: $(Get-State $ourService) | sunshine.exe $(Test-Path "$ourDir\sunshine.exe")"
    }
    if (-not $list) { Write-Host '     not installed' }
}
function Show-Log([string]$Log) {
    Select-String -Path $Log -Pattern 'Note: 1: (1316|1706|1612|1314|2203|1729|1728) |-- Error|Error 1\d\d\d|Package name|Package we|SOURCEMGMT: (Source|Resolved|Last|Trying|Failed)|Command Line|Return value 3|Reconfiguration s|MainEngineThread is returning' |
        Select-Object -First 30 | ForEach-Object { "       $($_.Line.Trim())" } | Out-String -Width 300 | Write-Host
}
function Try-Msi([string]$What, [string]$Arguments, [string]$Mode = '/qn') {
    $script:n++
    $log = "$logs\{0:d2}.log" -f $script:n
    $code = (Start-Process msiexec -Wait -PassThru -ArgumentList "$Arguments $Mode /norestart /l*v `"$log`"").ExitCode
    Write-Host "== $script:n $What [$Arguments $Mode] -> $code"
    Show-Log $log
    Show-State
}
function Get-Elements {
    foreach ($id in (Get-Process msiexec -ErrorAction Ignore).Id) {
        $condition = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ProcessIdProperty, $id)
        foreach ($window in [Windows.Automation.AutomationElement]::RootElement.FindAll('Children', $condition)) {
            $window
            $window.FindAll('Descendants', [Windows.Automation.Condition]::TrueCondition)
        }
    }
}
function Show-Window([string]$Name) {
    Get-Elements | ForEach-Object { try { "       $($_.Current.ControlType.ProgrammaticName -replace 'ControlType.') '$($_.Current.Name)'" } catch {} } | Where-Object { $_ -notmatch "''$" } | Write-Host
    $area = [Windows.Forms.SystemInformation]::VirtualScreen
    $image = [Drawing.Bitmap]::new($area.Width, $area.Height)
    [Drawing.Graphics]::FromImage($image).CopyFromScreen($area.Location, [Drawing.Point]::Empty, $area.Size)
    $image.Save("$logs\$Name.png")
}
# Opens the file as Explorer does and presses these buttons, one after the other
function Open-Msi([string]$What, [string]$Arguments, [string[]]$Buttons) {
    $script:n++
    $name = '{0:d2}' -f $script:n
    Write-Host "== $name $What [$Arguments]: $($Buttons -join ', ')"
    $process = Start-Process msiexec -PassThru -ArgumentList "$Arguments /l*v `"$logs\$name.log`""
    $null = $process.Handle
    $step = 0
    foreach ($button in $Buttons) {
        $step++
        $deadline = (Get-Date).AddSeconds(40)
        $done = $false
        while (-not $done -and (Get-Date) -lt $deadline -and -not $process.HasExited) {
            Start-Sleep -Milliseconds 700
            foreach ($element in Get-Elements) {
                try {
                    if (($element.Current.Name -replace '&') -like $button -and $element.Current.IsEnabled -and $element.Current.ControlType.ProgrammaticName -match 'Button|CheckBox') {
                        if ($element.Current.ControlType.ProgrammaticName -match 'CheckBox') { $element.GetCurrentPattern([Windows.Automation.TogglePattern]::Pattern).Toggle() }
                        else { $element.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke() }
                        $done = $true
                        break
                    }
                } catch {}
            }
        }
        if (-not $done) { Write-Host "     no button '$button'"; break }
    }
    # Until it is done, or asks something
    $deadline = (Get-Date).AddSeconds(60)
    while ((Get-Date) -lt $deadline -and -not $process.HasExited) {
        Start-Sleep 1
        $names = @(Get-Elements | ForEach-Object { try { $_.Current.Name -replace '&' } catch {} })
        if ($names -match '^(Finish|OK|Retry|Browse\.*)$') { break }
    }
    Write-Host "     then the screen says:"
    Show-Window $name
    if (-not $process.HasExited) {
        foreach ($round in 1..6) {
            foreach ($element in Get-Elements) {
                try { if (($element.Current.Name -replace '&') -match '^(Finish|OK|Cancel|Yes)$' -and $element.Current.ControlType.ProgrammaticName -match 'Button') { $element.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke(); break } } catch {}
            }
            if ($process.WaitForExit(3000)) { break }
        }
    }
    if (-not $process.HasExited) { $process.Kill() } # ours
    $process.WaitForExit()
    Write-Host "     exit code $($process.ExitCode)"
    Show-Log "$logs\$name.log"
    Show-State
}
function Reset-Product([string]$Msi = $source) {
    foreach ($entry in Get-Entries) { Start-Process msiexec -Wait -ArgumentList "/x $($entry.PSChildName) /qn /norestart" }
    Copy-Item $Msi $installed; Copy-Item $Msi $again; Copy-Item $Msi $copy
    Start-Process msiexec -Wait -ArgumentList "/i `"$installed`" /passive /norestart"
    Remove-Item $installed # as the updated client does when it opens
    Write-Host '-- installed from the folder of the updates, whose file is gone'
    Show-State
}


Write-Host '#### The same name, from another folder'
Reset-Product
Open-Msi 'the same name, change' "/i `"$again`"" 'Next', 'Change', '*this computer be controlled*', 'Next', 'Next', 'Change'
Write-Host '#### A second download beside the first one, as a browser names it'
Reset-Product
Remove-Item $copy
$beside = $again.Replace('.msi', ' (1).msi')
Copy-Item $source $beside
Open-Msi 'beside, repair' "/i `"$beside`"" 'Next', 'Repair', 'Repair'
Open-Msi 'beside, change' "/i `"$beside`"" 'Next', 'Change', '*this computer be controlled*', 'Next', 'Next', 'Change'
Try-Msi 'beside' "/i `"$beside`" ADDLOCAL=Client,Host"
Try-Msi 'beside, repair' "/fa `"$beside`""
Write-Host '#### Installed from the second download, both removed, downloaded again'
foreach ($entry in Get-Entries) { Start-Process msiexec -Wait -ArgumentList "/x $($entry.PSChildName) /qn /norestart" }
Start-Process msiexec -Wait -ArgumentList "/i `"$beside`" /passive /norestart"
Remove-Item $beside
Show-State
Open-Msi 'the public name, repair' "/i `"$again`"" 'Next', 'Repair', 'Repair'
exit 0
