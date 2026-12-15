param(
    [string]$ExePath = "c:\Dev\tSIP\tsip_winui\build_winui\Release\x64\tsip_winui.exe",
    [string]$OutDir = "c:\Dev\tSIP\docs\screenshots"
)

$ErrorActionPreference = "Stop"

Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
Add-Type -AssemblyName System.Drawing

Add-Type @"
using System;
using System.Runtime.InteropServices;

public static class Win32Resp {
    [StructLayout(LayoutKind.Sequential)]
    public struct INPUT {
        public uint type;
        public MOUSEINPUT mi;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct MOUSEINPUT {
        public int dx;
        public int dy;
        public uint mouseData;
        public uint dwFlags;
        public uint time;
        public IntPtr dwExtraInfo;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct RECT {
        public int Left;
        public int Top;
        public int Right;
        public int Bottom;
    }

    public const uint INPUT_MOUSE = 0;
    public const uint MOUSEEVENTF_MOVE = 0x0001;
    public const uint MOUSEEVENTF_LEFTDOWN = 0x0002;
    public const uint MOUSEEVENTF_LEFTUP = 0x0004;
    public const uint MOUSEEVENTF_VIRTUALDESK = 0x4000;
    public const uint MOUSEEVENTF_ABSOLUTE = 0x8000;

    [DllImport("user32.dll", SetLastError = true)]
    public static extern uint SendInput(uint nInputs, INPUT[] pInputs, int cbSize);

    [DllImport("user32.dll")]
    public static extern bool SetWindowPos(IntPtr hWnd, IntPtr hWndInsertAfter, int X, int Y, int cx, int cy, uint uFlags);

    [DllImport("user32.dll")]
    public static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);

    [DllImport("user32.dll")]
    public static extern bool GetWindowRect(IntPtr hWnd, out RECT lpRect);

    [DllImport("user32.dll")]
    public static extern bool SetForegroundWindow(IntPtr hWnd);

    [DllImport("user32.dll")]
    public static extern int GetSystemMetrics(int nIndex);

    [DllImport("user32.dll")]
    public static extern uint GetDpiForWindow(IntPtr hwnd);

    [DllImport("user32.dll")]
    public static extern bool SetProcessDpiAwarenessContext(IntPtr value);

    private static void SendMouseAbs(int x, int y, uint flags) {
        int vx = GetSystemMetrics(76);
        int vy = GetSystemMetrics(77);
        int vw = Math.Max(1, GetSystemMetrics(78));
        int vh = Math.Max(1, GetSystemMetrics(79));
        int ax = (int)Math.Round(((x - vx) * 65535.0) / Math.Max(1, vw - 1));
        int ay = (int)Math.Round(((y - vy) * 65535.0) / Math.Max(1, vh - 1));
        INPUT[] inp = new INPUT[1];
        inp[0].type = INPUT_MOUSE;
        inp[0].mi.dx = ax;
        inp[0].mi.dy = ay;
        inp[0].mi.dwFlags = flags | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
        SendInput(1, inp, Marshal.SizeOf(typeof(INPUT)));
    }

    public static void DragAndDrop(int x1, int y1, int x2, int y2) {
        SendMouseAbs(x1, y1, MOUSEEVENTF_MOVE);
        System.Threading.Thread.Sleep(70);
        SendMouseAbs(x1, y1, MOUSEEVENTF_LEFTDOWN);
        System.Threading.Thread.Sleep(90);
        int steps = 14;
        for (int i = 1; i <= steps; i++) {
            int cx = x1 + ((x2 - x1) * i) / steps;
            int cy = y1 + ((y2 - y1) * i) / steps;
            SendMouseAbs(cx, cy, MOUSEEVENTF_MOVE);
            System.Threading.Thread.Sleep(18);
        }
        System.Threading.Thread.Sleep(140);
        SendMouseAbs(x2, y2, MOUSEEVENTF_MOVE | MOUSEEVENTF_LEFTUP);
        System.Threading.Thread.Sleep(320);
    }
}
"@

if (-not (Test-Path $OutDir)) { New-Item -ItemType Directory -Path $OutDir -Force | Out-Null }

$settingsDir = Join-Path $env:LOCALAPPDATA "tSIP"
$settingsPath = Join-Path $settingsDir "settings.json"
$logPath = Join-Path $settingsDir "tsip_winui.log"
$backupPath = Join-Path $env:TEMP ("tsip_settings_3a4_bak_" + [guid]::NewGuid().ToString("N") + ".json")
$hadBackup = $false
$proc = $null

function Get-El([System.Windows.Automation.AutomationElement]$root, [string]$id, [int]$timeoutMs = 5000) {
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $cond = New-Object System.Windows.Automation.PropertyCondition(
        [System.Windows.Automation.AutomationElement]::AutomationIdProperty, $id)
    while ($sw.ElapsedMilliseconds -lt $timeoutMs) {
        $el = $root.FindFirst([System.Windows.Automation.TreeScope]::Descendants, $cond)
        if ($null -ne $el) { return $el }
        Start-Sleep -Milliseconds 100
    }
    throw "Element '$id' not found within ${timeoutMs}ms"
}

function Drag-Slot([System.Windows.Automation.AutomationElement]$root, [string]$srcId, [string]$dstId) {
    $s = Get-El $root $srcId
    $d = Get-El $root $dstId
    $sr = $s.Current.BoundingRectangle
    $dr = $d.Current.BoundingRectangle
    $x1 = [int][Math]::Round($sr.X + $sr.Width / 2.0)
    $y1 = [int][Math]::Round($sr.Y + $sr.Height / 2.0)
    $x2 = [int][Math]::Round($dr.X + $dr.Width / 2.0)
    $y2 = [int][Math]::Round($dr.Y + $dr.Height / 2.0)
    [Win32Resp]::DragAndDrop($x1, $y1, $x2, $y2)
}

function Select-Density([System.Windows.Automation.AutomationElement]$root, [string]$label) {
    $box = Get-El $root "BlfDensityBox"
    $ec = $box.GetCurrentPattern([System.Windows.Automation.ExpandCollapsePattern]::Pattern)
    $ec.Expand()
    Start-Sleep -Milliseconds 200
    $cond = New-Object System.Windows.Automation.PropertyCondition(
        [System.Windows.Automation.AutomationElement]::NameProperty, $label)
    $item = $box.FindFirst([System.Windows.Automation.TreeScope]::Descendants, $cond)
    if ($null -eq $item) {
        $item = [System.Windows.Automation.AutomationElement]::RootElement.FindFirst(
            [System.Windows.Automation.TreeScope]::Descendants, $cond)
    }
    if ($null -eq $item) { throw "Density item '$label' not found" }
    $sel = $item.GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern)
    $sel.Select()
    Start-Sleep -Milliseconds 300
}

function Capture-Win([IntPtr]$hwnd, [string]$filePath) {
    $rect = New-Object Win32Resp+RECT
    [Win32Resp]::GetWindowRect($hwnd, [ref]$rect) | Out-Null
    $w = [Math]::Max(1, $rect.Right - $rect.Left)
    $h = [Math]::Max(1, $rect.Bottom - $rect.Top)
    $bmp = New-Object System.Drawing.Bitmap($w, $h)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    try {
        $g.CopyFromScreen($rect.Left, $rect.Top, 0, 0, (New-Object System.Drawing.Size($w, $h)))
        $bmp.Save($filePath, [System.Drawing.Imaging.ImageFormat]::Png)
    } finally {
        $g.Dispose()
        $bmp.Dispose()
    }
    Write-Host "Saved screenshot: $filePath (${w}x${h})"
}

function Assert-True([bool]$cond, [string]$msg) {
    if (-not $cond) { throw "ASSERTION FAILED: $msg" }
    Write-Host "PASS: $msg"
}

try {
    try { [Win32Resp]::SetProcessDpiAwarenessContext([IntPtr](-4)) | Out-Null } catch {}

    if (-not (Test-Path $ExePath)) { throw "Exe not found: $ExePath" }
    if (-not (Test-Path $settingsDir)) { New-Item -ItemType Directory -Path $settingsDir -Force | Out-Null }
    if (Test-Path $settingsPath) {
        Copy-Item -Path $settingsPath -Destination $backupPath -Force
        $hadBackup = $true
    }

    $seed = @'
{
  "blf_sidecar": {
    "schema_version": 3,
    "row_count": 6,
    "density": "standard",
    "locked": true,
    "next_id_seq": 7,
    "keys": [
      { "id": "key_1", "ext": "101", "name": "Front Desk Reception", "row": 0, "col": 0, "click_action": 0 },
      { "id": "key_2", "ext": "102", "name": "Support Queue", "row": 1, "col": 0, "click_action": 0 },
      { "id": "key_3", "ext": "105", "name": "Chris Dispatch", "row": 2, "col": 0, "click_action": 0 },
      { "id": "key_4", "ext": "701", "name": "Park 1", "row": 0, "col": 1, "click_action": 0 },
      { "id": "key_5", "ext": "702", "name": "Park 2", "row": 1, "col": 1, "click_action": 0 },
      { "id": "key_6", "ext": "703", "name": "Park 3", "row": 2, "col": 1, "click_action": 0 }
    ]
  }
}
'@
    [System.IO.File]::WriteAllText($settingsPath, $seed, (New-Object System.Text.UTF8Encoding($false)))

    $proc = Start-Process -FilePath $ExePath -PassThru
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $root = $null
    while ($sw.ElapsedMilliseconds -lt 15000) {
        if ($proc.HasExited) { throw "tsip_winui exited prematurely" }
        if ($proc.MainWindowHandle -ne [IntPtr]::Zero) {
            try {
                $cand = [System.Windows.Automation.AutomationElement]::FromHandle($proc.MainWindowHandle)
                $cond = New-Object System.Windows.Automation.PropertyCondition(
                    [System.Windows.Automation.AutomationElement]::AutomationIdProperty, "SidecarLockBtn")
                if ($null -ne $cand.FindFirst([System.Windows.Automation.TreeScope]::Descendants, $cond)) {
                    $root = $cand
                    break
                }
            } catch {}
        }
        Start-Sleep -Milliseconds 150
    }
    if ($null -eq $root) { throw "Timed out waiting for UIA tree" }

    $hwnd = $proc.MainWindowHandle
    [Win32Resp]::SetForegroundWindow($hwnd) | Out-Null
    $dpi = [Win32Resp]::GetDpiForWindow($hwnd)
    $scale = if ($dpi -gt 0) { $dpi / 96.0 } else { 1.0 }
    Write-Host "Detected window DPI: $dpi (scale=${scale}x)"

    $logLenBeforeResize = if (Test-Path $logPath) { (Get-Item $logPath).Length } else { 0 }

    # 1. Responsive sizing checks + after screenshots at 900x650, 1100x750, 1920x1080, 2560x1440
    $sizes = @(
        @{ W = 900;  H = 650;  Max = $false; Tag = "900x650" },
        @{ W = 1100; H = 750;  Max = $false; Tag = "1100x750" },
        @{ W = 1920; H = 1080; Max = $false; Tag = "1920x1080" },
        @{ W = 2560; H = 1440; Max = $true;  Tag = "2560x1440" }
    )
    foreach ($sz in $sizes) {
        if ($sz.Max) {
            [Win32Resp]::ShowWindow($hwnd, 3) | Out-Null
        } else {
            [Win32Resp]::ShowWindow($hwnd, 9) | Out-Null
            [Win32Resp]::SetWindowPos($hwnd, [IntPtr]::Zero, 0, 0, $sz.W, $sz.H, 0x0040) | Out-Null
        }
        Start-Sleep -Milliseconds 450

        $phoneRect = (Get-El $root "PhonePanel").Current.BoundingRectangle
        $kpRect = (Get-El $root "KeypadBtn_1").Current.BoundingRectangle
        $sidecarRect = (Get-El $root "SidecarPanel").Current.BoundingRectangle
        $r0c0 = (Get-El $root "BlfSlot_r0_c0").Current.Name
        $r0c1 = (Get-El $root "BlfSlot_r0_c1").Current.Name

        $phoneEffW = $phoneRect.Width / $scale
        $kpEffH = $kpRect.Height / $scale
        $sidecarEffW = $sidecarRect.Width / $scale

        Assert-True ($phoneEffW -le 365) "$($sz.Tag): PhonePanel width bounded (${phoneEffW} eff px <= 365)"
        Assert-True ($kpEffH -le 68) "$($sz.Tag): KeypadBtn_1 height bounded (${kpEffH} eff px <= 68)"
        Assert-True ($sidecarEffW -le 800) "$($sz.Tag): SidecarPanel width bounded (${sidecarEffW} eff px <= 800)"
        Assert-True ($r0c0 -eq "Front Desk Reception (101)" -and $r0c1 -eq "Park 1 (701)") "$($sz.Tag): BLF positions unchanged after resize (r0c0='$r0c0', r0c1='$r0c1')"

        Capture-Win $hwnd (Join-Path $OutDir "m3a4_after_$($sz.Tag).png")
    }

    $logLenAfterResize = if (Test-Path $logPath) { (Get-Item $logPath).Length } else { 0 }
    Assert-True ($logLenAfterResize -eq $logLenBeforeResize) "Resizing produces zero SIP/BLF log activity"

    # Restore to 1100x750 for density & drag-and-drop tests
    [Win32Resp]::ShowWindow($hwnd, 9) | Out-Null
    [Win32Resp]::SetWindowPos($hwnd, [IntPtr]::Zero, 0, 0, 1100, 750, 0x0040) | Out-Null
    Start-Sleep -Milliseconds 350

    # 2. Density switching & drag-and-drop in each density
    Select-Density $root "Compact"
    $hCompact = (Get-El $root "BlfSlot_r0_c0").Current.BoundingRectangle.Height / $scale
    Select-Density $root "Standard"
    $hStandard = (Get-El $root "BlfSlot_r0_c0").Current.BoundingRectangle.Height / $scale
    Select-Density $root "Large"
    $hLarge = (Get-El $root "BlfSlot_r0_c0").Current.BoundingRectangle.Height / $scale
    Assert-True ($hCompact -lt $hStandard -and $hStandard -lt $hLarge) "Density heights scale strictly: Compact=$hCompact < Standard=$hStandard < Large=$hLarge"

    # Locked-mode rejection
    Drag-Slot $root "BlfSlot_r0_c0" "BlfSlot_r4_c0"
    Assert-True ((Get-El $root "BlfSlot_r0_c0").Current.Name -eq "Front Desk Reception (101)") "Locked rejects drag"

    # Unlock & test drag-and-drop in Large, Standard, and Compact
    $lockPat = (Get-El $root "SidecarLockBtn").GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern)
    $lockPat.Invoke()
    Start-Sleep -Milliseconds 300

    # Large density drag: r0_c0 -> r4_c0
    Drag-Slot $root "BlfSlot_r0_c0" "BlfSlot_r4_c0"
    Assert-True ((Get-El $root "BlfSlot_r4_c0").Current.Name -eq "Front Desk Reception (101)") "Large density drag-and-drop works"

    # Compact density drag: r4_c0 -> r4_c1
    Select-Density $root "Compact"
    Drag-Slot $root "BlfSlot_r4_c0" "BlfSlot_r4_c1"
    Assert-True ((Get-El $root "BlfSlot_r4_c1").Current.Name -eq "Front Desk Reception (101)") "Compact density drag-and-drop works"

    # Standard density drag (swap): r4_c1 <-> r0_c1
    Select-Density $root "Standard"
    Drag-Slot $root "BlfSlot_r4_c1" "BlfSlot_r0_c1"
    Assert-True ((Get-El $root "BlfSlot_r0_c1").Current.Name -eq "Front Desk Reception (101)") "Standard density drag swap works"
    Assert-True ((Get-El $root "BlfSlot_r4_c1").Current.Name -eq "Park 1 (701)") "Standard density swap places Park 1 at r4_c1"

    # Cancel restores original layout
    $cancelPat = (Get-El $root "SidecarCancelBtn").GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern)
    $cancelPat.Invoke()
    Start-Sleep -Milliseconds 300
    Assert-True ((Get-El $root "BlfSlot_r0_c0").Current.Name -eq "Front Desk Reception (101)") "Cancel restores Front Desk at r0_c0"

    Write-Host "ALL MILESTONE 3A.4 RESPONSIVE & DENSITY UIA TESTS PASSED"
}
finally {
    if ($null -ne $proc -and -not $proc.HasExited) {
        try { $proc.CloseMainWindow() | Out-Null } catch {}
        if (-not $proc.WaitForExit(3000)) { try { $proc.Kill() } catch {} }
    }
    if ($hadBackup -and (Test-Path $backupPath)) {
        Copy-Item -Path $backupPath -Destination $settingsPath -Force
        Remove-Item -Path $backupPath -Force -ErrorAction SilentlyContinue
    } elseif (Test-Path $settingsPath) {
        Remove-Item -Path $settingsPath -Force -ErrorAction SilentlyContinue
    }
}
