# Windows integration tests for PrioMode.exe on a real desktop session:
#   1. first-run import of all three apps' settings + the native UI smoke test
#   2. window, single instance, tray start, --quit
#   3. startup task (MaxPrioGames' Task Scheduler logon task)
#   4. end to end: game mode closes a blacklisted program but keeps a game,
#      the game runs at Realtime, a saved priority is applied, and quitting
#      restores the game's priority but keeps the saved one.
param(
    [Parameter(Mandatory = $true)][string]$Executable,
    [Parameter(Mandatory = $true)][string]$Helper,
    [string]$OutputDirectory = 'test-output'
)
. "$PSScriptRoot/Test-Support.ps1"
Ensure-TestDesktop
$Executable = (Resolve-Path $Executable).Path
$Helper = (Resolve-Path $Helper).Path
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$OutputDirectory = (Resolve-Path $OutputDirectory).Path
$saved = @{ PRIOMODE_CONFIG_DIR = $env:PRIOMODE_CONFIG_DIR; APPDATA = $env:APPDATA; LOCALAPPDATA = $env:LOCALAPPDATA; USERPROFILE = $env:USERPROFILE }
$checks = [ordered]@{}
$process = $null
$helpers = @()
$appDir = Join-Path $OutputDirectory 'App Location With Spaces'
New-Item -ItemType Directory -Path $appDir -Force | Out-Null
$app = Join-Path $appDir 'PrioMode.exe'
Copy-Item $Executable $app -Force

try {
    # ---------------------------------------------------------------- 1. import + smoke
    $legacy = Join-Path $OutputDirectory 'legacy'
    $env:USERPROFILE = Join-Path $legacy 'profile'
    $env:LOCALAPPDATA = Join-Path $legacy 'local'
    $env:APPDATA = Join-Path $legacy 'roaming'
    $env:PRIOMODE_CONFIG_DIR = Join-Path $OutputDirectory 'smoke-config'
    foreach ($dir in @("$env:USERPROFILE\.gamemode", "$env:LOCALAPPDATA\MaxPrioGames", "$env:APPDATA\TaskPrioMemory", $env:PRIOMODE_CONFIG_DIR)) {
        New-Item -ItemType Directory -Path $dir -Force | Out-Null
    }
    # GameMode (%USERPROFILE%\.gamemode\config.ini)
    "[general]`r`nmode=1`r`nscan_interval=7`r`n[lists]`r`nwhitelist=keepme.exe`r`n" |
        Set-Content "$env:USERPROFILE\.gamemode\config.ini" -Encoding ascii
    # MaxPrioGames (%LOCALAPPDATA%\MaxPrioGames\settings.ini)
    $legacyGame = 'C:\Legacy Games\Old Game.exe'
    @"
[General]
IntervalSeconds=5
DetectInstalledGames=1
IncludeGameServices=1

[Disabled]
Count=0

[Programs]
Count=1
Name0=$(ConvertTo-IniHex 'Old Game')
Path0=$(ConvertTo-IniHex $legacyGame)

[Excluded]
Count=0
"@ | Set-Content "$env:LOCALAPPDATA\MaxPrioGames\settings.ini" -Encoding Unicode
    # Task Priority Memory (%APPDATA%\TaskPrioMemory\rules.json + settings.json)
    [IO.File]::WriteAllText("$env:APPDATA\TaskPrioMemory\rules.json",
        '{"Rules":[{"Name":"legacyapp","Priority":"High","Affinity":3,"Enabled":true}]}')
    [IO.File]::WriteAllText("$env:APPDATA\TaskPrioMemory\settings.json",
        '{"PollSeconds":5,"StartMinimized":true,"ReapplyContinuously":true}')

    $smokePath = Join-Path $OutputDirectory 'ui-smoke.json'
    $env:PRIOMODE_SCREENSHOTS = Join-Path $OutputDirectory 'screens'
    Invoke-AppCommand $app @('--smoke-test', ('"{0}"' -f $smokePath)) 90
    Remove-Item env:PRIOMODE_SCREENSHOTS
    Assert-True (Test-Path $smokePath) 'The smoke test did not write its report.'
    $smoke = Get-Content $smokePath -Raw | ConvertFrom-Json
    Assert-True ($smoke.passed -eq $true) "The native UI smoke test failed: $(Get-Content $smokePath -Raw)"
    Assert-True ($smoke.tabs -eq 7) 'Expected 7 tabs.'
    Assert-True ($smoke.screenshots -eq 9) "Expected 9 screenshots, got $($smoke.screenshots)."
    $checks.nativeUiSmoke = $true
    Assert-True ($smoke.imported_rules -eq 1) 'Task Priority Memory rules were not imported.'
    $rules = Get-Content (Join-Path $env:PRIOMODE_CONFIG_DIR 'rules.json') -Raw | ConvertFrom-Json
    Assert-True ($rules.ReapplyContinuously -eq $true) 'Task Priority Memory re-apply option was not imported.'
    Assert-True (@($rules.Rules | Where-Object { $_.Name -eq 'legacyapp' -and $_.Priority -eq 'High' -and $_.Affinity -eq 3 }).Count -eq 1) 'Imported rule changed.'
    $checks.importsTaskPrioMemory = $true
    Assert-True ($smoke.imported_custom_programs -eq 1) 'MaxPrioGames programs were not imported.'
    $games = Get-Content (Join-Path $env:PRIOMODE_CONFIG_DIR 'games.ini') -Raw
    Assert-True ($games -match ('Path0=' + (ConvertTo-IniHex $legacyGame))) 'Imported game path changed.'
    $checks.importsMaxPrioGames = $true
    $gamemode = Get-Content (Join-Path $env:PRIOMODE_CONFIG_DIR 'gamemode.ini') -Raw
    Assert-True ($gamemode -match 'mode=1' -and $gamemode -match 'keepme\.exe' -and $gamemode -match 'scan_interval=7') 'GameMode settings were not imported.'
    $checks.importsGameMode = $true

    # ---------------------------------------------------------------- 2. window lifecycle
    $env:PRIOMODE_CONFIG_DIR = Join-Path $OutputDirectory 'lifecycle-config'
    New-Item -ItemType Directory -Path $env:PRIOMODE_CONFIG_DIR -Force | Out-Null
    $process = Start-Process -FilePath $app -PassThru
    Assert-True (Wait-Until { [PrioModeTests.Windows]::MainWindows($process.Id, $true) -eq 1 } 15) 'A manual launch did not show the window.'
    $checks.manualLaunchShowsWindow = $true
    $second = Start-Process -FilePath $app -PassThru
    Assert-True ($second.WaitForExit(10000)) 'A second instance remained running.'
    Assert-True ($second.ExitCode -eq 0) 'The second instance did not exit cleanly.'
    $process.Refresh()
    Assert-True (-not $process.HasExited) 'The first instance was terminated by the second launch.'
    $checks.singleInstance = $true
    Stop-PrioMode $app $process
    $process = $null
    $checks.quitCommand = $true

    $process = Start-Process -FilePath $app -ArgumentList '--startup' -PassThru
    Assert-True (Wait-Until { [PrioModeTests.Windows]::MainWindows($process.Id, $false) -eq 1 } 15) 'The tray launch did not create its window.'
    Start-Sleep -Seconds 2
    Assert-True ([PrioModeTests.Windows]::MainWindows($process.Id, $true) -eq 0) 'A --startup launch showed the window.'
    $checks.startupLaunchIsTrayOnly = $true
    Stop-PrioMode $app $process
    $process = $null

    # ---------------------------------------------------------------- 3. startup task
    Invoke-AppCommand $app @('--enable-startup')
    $tasks = @(Get-PrioModeTask $app)
    Assert-True ($tasks.Count -eq 1) 'Startup did not create exactly one task for this location.'
    Assert-True ($tasks[0].Actions[0].Arguments -eq '--startup') 'Startup task does not use --startup.'
    Assert-True ($tasks[0].Principal.RunLevel -eq 'Highest') 'Startup task does not run elevated.'
    Assert-True ($tasks[0].Triggers.Count -ge 1) 'Startup task has no logon trigger.'
    $checks.startupTask = $true
    Invoke-AppCommand $app @('--disable-startup')
    Assert-True (@(Get-PrioModeTask $app).Count -eq 0) 'Startup task was not removed.'
    $checks.startupTaskRemoval = $true

    # ---------------------------------------------------------------- 4. end to end
    $e2e = Join-Path $OutputDirectory 'e2e'
    New-Item -ItemType Directory -Path $e2e -Force | Out-Null
    $env:PRIOMODE_CONFIG_DIR = Join-Path $e2e 'config'
    New-Item -ItemType Directory -Path $env:PRIOMODE_CONFIG_DIR -Force | Out-Null
    $game = Start-Helper $Helper $e2e 'PrioGame'
    $victim = Start-Helper $Helper $e2e 'PrioKillMe'
    $ruled = Start-Helper $Helper $e2e 'PrioRuled'
    $helpers = @($game, $victim, $ruled)
    foreach ($h in $helpers) { Assert-True ((Get-Priority $h.Process) -eq 'Normal') "Helper $($h.Name) did not start at Normal." }
    $gamePath = (Get-Process -Id $game.Process.Id).Path
    # Game mode: Smart, heuristics and presets off, so it only closes the blacklist
    # (a VM's own programs are left alone). Both helpers are blacklisted; the
    # game must survive because a recognized game is never closed.
    $presetKeys = 'gamebar','cortana','widgets','teams','skype','adobecc','office','onedrive','phone','spotify','edge'
    $ini = "[general]`r`nmode=0`r`nscan_interval=1`r`ndry_run=0`r`nmanage_services=0`r`nenabled_on_start=1`r`nheuristics=0`r`nminimize_to_tray=1`r`nrun_at_startup=0`r`nnotifications=0`r`nrestore_services=1`r`nrelaunch_apps=0`r`n[presets]`r`n"
    foreach ($key in $presetKeys) { $ini += "$key=0`r`n" }
    $ini += "[lists]`r`nwhitelist=`r`nblacklist=priokillme.exe;priogame.exe`r`n"
    $ini | Set-Content (Join-Path $env:PRIOMODE_CONFIG_DIR 'gamemode.ini') -Encoding ascii
    @"
[General]
IntervalSeconds=1
DetectInstalledGames=0
IncludeGameServices=0

[Disabled]
Count=0

[Programs]
Count=1
Name0=$(ConvertTo-IniHex 'PrioGame')
Path0=$(ConvertTo-IniHex $gamePath)

[Excluded]
Count=0
"@ | Set-Content (Join-Path $env:PRIOMODE_CONFIG_DIR 'games.ini') -Encoding Unicode
    [IO.File]::WriteAllText((Join-Path $env:PRIOMODE_CONFIG_DIR 'rules.json'),
        '{"ReapplyContinuously":false,"Rules":[{"Name":"PrioRuled","Priority":"BelowNormal","Enabled":true}]}')

    $process = Start-Process -FilePath $app -ArgumentList '--tray' -PassThru
    Assert-True (Wait-Until { $victim.Process.HasExited } 20) 'Game mode did not close the blacklisted program.'
    $checks.gameModeClosesBlacklisted = $true
    Assert-True (Wait-Until { (Get-Priority $game.Process) -eq 'RealTime' } 20) "The game did not reach Realtime (now $(Get-Priority $game.Process))."
    $checks.gameRunsRealtime = $true
    Start-Sleep -Seconds 3
    Assert-True (-not $game.Process.HasExited) 'Game mode closed a recognized game that was blacklisted.'
    $checks.gameModeKeepsGames = $true
    Assert-True (Wait-Until { (Get-Priority $ruled.Process) -eq 'BelowNormal' } 20) "The saved priority was not applied (now $(Get-Priority $ruled.Process))."
    $checks.savedPriorityApplied = $true
    Stop-PrioMode $app $process
    $process = $null
    Assert-True ((Get-Priority $game.Process) -eq 'Normal') "Quitting did not restore the game's priority (now $(Get-Priority $game.Process))."
    $checks.quitRestoresGamePriority = $true
    Assert-True ((Get-Priority $ruled.Process) -eq 'BelowNormal') 'Quitting undid a saved priority.'
    $checks.quitKeepsSavedPriority = $true

    $checks.passed = $true
    $checks | ConvertTo-Json -Depth 5 | Set-Content (Join-Path $OutputDirectory 'windows-integration.json') -Encoding utf8
    $checks | ConvertTo-Json -Depth 5 | Write-Output
}
finally {
    if ($null -ne $process) { try { Stop-PrioMode $app $process } catch { Write-Warning $_ } }
    foreach ($h in $helpers) { Stop-Helper $h }
    if (@(Get-PrioModeTask $app).Count -gt 0) { Invoke-AppCommand $app @('--disable-startup') }
    foreach ($name in $saved.Keys) {
        if ($null -eq $saved[$name]) { Remove-Item -Path "env:$name" -ErrorAction SilentlyContinue }
        else { Set-Item -Path "env:$name" -Value $saved[$name] }
    }
    $checks | ConvertTo-Json -Depth 5 | Set-Content (Join-Path $OutputDirectory 'windows-integration-progress.json') -Encoding utf8
}
