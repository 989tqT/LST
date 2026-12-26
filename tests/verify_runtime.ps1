param(
    [string]$BinDir = (Join-Path (Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)) "bin")
)
$ErrorActionPreference = "Stop"

Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class WinApiTest {
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool GetWindowDisplayAffinity(IntPtr h, out uint aff);
    [DllImport("user32.dll")] public static extern int GetWindowLong(IntPtr h, int idx);
    [DllImport("user32.dll")] public static extern IntPtr FindWindow(string cls, string title);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint dx, uint dy, uint d, UIntPtr e);
    [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte sc, uint f, UIntPtr e);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint msg, IntPtr wp, IntPtr lp);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    public static void ClickAt(int x, int y) {
        SetCursorPos(x, y);
        System.Threading.Thread.Sleep(40);
        mouse_event(0x0002, 0, 0, 0, UIntPtr.Zero);
        System.Threading.Thread.Sleep(40);
        mouse_event(0x0004, 0, 0, 0, UIntPtr.Zero);
    }
    public static void PressAltKey(byte vk) {
        keybd_event(0x12, 0, 0, UIntPtr.Zero); // alt down
        keybd_event(vk, 0, 0, UIntPtr.Zero);
        System.Threading.Thread.Sleep(40);
        keybd_event(vk, 0, 2, UIntPtr.Zero);
        keybd_event(0x12, 0, 2, UIntPtr.Zero); // alt up
    }
}
"@

$lstExe = Join-Path $BinDir "LST.exe"
$tgtExe = Join-Path $BinDir "clickthrough_target.exe"
$ocrPs = Join-Path $BinDir "ocr_worker.ps1"

if (-not (Test-Path $lstExe)) { throw "Missing $lstExe" }
if (-not (Test-Path $tgtExe)) { throw "Missing $tgtExe" }

# 1. verify ocr_worker.ps1 pipe protocol on synthetic en-us bgra image (zero temp files)
Write-Host "=== 1. OCR WORKER PIPE CHECK ==="
Add-Type -AssemblyName System.Drawing
$bmp = New-Object System.Drawing.Bitmap 380, 90, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.Clear([System.Drawing.Color]::FromArgb(255, 250, 250, 252))
$font = New-Object System.Drawing.Font "Segoe UI", 16
$br = [System.Drawing.SolidBrush]::new([System.Drawing.Color]::FromArgb(255, 20, 22, 26))
$g.DrawString("Display Settings`nGlass Opacity Control", $font, $br, 16, 14)
$g.Dispose()
$lock = $bmp.LockBits((New-Object System.Drawing.Rectangle 0, 0, 380, 90), [System.Drawing.Imaging.ImageLockMode]::ReadOnly, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
$raw = New-Object byte[] (380 * 90 * 4)
[System.Runtime.InteropServices.Marshal]::Copy($lock.Scan0, $raw, 0, $raw.Length)
$bmp.UnlockBits($lock)
$bmp.Dispose()
$b64 = [Convert]::ToBase64String($raw)

$psi = New-Object System.Diagnostics.ProcessStartInfo
$psi.FileName = "powershell.exe"
$psi.Arguments = "-NoProfile -ExecutionPolicy Bypass -File `"$ocrPs`" -LangTag en-US"
$psi.RedirectStandardInput = $true
$psi.RedirectStandardOutput = $true
$psi.UseShellExecute = $false
$psi.CreateNoWindow = $true
$ocrProc = [System.Diagnostics.Process]::Start($psi)
$readyLine = $ocrProc.StandardOutput.ReadLine()
Write-Host "OCR_READY: $readyLine"
$ocrProc.StandardInput.WriteLine("380 90 $b64")
$ocrProc.StandardInput.Flush()
$ocrResp = $ocrProc.StandardOutput.ReadLine()
Write-Host "OCR_RESP: $ocrResp"
$ocrProc.StandardInput.WriteLine("QUIT")
$ocrProc.StandardInput.Flush()
$ocrProc.WaitForExit(3000) | Out-Null

# 2. launch separate-process click target + LST.exe
Write-Host "=== 2. LIVE LST + CROSS-PROCESS CLICK-THROUGH CHECK ==="
$tOut = Join-Path $env:TEMP "lst_target_out.txt"
if (Test-Path $tOut) { Remove-Item $tOut -Force }
$tProc = Start-Process -FilePath $tgtExe -PassThru -RedirectStandardOutput $tOut -WindowStyle Normal
Start-Sleep -Milliseconds 400
$lstProc = Start-Process -FilePath $lstExe -PassThru
Start-Sleep -Milliseconds 1800

try {
    $lstHwnd = [WinApiTest]::FindWindow("LSTLensWindow", "LST")
    if ($lstHwnd -eq [IntPtr]::Zero) { throw "LSTLensWindow not found" }

    $aff = [uint32]0
    $okAff = [WinApiTest]::GetWindowDisplayAffinity($lstHwnd, [ref]$aff)
    $rc = New-Object WinApiTest+RECT
    [WinApiTest]::GetWindowRect($lstHwnd, [ref]$rc) | Out-Null
    $wsMb = [Math]::Round($lstProc.WorkingSet64 / 1MB, 1)
    $privMb = [Math]::Round($lstProc.PrivateMemorySize64 / 1MB, 1)
    Write-Host "LST_HWND=$lstHwnd | RECT=($($rc.L),$($rc.T),$($rc.R),$($rc.B)) [$($rc.R-$rc.L)x$($rc.B-$rc.T)]"
    Write-Host "LST_WDA: ok=$okAff affinity=0x$($aff.ToString('X'))"
    Write-Host "LST_MEM: working_set=${wsMb}MB private=${privMb}MB"

    $cx = [int](($rc.L + $rc.R) / 2)
    $cy = [int](($rc.T + $rc.B) / 2)

    # verify interactive mode blocks click to underlying process
    $exBefore = [WinApiTest]::GetWindowLong($lstHwnd, -20)
    Write-Host "EXSTYLE_INTERACTIVE=0x$($exBefore.ToString('X'))"
    [WinApiTest]::ClickAt($cx, $cy)
    Start-Sleep -Milliseconds 250
    $afterBlock = if (Test-Path $tOut) { Get-Content $tOut -Raw } else { "" }
    Write-Host "TARGET_AFTER_INTERACTIVE_CLICK: $($afterBlock.Trim())"

    # toggle pass-through via Alt+T (WM_HOTKEY 3)
    [WinApiTest]::PressAltKey(0x54) # 'T'
    Start-Sleep -Milliseconds 250
    $exPass = [WinApiTest]::GetWindowLong($lstHwnd, -20)
    $hasLayered = ($exPass -band 0x80000) -ne 0
    $hasTrans = ($exPass -band 0x20) -ne 0
    Write-Host "EXSTYLE_PASSTHROUGH=0x$($exPass.ToString('X')) layered=$hasLayered transparent=$hasTrans"

    # real cross-process click at exact same covered coordinates
    [WinApiTest]::ClickAt($cx, $cy)
    Start-Sleep -Milliseconds 300
    $afterPass = if (Test-Path $tOut) { Get-Content $tOut -Raw } else { "" }
    Write-Host "TARGET_AFTER_PASSTHROUGH_CLICK: $($afterPass.Trim())"

    # toggle back off via Alt+T
    [WinApiTest]::PressAltKey(0x54)
    Start-Sleep -Milliseconds 200
} finally {
    if ($lstProc -and -not $lstProc.HasExited) {
        [WinApiTest]::PostMessage($lstHwnd, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null # WM_CLOSE
        if (-not $lstProc.WaitForExit(2000)) { Stop-Process -Id $lstProc.Id -Force -ErrorAction SilentlyContinue }
    }
    if ($tProc -and -not $tProc.HasExited) {
        Stop-Process -Id $tProc.Id -Force -ErrorAction SilentlyContinue
    }
    if (Test-Path $tOut) { Remove-Item $tOut -Force -ErrorAction SilentlyContinue }
}
