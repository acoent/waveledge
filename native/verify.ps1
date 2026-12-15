param([switch]$FixturesOnly)
$ErrorActionPreference = 'Stop'
$exe = Get-Item (Join-Path $PSScriptRoot 'out/WaveledgeNative.exe')
Write-Output "EXE bytes $($exe.Length)"
$modes = @('--paused','--playing')
if (!$FixturesOnly) { $modes += '--check' }
foreach ($mode in $modes) {
    $start = [Diagnostics.ProcessStartInfo]::new($exe.FullName, $mode)
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardOutput = $true
    $child = [Diagnostics.Process]::Start($start)
    try {
        Start-Sleep -Seconds 1
        $child.Refresh()
        $before = $child.TotalProcessorTime
        $timer = [Diagnostics.Stopwatch]::StartNew()
        Start-Sleep -Seconds 8
        $child.Refresh()
        $cpu = ($child.TotalProcessorTime - $before).TotalMilliseconds
        $elapsed = $timer.Elapsed.TotalMilliseconds
        $ws = $child.WorkingSet64
        $privateBytes = $child.PrivateMemorySize64
        if (!$child.WaitForExit(6000)) { throw "Shutdown timeout $mode" }
        $line = $child.StandardOutput.ReadToEnd().Trim()
        Write-Output ("{0} ws={1} private={2} cpu_ms={3} elapsed_ms={4:F1} {5} exit={6}" -f $mode,$ws,$privateBytes,$cpu,$elapsed,$line,$child.ExitCode)
        if ($child.ExitCode -ne 0 -or $line -notmatch 'ink=1') { throw "Failed $mode" }
        if ($mode -eq '--paused' -and $line -notmatch '^frames=1 ') { throw 'Unexpected idle redraw' }
        if ($mode -eq '--playing' -and $line -notmatch '^frames=([0-9]+) ') { throw 'Missing frame count' }
        if ($mode -eq '--playing' -and [int]$Matches[1] -lt 2) { throw 'Missing progress redraw' }
    } finally {
        $child.Dispose()
    }
}
