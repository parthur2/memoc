# tray_uia_probe.ps1 - enumerate real tray icons via UI Automation (Windows 10/11).
# Commands:
#   list  <out>   : list tray icon buttons (overflow flyout + taskbar promoted area)
#   open  <out>   : make sure the overflow flyout is open + focused, then list
# Output lines are '|'-separated UTF-8: ICON|name|x|y|w|h|src
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes

$cmd = $args[0]
$outFile = $args[1]

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public class TrayUia {
  [StructLayout(LayoutKind.Sequential)]
  public struct POINT { public int X; public int Y; }
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int X, int Y);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
  [DllImport("user32.dll")] public static extern IntPtr WindowFromPoint(POINT p);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern int GetClassName(IntPtr hWnd, System.Text.StringBuilder s, int n);
  public static string ClassOf(IntPtr h) {
    if (h == IntPtr.Zero) return "<none>";
    var sb = new System.Text.StringBuilder(256);
    GetClassName(h, sb, 256);
    return h.ToString() + ":" + sb.ToString();
  }
  public static string Foreground() { return ClassOf(GetForegroundWindow()); }
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint dx, uint dy, uint d, IntPtr e);
  public static void Click() {
    mouse_event(0x02, 0, 0, 0, IntPtr.Zero);
    System.Threading.Thread.Sleep(80);
    mouse_event(0x04, 0, 0, 0, IntPtr.Zero);
  }
}
'@

$root = [System.Windows.Automation.AutomationElement]::RootElement
$lines = New-Object System.Collections.Generic.List[string]

function Get-RootKids {
    return $root.FindAll([System.Windows.Automation.TreeScope]::Children, [System.Windows.Automation.Condition]::TrueCondition)
}

function Get-Overflow {
    foreach ($w in Get-RootKids) {
        try { if ($w.Current.ClassName -eq 'TopLevelWindowForOverflowXamlIsland') { return $w } } catch { }
    }
    return $null
}

function Get-Taskbars {
    $r = @()
    foreach ($w in Get-RootKids) {
        try { if ($w.Current.ClassName -like 'Shell_*TrayWnd') { $r += $w } } catch { }
    }
    return $r
}

function Get-Chevron {
    # The chevron is a SystemTrayIcon button whose label means "show hidden icons"
    # (zh label contains U+9690, en label contains 'hidden').  Fallback: the leftmost
    # SystemTrayIcon button of the taskbar.
    foreach ($tb in Get-Taskbars) {
        $best = $null
        $all = $tb.FindAll([System.Windows.Automation.TreeScope]::Descendants, [System.Windows.Automation.Condition]::TrueCondition)
        foreach ($e in $all) {
            try {
                if ($e.Current.AutomationId -ne 'SystemTrayIcon') { continue }
                $nm = $e.Current.Name
                if (-not $nm) { continue }
                if ($nm.IndexOf([char]0x9690) -ge 0 -or $nm.ToLower().Contains('hidden')) { return $e }
                $r = $e.Current.BoundingRectangle
                if ($null -eq $best -or $r.X -lt $best.X) { $best = [pscustomobject]@{ E = $e; X = $r.X } }
            } catch { }
        }
        if ($null -ne $best) { return $best.E }
    }
    return $null
}

function Write-Icon($e, $src) {
    try {
        $c = $e.Current
        $r = $c.BoundingRectangle
        $nm = $c.Name -replace '\|', ' '
        $lines.Add(("ICON|{0}|{1}|{2}|{3}|{4}|{5}" -f $nm, [int]$r.X, [int]$r.Y, `
            [int]$r.Width, [int]$r.Height, $src))
    } catch { }
}

function List-Icons {
    $ov = Get-Overflow
    if ($null -ne $ov) {
        $all = $ov.FindAll([System.Windows.Automation.TreeScope]::Descendants, [System.Windows.Automation.Condition]::TrueCondition)
        foreach ($e in $all) {
            try { if ($e.Current.AutomationId -eq 'NotifyItemIcon') { Write-Icon $e 'overflow' } } catch { }
        }
    }
    foreach ($tb in Get-Taskbars) {
        $all = $tb.FindAll([System.Windows.Automation.TreeScope]::Descendants, [System.Windows.Automation.Condition]::TrueCondition)
        foreach ($e in $all) {
            try {
                if ($e.Current.AutomationId -eq 'NotifyItemIcon') { Write-Icon $e 'taskbar' }
            } catch { }
        }
    }
}

if ($cmd -eq 'list') {
    List-Icons
} elseif ($cmd -eq 'open') {
    $ov = Get-Overflow
    if ($null -eq $ov) {
        # only click the chevron when the panel is closed (clicking it again closes it)
        $ch = Get-Chevron
        if ($null -eq $ch) {
            $lines.Add('NOCHEVRON')
        } else {
            $r = $ch.Current.BoundingRectangle
            [TrayUia]::SetCursorPos([int]($r.X + $r.Width / 2), [int]($r.Y + $r.Height / 2))
            Start-Sleep -Milliseconds 200
            [TrayUia]::Click()
            Start-Sleep -Milliseconds 1600
        }
    }
    $ov = Get-Overflow
    if ($null -ne $ov) {
        try {
            $h = [IntPtr]$ov.Current.NativeWindowHandle
            if ($h -ne [IntPtr]::Zero) { [TrayUia]::SetForegroundWindow($h) }
            $lines.Add("focused overflow hwnd=$h")
        } catch { }
    }
    $lines.Add("foreground=" + [TrayUia]::Foreground())
    List-Icons
} else {
    $lines.Add("UNKNOWN command: $cmd")
}

[System.IO.File]::WriteAllLines($outFile, $lines, (New-Object System.Text.UTF8Encoding($false)))
Write-Output ("wrote " + $outFile + " lines=" + $lines.Count)
