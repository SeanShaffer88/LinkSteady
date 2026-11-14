#requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string] $Executable,
    [Parameter(Mandatory)][string] $ClassName,
    [Parameter(Mandatory)][uint32] $IconId
)
$ErrorActionPreference = 'Stop'
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class LinkSteadyWin32 {
    [StructLayout(LayoutKind.Sequential)]
    public struct IconId {
        public uint cbSize;
        public IntPtr hWnd;
        public uint uID;
        public Guid guid;
    }
    [StructLayout(LayoutKind.Sequential)]
    public struct Rect { public int left, top, right, bottom; }
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern IntPtr FindWindow(string cls, string name);
    public static IntPtr FindTrayWindow(string cls) => FindWindow(cls, null);
    [DllImport("user32.dll")]
    public static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
    [DllImport("user32.dll", SetLastError = true)]
    public static extern bool PostMessage(IntPtr hwnd, uint msg, IntPtr wp, IntPtr lp);
    [DllImport("shell32.dll")]
    public static extern int Shell_NotifyIconGetRect(ref IconId id, out Rect rect);
}
'@
$exe = (Resolve-Path -LiteralPath $Executable).Path
if ([LinkSteadyWin32]::FindTrayWindow($ClassName) -ne 0) { throw 'An existing instance owns the tray window.' }
$app = Start-Process -FilePath $exe -WindowStyle Hidden -PassThru
$window = [IntPtr]::Zero
try {
    $deadline = [DateTime]::UtcNow.AddSeconds(10)
    $owned = $false
    $registered = $false
    $rect = [LinkSteadyWin32+Rect]::new()
    $id = [LinkSteadyWin32+IconId]::new()
    $id.cbSize = [Runtime.InteropServices.Marshal]::SizeOf($id)
    $id.uID = $IconId
    do {
        if ($app.HasExited) { throw "Tray process exited $($app.ExitCode) at launch." }
        $candidate = [LinkSteadyWin32]::FindTrayWindow($ClassName)
        [uint32] $candidatePid = 0
        if ($candidate -ne 0) {
            $null = [LinkSteadyWin32]::GetWindowThreadProcessId($candidate,[ref]$candidatePid)
        }
        if ($candidatePid -eq $app.Id) {
            $window = $candidate
            $owned = $true
            $id.hWnd = $window
            $shellResult = [LinkSteadyWin32]::Shell_NotifyIconGetRect([ref]$id, [ref]$rect)
            $registered = $shellResult -eq 0
        }
        if (!$registered) { Start-Sleep -Milliseconds 100 }
    } until ($registered -or [DateTime]::UtcNow -ge $deadline)
    if (!$owned) { throw 'Could not identify the process-owned tray window.' }
    if (!$registered) { throw "Explorer tray icon lookup returned HRESULT $shellResult." }
    Start-Sleep -Milliseconds 500
    $app.Refresh()
    $startCpu = $app.TotalProcessorTime.TotalMilliseconds
    $watch = [Diagnostics.Stopwatch]::StartNew()
    Start-Sleep -Seconds 5
    $watch.Stop()
    $app.Refresh()
    $cpu = $app.TotalProcessorTime.TotalMilliseconds - $startCpu
    $working = $app.WorkingSet64
    $private = $app.PrivateMemorySize64
    $duplicate = Start-Process -FilePath $exe -WindowStyle Hidden -PassThru
    try {
        if (!$duplicate.WaitForExit(5000)) { throw 'A duplicate tray process stayed active.' }
        $duplicateExit = $duplicate.ExitCode
        if ($duplicateExit -ne 0) { throw "Duplicate exited $duplicateExit." }
    } finally {
        if (!$duplicate.HasExited) { $duplicate.Kill(); $duplicate.WaitForExit() }
        $duplicate.Dispose()
    }
    if ($app.HasExited -or [LinkSteadyWin32]::FindTrayWindow($ClassName) -ne $window) {
        throw 'Duplicate launch disrupted the original tray window.'
    }
    if (![LinkSteadyWin32]::PostMessage($window, 0x0010, 0, 0)) { throw 'WM_CLOSE failed.' }
    if (!$app.WaitForExit(7000)) { throw 'Tray process did not quit after WM_CLOSE.' }
    if ($app.ExitCode -ne 0) { throw "Tray process exited $($app.ExitCode)." }
    $afterClose = [LinkSteadyWin32]::Shell_NotifyIconGetRect([ref]$id, [ref]$rect)
    if ($afterClose -eq 0) { throw 'Explorer still reports the icon after close.' }
    [pscustomobject]@{
        executable = $exe
        registeredWithExplorer = $true
        duplicateExit = $duplicateExit
        quitExit = $app.ExitCode
        iconRemoved = $true
        idleIntervalMs = [math]::Round($watch.Elapsed.TotalMilliseconds)
        observedCpuMs = $cpu
        workingSetBytes = $working
        privateBytes = $private
    } | ConvertTo-Json
} finally {
    if (!$app.HasExited) {
        if ($window -ne [IntPtr]::Zero) { $null = [LinkSteadyWin32]::PostMessage($window, 0x0010, 0, 0) }
        if (!$app.WaitForExit(3000)) { $app.Kill(); $app.WaitForExit() }
    }
    $app.Dispose()
}
