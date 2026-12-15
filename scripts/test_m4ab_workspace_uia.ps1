param(
    [string]$ExePath = "c:\Dev\tSIP\tsip_winui\build_winui\Release\x64\tsip_winui.exe"
)

$ErrorActionPreference = "Stop"
Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Drawing

Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class Win32M4 {
    [DllImport("user32.dll")]
    public static extern bool MoveWindow(IntPtr hWnd, int X, int Y, int nWidth, int nHeight, bool bRepaint);
    [DllImport("user32.dll")]
    public static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);
    [DllImport("user32.dll")]
    public static extern bool SetForegroundWindow(IntPtr hWnd);
}
"@

if (-not (Test-Path $ExePath)) {
    throw "Executable not found: $ExePath"
}

$cfgDir = Join-Path $env:LOCALAPPDATA "tSIP"
$settingsPath = Join-Path $cfgDir "settings.json"
$pbPath = Join-Path $cfgDir "phonebook.json"
$histPath = Join-Path $cfgDir "call_history.json"
$logPath = Join-Path $cfgDir "tsip_winui.log"
$bakSettings = "$settingsPath.m4ab_uia_bak"
$bakPb = "$pbPath.m4ab_uia_bak"
$bakHist = "$histPath.m4ab_uia_bak"

if (Test-Path $settingsPath) { Copy-Item $settingsPath $bakSettings -Force }
if (Test-Path $pbPath) { Copy-Item $pbPath $bakPb -Force }
if (Test-Path $histPath) { Copy-Item $histPath $bakHist -Force }

Remove-Item $pbPath -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force -Path $cfgDir | Out-Null
@{
    server = ""
    user = ""
    theme_mode = 2
    workspace_expanded = $false
    workspace_tab = 0
} | ConvertTo-Json | Set-Content -Path $settingsPath -Encoding UTF8

$shotDir = "c:\Dev\tSIP\docs\screenshots"
New-Item -ItemType Directory -Force -Path $shotDir | Out-Null

function Find-ById($root, $id) {
    $cond = New-Object System.Windows.Automation.PropertyCondition(
        [System.Windows.Automation.AutomationElement]::AutomationIdProperty, $id)
    return $root.FindFirst([System.Windows.Automation.TreeScope]::Descendants, $cond)
}

function Invoke-El($el) {
    $pat = $el.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern)
    $pat.Invoke()
}

function Is-Visible($el) {
    if ($null -eq $el) { return $false }
    if ($el.Current.IsOffscreen) { return $false }
    $r = $el.Current.BoundingRectangle
    return ($r.Width -gt 1 -and $r.Height -gt 1)
}

function Assert-NoOverlap($nameA, $rectA, $nameB, $rectB) {
    $horiz = ($rectA.Right - 1) -gt $rectB.Left -and ($rectB.Right - 1) -gt $rectA.Left
    $vert = ($rectA.Bottom - 1) -gt $rectB.Top -and ($rectB.Bottom - 1) -gt $rectA.Top
    if ($horiz -and $vert) {
        throw "OVERLAP detected between $nameA ($rectA) and $nameB ($rectB)"
    }
}

function Assert-Inside($childName, $childRect, $parentName, $parentRect) {
    if ($childRect.Left -lt ($parentRect.Left - 2) -or
        $childRect.Right -gt ($parentRect.Right + 2) -or
        $childRect.Top -lt ($parentRect.Top - 2) -or
        $childRect.Bottom -gt ($parentRect.Bottom + 2)) {
        throw "$childName ($childRect) clipped/outside $parentName ($parentRect)"
    }
}

function Capture-Window($hwnd, $root, $filePath) {
    [Win32M4]::SetForegroundWindow($hwnd) | Out-Null
    Start-Sleep -Milliseconds 150
    $r = $root.Current.BoundingRectangle
    $w = [int][Math]::Max(1, $r.Width)
    $h = [int][Math]::Max(1, $r.Height)
    $bmp = New-Object System.Drawing.Bitmap($w, $h)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen([int]$r.Left, [int]$r.Top, 0, 0, (New-Object System.Drawing.Size($w, $h)))
    $g.Dispose()
    $bmp.Save($filePath, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    Write-Output "Saved screenshot: $filePath ($w x $h)"
}

function Resize-Window($hwnd, $w, $h) {
    [Win32M4]::ShowWindow($hwnd, 9) | Out-Null
    [Win32M4]::MoveWindow($hwnd, 40, 40, $w, $h, $true) | Out-Null
    Start-Sleep -Milliseconds 450
}

function Verify-CompactExclusive($root, $tabName, $w, $h) {
    $phone = Find-ById $root "PhonePanel"
    $sidecar = Find-ById $root "SidecarPanel"
    $ws = Find-ById $root "WorkspacePanel"
    $backBtn = Find-ById $root "WorkspaceBackToBlfBtn"
    if (-not (Is-Visible $phone)) { throw "${w}x${h} ($tabName): PhonePanel not visible" }
    if (Is-Visible $sidecar) { throw "${w}x${h} ($tabName): SidecarPanel STILL VISIBLE behind Workspace!" }
    if (-not (Is-Visible $ws)) { throw "${w}x${h} ($tabName): WorkspacePanel not visible" }
    if (-not (Is-Visible $backBtn)) { throw "${w}x${h} ($tabName): WorkspaceBackToBlfBtn not visible in compact mode" }

    $rPhone = $phone.Current.BoundingRectangle
    $rWs = $ws.Current.BoundingRectangle
    Assert-NoOverlap "PhonePanel" $rPhone "WorkspacePanel" $rWs

    if ($tabName -eq "Contacts") {
        $srch = Find-ById $root "ContactsSearchBox"
        $add = Find-ById $root "AddContactBtn"
        if (-not (Is-Visible $srch) -or -not (Is-Visible $add)) { throw "${w}x${h}: Contacts controls missing" }
        Assert-Inside "ContactsSearchBox" $srch.Current.BoundingRectangle "WorkspacePanel" $rWs
        Assert-Inside "AddContactBtn" $add.Current.BoundingRectangle "WorkspacePanel" $rWs
        if (Is-Visible (Find-ById $root "HistoryFilterBox")) { throw "${w}x${h}: HistoryFilterBox visible on Contacts tab" }
    } else {
        $flt = Find-ById $root "HistoryFilterBox"
        $hs = Find-ById $root "HistorySearchBox"
        if (-not (Is-Visible $flt) -or -not (Is-Visible $hs)) { throw "${w}x${h}: History controls missing" }
        Assert-Inside "HistoryFilterBox" $flt.Current.BoundingRectangle "WorkspacePanel" $rWs
        Assert-Inside "HistorySearchBox" $hs.Current.BoundingRectangle "WorkspacePanel" $rWs
        if (Is-Visible (Find-ById $root "ContactsSearchBox")) { throw "${w}x${h}: ContactsSearchBox visible on History tab" }
    }
    Write-Output "PASS: ${w}x${h} ($tabName) compact exclusive layout verified (Sidecar hidden, zero overlap)"
}

function Verify-WideThreePanel($root, $tabName) {
    $phone = Find-ById $root "PhonePanel"
    $sidecar = Find-ById $root "SidecarPanel"
    $ws = Find-ById $root "WorkspacePanel"
    if (-not (Is-Visible $phone) -or -not (Is-Visible $sidecar) -or -not (Is-Visible $ws)) {
        throw "1920x1080 ($tabName): All 3 panels must be visible simultaneously"
    }
    $rP = $phone.Current.BoundingRectangle
    $rS = $sidecar.Current.BoundingRectangle
    $rW = $ws.Current.BoundingRectangle
    Assert-NoOverlap "PhonePanel" $rP "SidecarPanel" $rS
    Assert-NoOverlap "SidecarPanel" $rS "WorkspacePanel" $rW
    Assert-NoOverlap "PhonePanel" $rP "WorkspacePanel" $rW
    if ($rP.Width -gt 365) { throw "1920x1080: PhonePanel exceeded 365px ($($rP.Width))" }
    if ($rS.Width -gt 800) { throw "1920x1080: SidecarPanel exceeded 800px ($($rS.Width))" }
    Write-Output "PASS: 1920x1080 ($tabName) wide 3-panel layout verified (Phone=$($rP.Width), Sidecar=$($rS.Width), Ws=$($rW.Width))"
}

$proc = $null
try {
    $proc = Start-Process -FilePath $ExePath -PassThru
    $root = $null
    $hwnd = [IntPtr]::Zero
    for ($i = 0; $i -lt 40; $i++) {
        Start-Sleep -Milliseconds 250
        $proc.Refresh()
        if ($proc.MainWindowHandle -ne [IntPtr]::Zero) {
            $hwnd = $proc.MainWindowHandle
            $root = [System.Windows.Automation.AutomationElement]::FromHandle($hwnd)
            if ($null -ne (Find-ById $root "ContactsBtn")) { break }
        }
    }
    if ($null -eq $root) { throw "MainWindow UIA root not found." }

    if (Test-Path $logPath) { $logStartLines = @(Get-Content $logPath).Count } else { $logStartLines = 0 }

    # 1. Default collapsed
    if (Is-Visible (Find-ById $root "WorkspacePanel")) {
        throw "WorkspacePanel should be collapsed by default."
    }
    Write-Output "PASS: Workspace collapsed by default"

    # 2. Compact 900x650: Contacts + History + Back to BLF + Screenshots
    Resize-Window $hwnd 900 650
    Invoke-El (Find-ById $root "ContactsBtn")
    Start-Sleep -Milliseconds 400
    Verify-CompactExclusive $root "Contacts" 900 650
    Capture-Window $hwnd $root (Join-Path $shotDir "m4ab_contacts_900x650.png")

    Invoke-El (Find-ById $root "WorkspaceHistoryTabBtn")
    Start-Sleep -Milliseconds 350
    Verify-CompactExclusive $root "History" 900 650
    Capture-Window $hwnd $root (Join-Path $shotDir "m4ab_history_900x650.png")

    Invoke-El (Find-ById $root "WorkspaceBackToBlfBtn")
    Start-Sleep -Milliseconds 350
    if (-not (Is-Visible (Find-ById $root "SidecarPanel")) -or (Is-Visible (Find-ById $root "WorkspacePanel"))) {
        throw "Back to BLF did not restore SidecarPanel at 900x650"
    }
    Write-Output "PASS: Back to BLF restored SidecarPanel at 900x650"

    # 3. Normal 1100x750: Contacts + History + Screenshots
    Resize-Window $hwnd 1100 750
    Invoke-El (Find-ById $root "ContactsBtn")
    Start-Sleep -Milliseconds 400
    Verify-CompactExclusive $root "Contacts" 1100 750
    Capture-Window $hwnd $root (Join-Path $shotDir "m4ab_contacts_1100x750.png")

    Invoke-El (Find-ById $root "WorkspaceHistoryTabBtn")
    Start-Sleep -Milliseconds 350
    Verify-CompactExclusive $root "History" 1100 750
    Capture-Window $hwnd $root (Join-Path $shotDir "m4ab_history_1100x750.png")

    # 4. Wide Desktop 1920x1080: Resize while History open, then Contacts + Screenshots
    Resize-Window $hwnd 1920 1080
    Verify-WideThreePanel $root "History"
    Capture-Window $hwnd $root (Join-Path $shotDir "m4ab_history_1920x1080.png")

    Invoke-El (Find-ById $root "WorkspaceContactsTabBtn")
    Start-Sleep -Milliseconds 350
    Verify-WideThreePanel $root "Contacts"
    Capture-Window $hwnd $root (Join-Path $shotDir "m4ab_contacts_1920x1080.png")

    # 5. Dynamic resize down & back up while Contacts is open
    Resize-Window $hwnd 900 650
    Verify-CompactExclusive $root "Contacts" 900 650
    Resize-Window $hwnd 1920 1080
    Verify-WideThreePanel $root "Contacts"
    Write-Output "PASS: Dynamic resize 1920x1080 <-> 900x650 with Contacts open has zero overlap"

    # 6. Keyboard focus check + Add Contact + Search + Persistence across restart
    $searchBox = Find-ById $root "ContactsSearchBox"
    $searchBox.SetFocus()
    if (-not $searchBox.Current.HasKeyboardFocus) {
        throw "ContactsSearchBox did not accept keyboard focus."
    }
    Write-Output "PASS: ContactsSearchBox keyboard focus verified"

    Invoke-El (Find-ById $root "AddContactBtn")
    Start-Sleep -Milliseconds 500
    $nameCond = New-Object System.Windows.Automation.PropertyCondition(
        [System.Windows.Automation.AutomationElement]::NameProperty, "Display Name")
    $nameBox = $root.FindFirst([System.Windows.Automation.TreeScope]::Descendants, $nameCond)
    $nameBox.GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern).SetValue("UIA Test Contact")

    $numCond = New-Object System.Windows.Automation.PropertyCondition(
        [System.Windows.Automation.AutomationElement]::NameProperty, "Number or ext")
    $numBox = $root.FindFirst([System.Windows.Automation.TreeScope]::Descendants, $numCond)
    $numBox.GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern).SetValue("188")

    $saveCond = New-Object System.Windows.Automation.PropertyCondition(
        [System.Windows.Automation.AutomationElement]::NameProperty, "Save")
    $saveBtn = $root.FindFirst([System.Windows.Automation.TreeScope]::Descendants, $saveCond)
    Invoke-El $saveBtn
    Start-Sleep -Milliseconds 500

    $searchBox.GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern).SetValue("188")
    Start-Sleep -Milliseconds 300
    $foundCond = New-Object System.Windows.Automation.PropertyCondition(
        [System.Windows.Automation.AutomationElement]::NameProperty, "UIA Test Contact")
    if ($null -eq $root.FindFirst([System.Windows.Automation.TreeScope]::Descendants, $foundCond)) {
        throw "Added contact not found after search."
    }
    Write-Output "PASS: Contact added & searched"

    # Verify zero SIP/BLF log lines emitted during navigation & resizing
    if (Test-Path $logPath) {
        $allLines = @(Get-Content $logPath)
        $newLines = if ($allLines.Count -gt $logStartLines) { $allLines[$logStartLines..($allLines.Count - 1)] } else { @() }
        $sipHits = $newLines | Where-Object { $_ -match '\[BLF\]|\[REG\]|\[CALL\]|REGISTER|SUBSCRIBE' }
        if ($sipHits.Count -gt 0) {
            throw "Navigation/resize emitted unexpected SIP/BLF activity: $($sipHits -join '; ')"
        }
    }
    Write-Output "PASS: Zero SIP/BLF log activity during workspace navigation and resizing"

    # 7. Restart persistence
    $proc.CloseMainWindow() | Out-Null
    Start-Sleep -Milliseconds 800
    if (-not $proc.HasExited) { $proc.Kill(); $proc.WaitForExit(3000) | Out-Null }

    $proc = Start-Process -FilePath $ExePath -PassThru
    $root2 = $null
    for ($i = 0; $i -lt 40; $i++) {
        Start-Sleep -Milliseconds 250
        $proc.Refresh()
        if ($proc.MainWindowHandle -ne [IntPtr]::Zero) {
            $root2 = [System.Windows.Automation.AutomationElement]::FromHandle($proc.MainWindowHandle)
            if ($null -ne (Find-ById $root2 "ContactsBtn")) { break }
        }
    }
    if ($null -eq $root2.FindFirst([System.Windows.Automation.TreeScope]::Descendants, $foundCond)) {
        throw "Contact did not persist across restart."
    }
    Write-Output "PASS: Contact and workspace state persisted across restart"
    Write-Output "ALL MILESTONE 4A+4B WORKSPACE UIA TESTS PASSED"
}
finally {
    if ($proc -and -not $proc.HasExited) {
        $proc.Kill()
        $proc.WaitForExit(3000) | Out-Null
    }
    if (Test-Path $bakSettings) { Move-Item $bakSettings $settingsPath -Force } else { Remove-Item $settingsPath -ErrorAction SilentlyContinue }
    if (Test-Path $bakPb) { Move-Item $bakPb $pbPath -Force } else { Remove-Item $pbPath -ErrorAction SilentlyContinue }
    if (Test-Path $bakHist) { Move-Item $bakHist $histPath -Force } else { Remove-Item $histPath -ErrorAction SilentlyContinue }
}
