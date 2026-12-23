# CPU use of the stream's two processes, in percent of one core, as JSON.
#   powershell -File tooling/cpu-use.ps1 <host pid> <pid of the client's launcher> <seconds to skip> <seconds to measure>
# Counts cycles: the processor times Windows reports move in steps too coarse for the cost of encryption.
param([int]$HostId, [int]$LauncherId, [int]$Skip, [int]$Seconds)
$ErrorActionPreference = 'Stop'
Add-Type -Namespace RemoteUltra -Name Cycles -MemberDefinition @'
[DllImport("kernel32", SetLastError = true)]
public static extern bool QueryProcessCycleTime(IntPtr process, out ulong cycles);
'@
function Get-Cycles($Process) {
    [uint64]$cycles = 0
    if ($Process.HasExited -or -not [RemoteUltra.Cycles]::QueryProcessCycleTime($Process.Handle, [ref]$cycles)) { throw "could not read the cycles of process $($Process.Id)" }
    $cycles
}
$client = @(Get-CimInstance Win32_Process -Filter "ParentProcessId = $LauncherId AND Name <> 'conhost.exe'")
if ($client.Count -ne 1) { throw "expected one client under process $LauncherId, found $($client.Count)" }
$both = (Get-Process -Id $HostId), (Get-Process -Id $client[0].ProcessId)
# Cycles are counted at the fixed base frequency, whatever the current one
$hz = 1e6 * (Get-ItemProperty 'HKLM:\HARDWARE\DESCRIPTION\System\CentralProcessor\0').'~MHz'

Start-Sleep -Seconds $Skip
$watch = [Diagnostics.Stopwatch]::StartNew()
$before = $both | ForEach-Object { Get-Cycles $_ }
Start-Sleep -Seconds $Seconds
$after = $both | ForEach-Object { Get-Cycles $_ }
$available = $watch.Elapsed.TotalSeconds * $hz
@{
    hostCpuPercent = 100 * ($after[0] - $before[0]) / $available
    clientCpuPercent = 100 * ($after[1] - $before[1]) / $available
} | ConvertTo-Json -Compress
