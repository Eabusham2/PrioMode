# Idle footprint of PrioMode running hidden in the tray, measured from outside
# the process. Adapted from originals/MaxPrioGames/scripts/Measure-Footprint.ps1.
param(
    [Parameter(Mandatory = $true)][string]$Executable,
    [string]$OutputDirectory = 'test-output',
    [ValidateRange(35, 300)][int]$SampleSeconds = 40,
    # Published MaxPrioGames v1.0.3 footprint, for the comparison table.
    [double]$MaxPrioPrivateMiB = 2.26,
    [double]$MaxPrioWorkingSetMiB = 9.9,
    [double]$MaxPrioExeKiB = 557
)
. "$PSScriptRoot/Test-Support.ps1"
Ensure-TestDesktop
$Executable = (Resolve-Path $Executable).Path
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$OutputDirectory = (Resolve-Path $OutputDirectory).Path
$previousConfig = $env:PRIOMODE_CONFIG_DIR
$env:PRIOMODE_CONFIG_DIR = Join-Path $OutputDirectory 'benchmark-config'
New-Item -ItemType Directory -Path $env:PRIOMODE_CONFIG_DIR -Force | Out-Null
$internalReport = Join-Path $OutputDirectory 'benchmark-internal.json'
$process = $null

try {
    $duration = $SampleSeconds + 10
    $process = Start-Process -FilePath $Executable -ArgumentList @('--benchmark', "$duration", ('"{0}"' -f $internalReport)) -PassThru
    Start-Sleep -Seconds 5
    $process.Refresh()
    Assert-True (-not $process.HasExited) 'Benchmark process exited during warmup.'
    Assert-True ([PrioModeTests.Windows]::MainWindows($process.Id, $true) -eq 0) 'Benchmark must measure tray-only operation.'
    $initialCpu = $process.TotalProcessorTime.TotalSeconds
    $timer = [System.Diagnostics.Stopwatch]::StartNew()
    $samples = @()
    for ($index = 0; $index -lt $SampleSeconds; ++$index) {
        Start-Sleep -Seconds 1
        $process.Refresh()
        Assert-True (-not $process.HasExited) 'Benchmark process exited during sampling.'
        $samples += [pscustomobject]@{
            elapsedSeconds = [Math]::Round($timer.Elapsed.TotalSeconds, 3)
            workingSetBytes = $process.WorkingSet64
            privateBytes = $process.PrivateMemorySize64
            handles = $process.HandleCount
            threads = $process.Threads.Count
        }
    }
    $timer.Stop()
    $process.Refresh()
    $cpuSeconds = $process.TotalProcessorTime.TotalSeconds - $initialCpu
    $cpuPctOneCore = 100 * $cpuSeconds / $timer.Elapsed.TotalSeconds
    $logicalProcessors = [Environment]::ProcessorCount
    Assert-True ($process.WaitForExit(30000)) 'The benchmark did not exit automatically.'
    Assert-True ($process.ExitCode -eq 0) 'The benchmark exited with an error.'
    Assert-True (Test-Path $internalReport) 'The app did not create its internal benchmark report.'
    $nativeReport = Get-Content $internalReport -Raw | ConvertFrom-Json
    Assert-True ($nativeReport.monitor_scan_count -ge 10) 'The benchmark did not complete at least ten real process scans.'
    $report = [ordered]@{
        schemaVersion = 1
        measuredAtUtc = [DateTime]::UtcNow.ToString('o')
        executable = (Split-Path $Executable -Leaf)
        executableBytes = (Get-Item $Executable).Length
        sha256 = (Get-FileHash -Algorithm SHA256 $Executable).Hash.ToLowerInvariant()
        environment = if ($env:GITHUB_ACTIONS -eq 'true') { 'GitHub-hosted Windows virtual machine' } else { 'Local Windows machine' }
        os = [Environment]::OSVersion.VersionString
        logicalProcessors = $logicalProcessors
        warmupSeconds = 5
        sampleCount = $samples.Count
        sampleDurationSeconds = [Math]::Round($timer.Elapsed.TotalSeconds, 3)
        processCpuSeconds = [Math]::Round($cpuSeconds, 6)
        averageCpuPercentOfOneCore = [Math]::Round($cpuPctOneCore, 6)
        averageCpuPercentOfMachine = [Math]::Round($cpuPctOneCore / $logicalProcessors, 6)
        workingSetBytesMean = [long](($samples | Measure-Object workingSetBytes -Average).Average)
        workingSetBytesMax = [long](($samples | Measure-Object workingSetBytes -Maximum).Maximum)
        privateBytesMean = [long](($samples | Measure-Object privateBytes -Average).Average)
        privateBytesMax = [long](($samples | Measure-Object privateBytes -Maximum).Maximum)
        handlesMax = [int](($samples | Measure-Object handles -Maximum).Maximum)
        threadsMax = [int](($samples | Measure-Object threads -Maximum).Maximum)
        applicationReport = $nativeReport
        limitations = @(
            'This measures hidden-tray idle operation (priority monitor on, game mode off) with real process discovery.',
            'The idle VM sample is taken without a running game; it measures the manager, not a game workload.',
            'Short samples can round very low CPU use to zero. Zero recorded CPU does not establish zero overhead.'
        )
        samples = $samples
    }
    $report | ConvertTo-Json -Depth 10 | Set-Content (Join-Path $OutputDirectory 'footprint.json') -Encoding utf8
    $exeKiB = [Math]::Round($report.executableBytes / 1KB, 1)
    $privateMiB = [Math]::Round($report.privateBytesMean / 1MB, 2)
    $workingMiB = [Math]::Round($report.workingSetBytesMean / 1MB, 2)
    # Lightweight budget: one native exe, idle CPU near zero, a few MiB of memory.
    Assert-True ($report.averageCpuPercentOfOneCore -lt 1.0) "Idle CPU too high: $($report.averageCpuPercentOfOneCore)% of one core."
    Assert-True ($privateMiB -lt 24) "Idle private memory too high: $privateMiB MiB."
    Assert-True ($report.threadsMax -le 12) "Too many threads at idle: $($report.threadsMax)."
    $markdown = @"
# PrioMode measured footprint

| Measurement | PrioMode | MaxPrioGames v1.0.3 alone |
| --- | ---: | ---: |
| Executable | $exeKiB KiB | $MaxPrioExeKiB KiB |
| Average private memory | $privateMiB MiB | $MaxPrioPrivateMiB MiB |
| Average working set | $workingMiB MiB | $MaxPrioWorkingSetMiB MiB |
| Average CPU, one core = 100% | $($report.averageCpuPercentOfOneCore)% | 0% |
| Peak handles | $($report.handlesMax) | 290 |
| Peak threads | $($report.threadsMax) | 5 |

PrioMode replaces three programs: GameMode.exe (native C, 229 KiB), MaxPrioGames.exe
(native C++) and Task Priority Memory (.NET Framework WinForms). It runs one monitor
thread for priorities; game mode's worker thread only exists while game mode is ON.

Measured on $($report.environment), $($report.os), with $logicalProcessors logical processors,
hidden in the tray with the default three-second check interval, after a 5-second warmup,
over $($report.sampleDurationSeconds) seconds. The app completed $($nativeReport.monitor_scan_count) real process scans.
No game was running. A zero displayed CPU value is a sampling result, not a zero-overhead claim.
"@
    $markdown | Set-Content (Join-Path $OutputDirectory 'FOOTPRINT.md') -Encoding utf8
    $markdown | Write-Output
}
finally {
    if ($null -ne $process) {
        $process.Refresh()
        if (-not $process.HasExited) { try { Stop-PrioMode $Executable $process } catch { Write-Warning $_ } }
    }
    if ($null -eq $previousConfig) { Remove-Item env:PRIOMODE_CONFIG_DIR -ErrorAction SilentlyContinue }
    else { $env:PRIOMODE_CONFIG_DIR = $previousConfig }
}
