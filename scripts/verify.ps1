# scripts/verify.ps1 -- 窗口截图取证（走 Shell 启动 + 任务管理器几何比对 + 截图）
# 用法:
#   powershell -File scripts\verify.ps1              # 截图 + 输出 build\v_top.png
#   powershell -File scripts\verify.ps1 -Expand      # 展开:额外输出 v_expanded.png
#
# 🔴 本文件必须带 UTF-8 BOM：PowerShell 5.1 对无 BOM 的 .ps1 按 ANSI 解析 ⇒ 中文会变乱码。
param([switch]$Expand, [switch]$NoLaunch)
$ErrorActionPreference = 'Continue'
$root = Split-Path $PSScriptRoot -Parent
$build = Join-Path $root 'build\release'
$exe = Join-Path $build 'memoc.exe'

Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class VerifyWin {
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool MoveWindow(IntPtr h, int x, int y, int w, int h2, bool repaint);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint x, uint y, int d, UIntPtr e);
  public struct RECT { public int L, T, R, B; }
}
"@
[void][VerifyWin]::SetProcessDPIAware()
Add-Type -AssemblyName System.Windows.Forms, System.Drawing

function Snap([IntPtr]$hwnd, [string]$file) {
    $r = New-Object VerifyWin+RECT
    [void][VerifyWin]::GetWindowRect($hwnd, [ref]$r)
    $w = $r.R - $r.L; $ht = $r.B - $r.T
    $bmp = New-Object System.Drawing.Bitmap($w, $ht)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($r.L, $r.T, 0, 0, (New-Object System.Drawing.Size($w, $ht)))
    $g.Dispose()
    $bmp.Save($file, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    Write-Host ("已保存: " + $file)
}

function Get-TaskmgrHwnd {
    $p = Get-Process taskmgr -ErrorAction SilentlyContinue |
        Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object -First 1
    if ($p) { return $p.MainWindowHandle }
    return [IntPtr]::Zero
}

if (-not (Test-Path $exe)) { Write-Host '未找到 memoc.exe,请先构建'; exit 1 }

if (-not $NoLaunch) {
    Get-Process memoc -ErrorAction SilentlyContinue | Stop-Process -Force
    Start-Sleep -Seconds 1
    # 必须经 Shell(explorer) 启动:终端里直起的 GUI 会被并入终端进程组,窗口几何量不准
    explorer.exe $exe
    Start-Sleep -Seconds 6
}

# 任务管理器(没开就拉起)先摆到左上,便于做窗口几何对照
if ((Get-TaskmgrHwnd) -eq [IntPtr]::Zero) { Start-Process taskmgr.exe; Start-Sleep -Seconds 5 }
$tm = Get-TaskmgrHwnd
[void][VerifyWin]::MoveWindow($tm, 60, 120, 1050, 700, $true)

# 把应用窗口挪到右侧并置前,单独截一张
$app = (Get-Process memoc -ErrorAction SilentlyContinue |
    Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object -First 1).MainWindowHandle
if ($app) {
    [void][VerifyWin]::MoveWindow($app, 1140, 130, 730, 510, $true)
    Start-Sleep -Milliseconds 500
    [void][VerifyWin]::SetForegroundWindow($app)
    Start-Sleep -Milliseconds 400
    Snap $app (Join-Path $build 'v_app.png')
}

# 滚回任务管理器列表顶部再截
[void][VerifyWin]::SetForegroundWindow($tm)
Start-Sleep -Milliseconds 700
$r = New-Object VerifyWin+RECT
[void][VerifyWin]::GetWindowRect($tm, [ref]$r)
[void][VerifyWin]::SetCursorPos([int]($r.L + ($r.R - $r.L) * 0.4), [int]($r.T + ($r.B - $r.T) * 0.5))
Start-Sleep -Milliseconds 300
for ($i = 0; $i -lt 50; $i++) {
    [VerifyWin]::mouse_event(0x0800, 0, 0, -120, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 20
}
Start-Sleep -Milliseconds 800
Snap $tm (Join-Path $build 'v_top.png')

if ($Expand) {
    [void][VerifyWin]::SetCursorPos($r.L + 78, $r.T + 199)
    Start-Sleep -Milliseconds 300
    [VerifyWin]::mouse_event(2, 0, 0, 0, [UIntPtr]::Zero)
    [VerifyWin]::mouse_event(4, 0, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 2000
    Snap $tm (Join-Path $build 'v_expanded.png')
}
Write-Host ("结束: pid=" + (Get-Process memoc -EA SilentlyContinue).Id)
exit 0
