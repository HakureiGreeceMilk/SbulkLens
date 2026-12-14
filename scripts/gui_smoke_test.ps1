param([string]$ExePath = '')
# SbulkLens GUI smoke test:
#  - launches the real executable
#  - starts a whole-system-drive (C:\) scan from the UI command path
#  - verifies the window remains responsive and can be moved during the scan
#  - pauses/resumes and cancels; cancellation must complete within 2 seconds
#  - repeats a short cancel flow in "all local disks" mode
# Run from the project root: powershell -ExecutionPolicy Bypass -File scripts\gui_smoke_test.ps1
$ErrorActionPreference = 'Continue'
$root = Split-Path -Parent $PSScriptRoot
$exe = if ($ExePath) { $ExePath } else { Join-Path $root 'dist\SbulkLens.exe' }
if (-not (Test-Path $exe)) {
    Write-Host "Executable not found: $exe"
    Write-Host 'Build first with scripts\build.ps1.'
    exit 1
}
$existing = Get-Process -Name SbulkLens -ErrorAction SilentlyContinue
if ($existing) {
    Write-Host 'NOTE: an existing SbulkLens.exe is running; please close it before this test.'
    exit 1
}

Add-Type -TypeDefinition @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public class GuiSmoke {
    public delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder sb, int n);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowText(IntPtr h, StringBuilder sb, int n);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint msg, IntPtr w, IntPtr l);
    [DllImport("user32.dll", SetLastError=true)] public static extern IntPtr SendMessageTimeout(IntPtr h, uint msg, IntPtr w, IntPtr l, uint flags, uint timeout, out IntPtr result);
    [DllImport("user32.dll")] public static extern bool IsHungAppWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr ctx);
    public struct RECT { public int Left, Top, Right, Bottom; }
    public static IntPtr FindForPid(uint pid, string cls) {
        IntPtr found = IntPtr.Zero;
        EnumWindows((h, l) => {
            uint p; GetWindowThreadProcessId(h, out p);
            if (p == pid) {
                var c = new StringBuilder(256); GetClassName(h, c, 256);
                if (c.ToString() == cls) { found = h; return false; }
            }
            return true;
        }, IntPtr.Zero);
        return found;
    }
    public static string Title(IntPtr h) {
        var sb = new StringBuilder(512); GetWindowText(h, sb, 512); return sb.ToString();
    }
}
'@

$pass = 0
$fail = 0
function Check([bool]$cond, [string]$name) {
    if ($cond) { $script:pass++; Write-Host "  [PASS] $name" }
    else { $script:fail++; Write-Host "  [FAIL] $name" }
}
function Get-State([IntPtr]$h) {
    $r = [IntPtr]::Zero
    $ok = [GuiSmoke]::SendMessageTimeout($h, 0x8001, [IntPtr]::Zero, [IntPtr]::Zero, 2, 500, [ref]$r)
    if ($ok -eq [IntPtr]::Zero) { return -1 }
    return [int]$r
}
function Wait-State([IntPtr]$h, [int[]]$targets, [int]$timeoutMs) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt $timeoutMs) {
        $s = Get-State $h
        if ($targets -contains $s) { return $s }
        Start-Sleep -Milliseconds 50
    }
    return (Get-State $h)
}
function Is-Responsive([IntPtr]$h) {
    if ([GuiSmoke]::IsHungAppWindow($h)) { return $false }
    $r = [IntPtr]::Zero
    $ok = [GuiSmoke]::SendMessageTimeout($h, 0, [IntPtr]::Zero, [IntPtr]::Zero, 2, 300, [ref]$r)
    return ($ok -ne [IntPtr]::Zero)
}
function Cmd([IntPtr]$h, [int]$id) { [GuiSmoke]::PostMessage($h, 0x0111, [IntPtr]$id, [IntPtr]::Zero) | Out-Null }

[GuiSmoke]::SetThreadDpiAwarenessContext([IntPtr](-4)) | Out-Null
$logOut = Join-Path $root 'build\gui_stdout.txt'
$logErr = Join-Path $root 'build\gui_stderr.txt'
$proc = Start-Process -FilePath $exe -WorkingDirectory (Join-Path $root 'dist') -RedirectStandardOutput $logOut -RedirectStandardError $logErr -PassThru
$hwnd = [IntPtr]::Zero
$sw = [Diagnostics.Stopwatch]::StartNew()
while ($sw.ElapsedMilliseconds -lt 10000 -and $hwnd -eq [IntPtr]::Zero) {
    Start-Sleep -Milliseconds 150
    $hwnd = [GuiSmoke]::FindForPid([uint32]$proc.Id, 'SbulkLensMainWindow')
}
if ($hwnd -eq [IntPtr]::Zero) { Write-Host 'FAILED: main window did not appear'; exit 1 }
Start-Sleep -Milliseconds 500
Write-Host "Launched SbulkLens: PID=$($proc.Id) title=[$([GuiSmoke]::Title($hwnd))]"
Check ((Get-State $hwnd) -eq 0) 'idle at startup'

# Keep a copy of the window position for a non-blocking move test.
$rect = New-Object GuiSmoke+RECT
[GuiSmoke]::GetWindowRect($hwnd, [ref]$rect) | Out-Null
$origX = $rect.Left; $origY = $rect.Top
Check ([GuiSmoke]::SetWindowPos($hwnd, [IntPtr]::Zero, $origX + 16, $origY + 10, 0, 0, 0x0001 -bor 0x0004 -bor 0x0010)) 'window can be moved while idle'
[GuiSmoke]::SetWindowPos($hwnd, [IntPtr]::Zero, $origX, $origY, 0, 0, 0x0001 -bor 0x0004 -bor 0x0010) | Out-Null

Write-Host "== Whole system drive scan: start / responsive / move / pause / resume / cancel =="
Cmd $hwnd 1001
$state = Wait-State $hwnd @(1,2,3,4) 4000
Check ($state -eq 1) 'whole-system-drive scan starts (state=scanning)'
Check $state -eq 1 'whole-disk entry works: system drive root scan is running'

$responsive = $true
$moveOk = $true
$stillScanning = $true
for ($i = 0; $i -lt 7; $i++) {
    Start-Sleep -Milliseconds 160
    if (-not (Is-Responsive $hwnd)) { $responsive = $false }
    $s = Get-State $hwnd
    if ($i -eq 2) {
        # Move while the scan is in progress; this is a cross-thread window operation.
        $okMove = [GuiSmoke]::SetWindowPos($hwnd, [IntPtr]::Zero, $origX + 24, $origY + 14, 0, 0, 0x0001 -bor 0x0004 -bor 0x0010)
        if (-not $okMove) { $moveOk = $false }
    }
    if ($i -eq 3) { [GuiSmoke]::SetWindowPos($hwnd, [IntPtr]::Zero, $origX, $origY, 0, 0, 0x0001 -bor 0x0004 -bor 0x0010) | Out-Null }
    if ($s -ne 1) { $stillScanning = $false; break }
}
Check $responsive 'UI message pump stays responsive during whole-drive scan (no Not Responding)'
Check $moveOk 'window move request succeeds while scan is active'
Check $stillScanning 'scan remains active while exercising UI'
Check (-not [GuiSmoke]::IsHungAppWindow($hwnd)) 'IsHungAppWindow is false during scan'

Cmd $hwnd 1002
$state = Wait-State $hwnd @(2) 2500
Check ($state -eq 2) 'pause reaches paused state'
Start-Sleep -Milliseconds 350
Check ((Get-State $hwnd) -eq 2) 'scan remains paused'
Check (Is-Responsive $hwnd) 'UI responsive while paused'
Cmd $hwnd 1002
$state = Wait-State $hwnd @(1) 2500
Check ($state -eq 1) 'resume returns to scanning'

$sw = [Diagnostics.Stopwatch]::StartNew()
Cmd $hwnd 1003
$state = Wait-State $hwnd @(0) 5000
$cancelSeconds = $sw.Elapsed.TotalSeconds
$titleAfter = [GuiSmoke]::Title($hwnd)
Check ($state -eq 0) 'cancel ends the scan (state back to idle)'
Check ($cancelSeconds -lt 2.0) ("cancel latency under 2s (actual {0:N3}s)" -f $cancelSeconds)
Check ($titleAfter -match '扫描已取消') "title reports cancelled scan: [$titleAfter]"
Check (Is-Responsive $hwnd) 'UI remains responsive after cancellation'

Write-Host "== All local disks mode: select / start / cancel =="
Cmd $hwnd 1113
Start-Sleep -Milliseconds 250
Check ((Get-State $hwnd) -eq 0) 'selecting all local disks keeps UI idle'
Cmd $hwnd 1001
$state = Wait-State $hwnd @(1,2,3,4) 4000
Check ($state -eq 1) 'all-local-disks summary scan starts'
$sw.Restart()
Cmd $hwnd 1003
$state = Wait-State $hwnd @(0) 5000
$cancelSeconds2 = $sw.Elapsed.TotalSeconds
Check ($state -eq 0) 'all-local-disks scan cancels cleanly'
Check ($cancelSeconds2 -lt 2.0) ("all-local cancel latency under 2s (actual {0:N3}s)" -f $cancelSeconds2)

# Close cleanly.
[GuiSmoke]::PostMessage($hwnd, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
$exited = $proc.WaitForExit(5000)
if (-not $exited) { $proc.Kill(); Check $false 'process exits on WM_CLOSE' }
else { Check $true 'process exits cleanly on WM_CLOSE' }

Write-Host ''
Write-Host "GUI smoke test summary: $pass passed, $fail failed"
if ($fail -eq 0) { exit 0 } else { exit 1 }
