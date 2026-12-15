param(
    [string]$ExePath = "c:\Dev\tSIP\tsip_winui\build_winui\Release\x64\tsip_winui.exe"
)

$ErrorActionPreference = "Stop"

Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes

Add-Type @"
using System;
using System.Runtime.InteropServices;

public static class Win32Input {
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

    public const uint INPUT_MOUSE = 0;
    public const uint MOUSEEVENTF_MOVE = 0x0001;
    public const uint MOUSEEVENTF_LEFTDOWN = 0x0002;
    public const uint MOUSEEVENTF_LEFTUP = 0x0004;
    public const uint MOUSEEVENTF_VIRTUALDESK = 0x4000;
    public const uint MOUSEEVENTF_ABSOLUTE = 0x8000;

    [DllImport("user32.dll", SetLastError = true)]
    public static extern uint SendInput(uint nInputs, INPUT[] pInputs, int cbSize);

    [DllImport("user32.dll")]
    public static extern bool SetCursorPos(int X, int Y);

    [DllImport("user32.dll")]
    public static extern bool SetForegroundWindow(IntPtr hWnd);

    [DllImport("user32.dll")]
    public static extern int GetSystemMetrics(int nIndex);

    [DllImport("user32.dll")]
    public static extern bool SetProcessDpiAwarenessContext(IntPtr value);

    private static void SendMouseAbs(int x, int y, uint flags) {
        int vx = GetSystemMetrics(76); // SM_XVIRTUALSCREEN
        int vy = GetSystemMetrics(77); // SM_YVIRTUALSCREEN
        int vw = Math.Max(1, GetSystemMetrics(78)); // SM_CXVIRTUALSCREEN
        int vh = Math.Max(1, GetSystemMetrics(79)); // SM_CYVIRTUALSCREEN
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
        System.Threading.Thread.Sleep(80);
        SendMouseAbs(x1, y1, MOUSEEVENTF_LEFTDOWN);
        System.Threading.Thread.Sleep(100);
        int steps = 16;
        for (int i = 1; i <= steps; i++) {
            int cx = x1 + ((x2 - x1) * i) / steps;
            int cy = y1 + ((y2 - y1) * i) / steps;
            SendMouseAbs(cx, cy, MOUSEEVENTF_MOVE);
            System.Threading.Thread.Sleep(22);
        }
        System.Threading.Thread.Sleep(180);
        SendMouseAbs(x2, y2, MOUSEEVENTF_MOVE | MOUSEEVENTF_LEFTUP);
        System.Threading.Thread.Sleep(350);
    }
}
"@

$settingsDir = Join-Path $env:LOCALAPPDATA "tSIP"
$settingsPath = Join-Path $settingsDir "settings.json"
$backupPath = Join-Path $env:TEMP ("tsip_settings_uia_backup_" + [guid]::NewGuid().ToString("N") + ".json")
$hadBackup = $false
$proc = $null

function Get-ElementByAutomationId([System.Windows.Automation.AutomationElement]$root, [string]$id, [int]$timeoutMs = 5000) {
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $cond = New-Object System.Windows.Automation.PropertyCondition(
        [System.Windows.Automation.AutomationElement]::AutomationIdProperty, $id)
    while ($sw.ElapsedMilliseconds -lt $timeoutMs) {
        $el = $root.FindFirst([System.Windows.Automation.TreeScope]::Descendants, $cond)
        if ($null -ne $el) { return $el }
        Start-Sleep -Milliseconds 100
    }
    throw "Could not find UIA element with AutomationId '$id' within ${timeoutMs}ms"
}

function Get-SlotName([System.Windows.Automation.AutomationElement]$root, [string]$id) {
    $el = Get-ElementByAutomationId $root $id
    return $el.Current.Name
}

function Get-ElementCenter([System.Windows.Automation.AutomationElement]$el) {
    $r = $el.Current.BoundingRectangle
    if ($r.Width -le 0 -or $r.Height -le 0) {
        throw "Element '$($el.Current.AutomationId)' has empty bounding rectangle"
    }
    return @{
        X = [int]([Math]::Round($r.X + $r.Width / 2.0))
        Y = [int]([Math]::Round($r.Y + $r.Height / 2.0))
    }
}

function Invoke-Button([System.Windows.Automation.AutomationElement]$el) {
    $pattern = $el.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern)
    $pattern.Invoke()
    Start-Sleep -Milliseconds 300
}

function Drag-Slot([System.Windows.Automation.AutomationElement]$root, [string]$srcId, [string]$dstId) {
    $srcEl = Get-ElementByAutomationId $root $srcId
    $dstEl = Get-ElementByAutomationId $root $dstId
    $p1 = Get-ElementCenter $srcEl
    $p2 = Get-ElementCenter $dstEl
    Write-Host "  Drag $srcId ($($p1.X),$($p1.Y)) -> $dstId ($($p2.X),$($p2.Y))"
    [Win32Input]::DragAndDrop($p1.X, $p1.Y, $p2.X, $p2.Y)
}

function Assert-Eq([string]$actual, [string]$expected, [string]$label) {
    if ($actual -ne $expected) {
        throw "ASSERTION FAILED [$label]: expected '$expected', got '$actual'"
    }
    Write-Host "PASS: $label -> '$actual'"
}

function Launch-App([string]$exe) {
    $p = Start-Process -FilePath $exe -PassThru
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $root = $null
    while ($sw.ElapsedMilliseconds -lt 15000) {
        if ($p.HasExited) { throw "tsip_winui exited prematurely with code $($p.ExitCode)" }
        if ($p.MainWindowHandle -ne [IntPtr]::Zero) {
            try {
                $cand = [System.Windows.Automation.AutomationElement]::FromHandle($p.MainWindowHandle)
                $cond = New-Object System.Windows.Automation.PropertyCondition(
                    [System.Windows.Automation.AutomationElement]::AutomationIdProperty, "SidecarLockBtn")
                $btn = $cand.FindFirst([System.Windows.Automation.TreeScope]::Descendants, $cond)
                if ($null -ne $btn) {
                    $root = $cand
                    break
                }
            } catch {}
        }
        Start-Sleep -Milliseconds 150
    }
    if ($null -eq $root) { throw "Timed out waiting for tsip_winui UIA tree" }
    [Win32Input]::SetForegroundWindow($p.MainWindowHandle) | Out-Null
    Start-Sleep -Milliseconds 300
    return @{ Process = $p; Root = $root }
}

try {
    try { [Win32Input]::SetProcessDpiAwarenessContext([IntPtr](-4)) | Out-Null } catch {}
    if (-not (Test-Path $ExePath)) {
        throw "Executable not found: $ExePath"
    }
    if (-not (Test-Path $settingsDir)) {
        New-Item -ItemType Directory -Path $settingsDir -Force | Out-Null
    }
    if (Test-Path $settingsPath) {
        Copy-Item -Path $settingsPath -Destination $backupPath -Force
        $hadBackup = $true
    }

    # Seed clean test settings (no SIP account, 5 rows)
    $seed = @'
{
  "blf_sidecar": {
    "schema_version": 2,
    "row_count": 5,
    "people_heading": "PEOPLE",
    "parking_heading": "PARKING",
    "locked": true,
    "next_id_seq": 5,
    "keys": [
      { "id": "key_1", "ext": "101", "name": "Front Desk", "group": "people", "row": 0, "col": 0, "click_action": 0 },
      { "id": "key_2", "ext": "102", "name": "Support", "group": "people", "row": 1, "col": 0, "click_action": 0 },
      { "id": "key_3", "ext": "701", "name": "Park 1", "group": "parking", "row": 0, "col": 1, "click_action": 0 },
      { "id": "key_4", "ext": "702", "name": "Park 2", "group": "parking", "row": 1, "col": 1, "click_action": 0 }
    ]
  }
}
'@
    [System.IO.File]::WriteAllText($settingsPath, $seed, [System.Text.Encoding]::UTF8)

    $app = Launch-App $ExePath
    $proc = $app.Process
    $root = $app.Root

    # 1. Locked-mode rejection
    Assert-Eq (Get-SlotName $root "BlfSlot_r0_c0") "Front Desk (101)" "Initial r0_c0"
    Drag-Slot $root "BlfSlot_r0_c0" "BlfSlot_r2_c0"
    Assert-Eq (Get-SlotName $root "BlfSlot_r0_c0") "Front Desk (101)" "Locked rejects drag from r0_c0"
    Assert-Eq (Get-SlotName $root "BlfSlot_r2_c0") "Empty" "Locked keeps r2_c0 Empty"

    # Unlock Edit Mode
    $lockBtn = Get-ElementByAutomationId $root "SidecarLockBtn"
    Invoke-Button $lockBtn

    # 2. Occupied -> Empty (within People)
    Drag-Slot $root "BlfSlot_r0_c0" "BlfSlot_r2_c0"
    Assert-Eq (Get-SlotName $root "BlfSlot_r0_c0") "Empty" "Occupied->Empty clears r0_c0"
    Assert-Eq (Get-SlotName $root "BlfSlot_r2_c0") "Front Desk (101)" "Occupied->Empty moves to r2_c0"

    # 3. People -> Parking
    Drag-Slot $root "BlfSlot_r2_c0" "BlfSlot_r2_c1"
    Assert-Eq (Get-SlotName $root "BlfSlot_r2_c0") "Empty" "People->Parking clears r2_c0"
    Assert-Eq (Get-SlotName $root "BlfSlot_r2_c1") "Front Desk (101)" "People->Parking moves to r2_c1"

    # 4. Occupied -> Occupied (Swap)
    Drag-Slot $root "BlfSlot_r2_c1" "BlfSlot_r0_c1"
    Assert-Eq (Get-SlotName $root "BlfSlot_r0_c1") "Front Desk (101)" "Swap places Front Desk at r0_c1"
    Assert-Eq (Get-SlotName $root "BlfSlot_r2_c1") "Park 1 (701)" "Swap places Park 1 at r2_c1"

    # 5. Parking -> People
    Drag-Slot $root "BlfSlot_r0_c1" "BlfSlot_r0_c0"
    Assert-Eq (Get-SlotName $root "BlfSlot_r0_c0") "Front Desk (101)" "Parking->People moves to r0_c0"
    Assert-Eq (Get-SlotName $root "BlfSlot_r0_c1") "Empty" "Parking->People clears r0_c1"

    # 6. Cancel changes restores original layout
    $cancelBtn = Get-ElementByAutomationId $root "SidecarCancelBtn"
    Invoke-Button $cancelBtn
    Assert-Eq (Get-SlotName $root "BlfSlot_r0_c1") "Park 1 (701)" "Cancel restores Park 1 at r0_c1"
    Assert-Eq (Get-SlotName $root "BlfSlot_r2_c1") "Empty" "Cancel restores r2_c1 Empty"

    # 7. Save & Restart persistence
    Invoke-Button (Get-ElementByAutomationId $root "SidecarLockBtn")
    Drag-Slot $root "BlfSlot_r0_c0" "BlfSlot_r3_c1"
    Assert-Eq (Get-SlotName $root "BlfSlot_r3_c1") "Front Desk (101)" "Moved to r3_c1 before Save"
    Invoke-Button (Get-ElementByAutomationId $root "SidecarSaveBtn")
    Assert-Eq (Get-SlotName $root "BlfSlot_r3_c1") "Front Desk (101)" "Persists at r3_c1 after Save"

    $proc.CloseMainWindow() | Out-Null
    if (-not $proc.WaitForExit(5000)) { $proc.Kill() }
    $proc = $null
    Start-Sleep -Milliseconds 300

    $app2 = Launch-App $ExePath
    $proc = $app2.Process
    $root2 = $app2.Root
    Assert-Eq (Get-SlotName $root2 "BlfSlot_r0_c0") "Empty" "Restart preserves empty r0_c0"
    Assert-Eq (Get-SlotName $root2 "BlfSlot_r3_c1") "Front Desk (101)" "Restart preserves Front Desk at r3_c1"

    Write-Host "ALL REAL WINUI DRAG-AND-DROP UIA TESTS PASSED"
}
finally {
    if ($null -ne $proc -and -not $proc.HasExited) {
        try { $proc.CloseMainWindow() | Out-Null } catch {}
        if (-not $proc.WaitForExit(3000)) {
            try { $proc.Kill() } catch {}
        }
    }
    if ($hadBackup -and (Test-Path $backupPath)) {
        Copy-Item -Path $backupPath -Destination $settingsPath -Force
        Remove-Item -Path $backupPath -Force -ErrorAction SilentlyContinue
    } elseif (Test-Path $settingsPath) {
        Remove-Item -Path $settingsPath -Force -ErrorAction SilentlyContinue
    }
}
