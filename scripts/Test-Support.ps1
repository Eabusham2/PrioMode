# Shared helpers for PrioMode's Windows test scripts.
# Adapted from originals/MaxPrioGames/scripts/Test-Support.ps1.
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Assert-True([bool]$Condition, [string]$Message) {
    if (-not $Condition) { throw $Message }
}

function Invoke-AppCommand {
    param([string]$Executable, [string[]]$Arguments, [int]$TimeoutSeconds = 30)
    $process = Start-Process -FilePath $Executable -ArgumentList $Arguments -PassThru
    if (-not $process.WaitForExit($TimeoutSeconds * 1000)) {
        $process.Kill()
        throw "Command timed out: $Executable $($Arguments -join ' ')"
    }
    $process.Refresh()
    Assert-True ($process.ExitCode -eq 0) "Command failed ($($process.ExitCode)): $Executable $($Arguments -join ' ')"
}

function Stop-PrioMode {
    param([string]$Executable, [System.Diagnostics.Process]$Process)
    if ($null -eq $Process) { return }
    $Process.Refresh()
    if ($Process.HasExited) { return }
    Invoke-AppCommand -Executable $Executable -Arguments @('--quit')
    if (-not $Process.WaitForExit(15000)) {
        $Process.Kill()
        throw 'PrioMode did not exit after --quit.'
    }
}

function Get-PrioModeTask {
    param([string]$Executable)
    @(Get-ScheduledTask -TaskName 'PrioMode-*' -ErrorAction SilentlyContinue |
        Where-Object { @($_.Actions | Where-Object { $_.Execute -eq $Executable }).Count -gt 0 })
}

# UTF-16 code units as 4 hex digits each: MaxPrioGames' settings.ini string encoding.
function ConvertTo-IniHex([string]$Text) {
    ($Text.ToCharArray() | ForEach-Object { '{0:x4}' -f [int]$_ }) -join ''
}

# Disposable sleeping helper (MaxPrioGames' backend_helper) under a chosen name.
function Start-Helper {
    param([string]$HelperSource, [string]$Directory, [string]$Name)
    $exe = Join-Path $Directory "$Name.exe"
    Copy-Item $HelperSource $exe -Force
    $eventName = "Local\PrioMode.E2E.$Name.$PID"
    $event = [System.Threading.EventWaitHandle]::new($false, [System.Threading.EventResetMode]::ManualReset, $eventName)
    $process = Start-Process -FilePath $exe -ArgumentList @(('"{0}"' -f $eventName)) -PassThru -WindowStyle Hidden
    # A child inherits Below normal/Idle from its parent (CI runners use Below
    # normal); start from Normal so every change the test sees is PrioMode's.
    $process.PriorityClass = [System.Diagnostics.ProcessPriorityClass]::Normal
    [pscustomobject]@{ Name = $Name; Path = $exe; Event = $event; Process = $process }
}

function Stop-Helper($Helper) {
    if ($null -eq $Helper) { return }
    $Helper.Event.Set() | Out-Null
    if (-not $Helper.Process.WaitForExit(5000)) { try { $Helper.Process.Kill() } catch {} }
    $Helper.Event.Dispose()
}

function Wait-Until([scriptblock]$Condition, [int]$TimeoutSeconds = 20) {
    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    do {
        if (& $Condition) { return $true }
        Start-Sleep -Milliseconds 250
    } while ([DateTime]::UtcNow -lt $deadline)
    return [bool](& $Condition)
}

function Get-Priority([System.Diagnostics.Process]$Process) {
    $Process.Refresh()
    if ($Process.HasExited) { return 'Exited' }
    return [string]$Process.PriorityClass
}

if (-not ('PrioModeTests.Windows' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Text;
namespace PrioModeTests {
    public static class Windows {
        private delegate bool EnumWindowsProc(IntPtr hwnd, IntPtr param);
        [DllImport("user32.dll")] private static extern bool EnumWindows(EnumWindowsProc callback, IntPtr param);
        [DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint processId);
        [DllImport("user32.dll")] private static extern bool IsWindowVisible(IntPtr hwnd);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern IntPtr FindWindow(string className, string windowName);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern int GetClassName(IntPtr hwnd, StringBuilder value, int count);
        public static bool HasTrayWindow() { return FindWindow("Shell_TrayWnd", null) != IntPtr.Zero; }
        public static int MainWindows(int pid, bool visibleOnly) {
            int count = 0;
            EnumWindows((hwnd, param) => {
                uint owner; GetWindowThreadProcessId(hwnd, out owner);
                if (owner == pid && (!visibleOnly || IsWindowVisible(hwnd))) {
                    var name = new StringBuilder(256); GetClassName(hwnd, name, name.Capacity);
                    if (name.ToString() == "PrioModeWndClass") ++count;
                }
                return true;
            }, IntPtr.Zero);
            return count;
        }
    }
}
'@
}

function Ensure-TestDesktop {
    if ([PrioModeTests.Windows]::HasTrayWindow()) { return }
    # CI must exercise the real Shell_NotifyIcon implementation, not a test stub.
    Start-Process -FilePath (Join-Path $env:WINDIR 'explorer.exe') | Out-Null
    $deadline = [DateTime]::UtcNow.AddSeconds(30)
    while ([DateTime]::UtcNow -lt $deadline) {
        if ([PrioModeTests.Windows]::HasTrayWindow()) { return }
        Start-Sleep -Milliseconds 250
    }
    throw 'No Windows notification-area shell is available in this session; cannot verify real tray operation.'
}
