param(
    [string]$ExePath = "c:\Dev\tSIP\tsip_winui\build_winui\Release\x64\tsip_winui.exe",
    [string]$Prefix = "m3a4_before",
    [string]$OutDir = "c:\Dev\tSIP\docs\screenshots"
)

$ErrorActionPreference = "Stop"

Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
Add-Type -AssemblyName System.Drawing

Add-Type @"
using System;
using System.Runtime.InteropServices;

public static class Win32Capture {
    [StructLayout(LayoutKind.Sequential)]
    public struct RECT {
        public int Left;
        public int Top;
        public int Right;
        public int Bottom;
    }

    [DllImport("user32.dll")]
    public static extern bool SetWindowPos(IntPtr hWnd, IntPtr hWndInsertAfter, int X, int Y, int cx, int cy, uint uFlags);

    [DllImport("user32.dll")]
    public static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);

    [DllImport("user32.dll")]
    public static extern bool GetWindowRect(IntPtr hWnd, out RECT lpRect);

    [DllImport("user32.dll")]
    public static extern bool SetForegroundWindow(IntPtr hWnd);

    [DllImport("user32.dll")]
    public static extern bool SetProcessDpiAwarenessContext(IntPtr value);
}
"@

if (-not (Test-Path $OutDir)) {
    New-Item -ItemType Directory -Path $OutDir -Force | Out-Null
}

$settingsDir = Join-Path $env:LOCALAPPDATA "tSIP"
$settingsPath = Join-Path $settingsDir "settings.json"
$backupPath = Join-Path $env:TEMP ("tsip_settings_shot_bak_" + [guid]::NewGuid().ToString("N") + ".json")
$hadBackup = $false
$proc = $null

function Capture-Window([IntPtr]$hwnd, [string]$filePath) {
    $rect = New-Object Win32Capture+RECT
    [Win32Capture]::GetWindowRect($hwnd, [ref]$rect) | Out-Null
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

try {
    try { [Win32Capture]::SetProcessDpiAwarenessContext([IntPtr](-4)) | Out-Null } catch {}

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
    [System.IO.File]::WriteAllText($settingsPath, $seed, [System.Text.Encoding]::UTF8)

    $proc = Start-Process -FilePath $ExePath -PassThru
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt 15000) {
        if ($proc.HasExited) { throw "tsip_winui exited prematurely" }
        if ($proc.MainWindowHandle -ne [IntPtr]::Zero) {
            try {
                $cand = [System.Windows.Automation.AutomationElement]::FromHandle($proc.MainWindowHandle)
                $cond = New-Object System.Windows.Automation.PropertyCondition(
                    [System.Windows.Automation.AutomationElement]::AutomationIdProperty, "SidecarLockBtn")
                if ($null -ne $cand.FindFirst([System.Windows.Automation.TreeScope]::Descendants, $cond)) {
                    break
                }
            } catch {}
        }
        Start-Sleep -Milliseconds 150
    }

    $hwnd = $proc.MainWindowHandle
    [Win32Capture]::SetForegroundWindow($hwnd) | Out-Null
    Start-Sleep -Milliseconds 350

    $sizes = @(
        @{ W = 900;  H = 650;  Max = $false; Tag = "900x650" },
        @{ W = 1100; H = 750;  Max = $false; Tag = "1100x750" },
        @{ W = 1920; H = 1080; Max = $false; Tag = "1920x1080" },
        @{ W = 2560; H = 1440; Max = $true;  Tag = "2560x1440" }
    )

    foreach ($sz in $sizes) {
        if ($sz.Max) {
            [Win32Capture]::ShowWindow($hwnd, 3) | Out-Null # SW_MAXIMIZE
        } else {
            [Win32Capture]::ShowWindow($hwnd, 9) | Out-Null # SW_RESTORE
            [Win32Capture]::SetWindowPos($hwnd, [IntPtr]::Zero, 0, 0, $sz.W, $sz.H, 0x0040) | Out-Null
        }
        Start-Sleep -Milliseconds 450
        Capture-Window $hwnd (Join-Path $OutDir "${Prefix}_$($sz.Tag).png")
    }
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
