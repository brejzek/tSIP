param(
    [string]$ExePath = "c:\Dev\tSIP\tsip_winui\build_winui\Release\x64\tsip_winui.exe"
)

$ErrorActionPreference = "Stop"

Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes

Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class Win32UiaV050 {
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hWnd, uint Msg, IntPtr wParam, IntPtr lParam);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hWnd);
    public const uint WM_CLOSE = 0x0010;
}
"@

$dataDir = Join-Path $env:LOCALAPPDATA "tSIP"
$backupDir = Join-Path $env:TEMP ("tsip_v050_uia_bak_" + [guid]::NewGuid().ToString("N"))
$tempCsvDir = Join-Path $env:TEMP ("tsip_v050_csv_" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $tempCsvDir -Force | Out-Null
$csvPath = Join-Path $tempCsvDir "company_phonebook.csv"

function Find-ByAutoId([System.Windows.Automation.AutomationElement]$Root, [string]$Id) {
    $cond = New-Object System.Windows.Automation.PropertyCondition(
        [System.Windows.Automation.AutomationElement]::AutomationIdProperty, $Id)
    return $Root.FindFirst([System.Windows.Automation.TreeScope]::Descendants, $cond)
}

function Find-MainWindow([int]$ProcessId, [int]$TimeoutSec = 15) {
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $deadline) {
        $cond = New-Object System.Windows.Automation.PropertyCondition(
            [System.Windows.Automation.AutomationElement]::ProcessIdProperty, $ProcessId)
        $win = [System.Windows.Automation.AutomationElement]::RootElement.FindFirst(
            [System.Windows.Automation.TreeScope]::Children, $cond)
        if ($win) { return $win }
        Start-Sleep -Milliseconds 250
    }
    throw "Timed out waiting for CWS Softphone main window (pid=$ProcessId)"
}

function Invoke-Btn([System.Windows.Automation.AutomationElement]$El) {
    $p = $El.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern)
    $p.Invoke()
}

if (Test-Path $dataDir) {
    Copy-Item -Path $dataDir -Destination $backupDir -Recurse -Force
}

$procs = @()
try {
    # 1. Seed v0.4.0 fixture + Company CSV path
    if (Test-Path $dataDir) { Remove-Item -Path $dataDir -Recurse -Force }
    New-Item -ItemType Directory -Path $dataDir -Force | Out-Null

    @"
Display Name,Company,Department,Email,Extension,Work
"Company Alice",CWS,Engineering,alice@cws.local,301,630-555-0301
"Company Bob",CWS,Support,bob@cws.local,302,630-555-0302
"@ | Set-Content -Path $csvPath -Encoding UTF8

    $v040Settings = @{
        server = "pbx.cws.example"
        port = 5060
        transport = "udp"
        user = "104"
        display_name = "Test User"
        ringtone_volume = 75
        company_contacts_csv_path = $csvPath
        blf_sidecar = @{
            schema_version = 3
            row_count = 5
            density = "standard"
            locked = $true
            next_id_seq = 3
            keys = @(
                @{ id = "key_1"; ext = "105"; name = "Chris"; row = 0; col = 0; click_action = 0 },
                @{ id = "key_2"; ext = "701"; name = "Park 1"; row = 0; col = 1; click_action = 0 }
            )
        }
    } | ConvertTo-Json -Depth 6
    Set-Content -Path (Join-Path $dataDir "settings.json") -Value $v040Settings -Encoding UTF8

    $v040Phonebook = @{
        schema_version = 1
        next_id = 2
        contacts = @(
            @{
                id = "c-1"
                display_name = "Personal Dave"
                company = ""
                department = ""
                email = ""
                numbers = @(@{ label = "Mobile"; number = "6305550199"; is_internal = $false })
            }
        )
    } | ConvertTo-Json -Depth 6
    Set-Content -Path (Join-Path $dataDir "phonebook.json") -Value $v040Phonebook -Encoding UTF8

    $v040History = @{
        schema_version = 1
        next_id = 2
        records = @(
            @{
                id = "h-1"
                account = "104@pbx.cws.example"
                direction = 1
                disposition = 2
                peer_number = "6306951227"
                peer_display = "Main-NORTHBROOK IL"
                started_utc_ms = 1795000000000
                connected_utc_ms = 0
                ended_utc_ms = 1795000010000
                duration_sec = 0
                sip_code = 487
                reason = "End of call (CANCEL received)"
            }
        )
    } | ConvertTo-Json -Depth 6
    Set-Content -Path (Join-Path $dataDir "call_history.json") -Value $v040History -Encoding UTF8

    # 2. Launch v0.5.0 with v0.4.0 data + close_to_tray default (true)
    $p1 = Start-Process -FilePath $ExePath -PassThru
    $procs += $p1
    $win = Find-MainWindow $p1.Id
    Start-Sleep -Milliseconds 1200

    $title = $win.Current.Name
    if ($title -ne "CWS Softphone") {
        throw "Expected window title 'CWS Softphone', got '$title'"
    }
    Write-Output "PASS: Window title is '$title'"

    $vmBtn = Find-ByAutoId $win "VoicemailBtn"
    if (-not $vmBtn) { throw "VoicemailBtn missing" }
    $volSlider = Find-ByAutoId $win "CallVolumeSlider"
    if (-not $volSlider) { throw "CallVolumeSlider missing" }
    $diagExp = Find-ByAutoId $win "DiagExpander"
    if ($diagExp) { throw "Footer DiagExpander should have been removed" }
    Write-Output "PASS: VoicemailBtn and CallVolumeSlider present, footer DiagExpander removed"

    # Verify v0.4.0 Sidecar keys survived
    $slot0 = Find-ByAutoId $win "BlfSlot_r0_c0"
    if (-not $slot0 -or $slot0.Current.Name -notmatch "Chris") {
        throw "v0.4.0 Sidecar key did not survive migration"
    }
    Write-Output "PASS: v0.4.0 Sidecar keys survived ('$( $slot0.Current.Name )')"

    # Open Contacts and verify Personal + Company separation & Refresh
    $contactsBtn = Find-ByAutoId $win "ContactsBtn"
    Invoke-Btn $contactsBtn
    Start-Sleep -Milliseconds 900
    $srcBox = Find-ByAutoId $win "ContactsSourceFilterBox"
    $refBtn = Find-ByAutoId $win "RefreshCompanyContactsBtn"
    if (-not $srcBox -or -not $refBtn) { throw "ContactsSourceFilterBox or RefreshCompanyContactsBtn missing" }
    Invoke-Btn $refBtn
    Start-Sleep -Milliseconds 800

    $nameCond = New-Object System.Windows.Automation.PropertyCondition(
        [System.Windows.Automation.AutomationElement]::NameProperty, "Company Alice")
    $coAlice = $win.FindFirst([System.Windows.Automation.TreeScope]::Descendants, $nameCond)
    if (-not $coAlice) { throw "Company Alice from shared CSV not rendered in Contacts" }

    $pCond = New-Object System.Windows.Automation.PropertyCondition(
        [System.Windows.Automation.AutomationElement]::NameProperty, "Personal Dave")
    $pDave = $win.FindFirst([System.Windows.Automation.TreeScope]::Descendants, $pCond)
    if (-not $pDave) { throw "v0.4.0 Personal Dave did not survive in Contacts" }
    Write-Output "PASS: Personal and Company contacts both loaded and visible"

    # 3. Verify System Tray hide-on-close keeps process alive
    $hwnd = [IntPtr]$win.Current.NativeWindowHandle
    [Win32UiaV050]::PostMessage($hwnd, [Win32UiaV050]::WM_CLOSE, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
    Start-Sleep -Milliseconds 1200
    $p1.Refresh()
    if ($p1.HasExited) {
        throw "Process exited on WM_CLOSE when close_to_tray is enabled!"
    }
    if ([Win32UiaV050]::IsWindowVisible($hwnd)) {
        throw "Window remained visible after WM_CLOSE with close_to_tray=true"
    }
    Write-Output "PASS: WM_CLOSE hid window to system tray while keeping process alive"
    Stop-Process -Id $p1.Id -Force
    Start-Sleep -Milliseconds 500

    # 4. Verify offline cache recovery & close_to_tray=false full exit
    Remove-Item -Path $csvPath -Force
    $settingsObj = Get-Content (Join-Path $dataDir "settings.json") -Raw | ConvertFrom-Json
    $settingsObj | Add-Member -NotePropertyName "close_to_tray" -NotePropertyValue $false -Force
    $settingsObj | ConvertTo-Json -Depth 8 | Set-Content -Path (Join-Path $dataDir "settings.json") -Encoding UTF8

    $p2 = Start-Process -FilePath $ExePath -PassThru
    $procs += $p2
    $win2 = Find-MainWindow $p2.Id
    Start-Sleep -Milliseconds 1000
    $searchBox2 = Find-ByAutoId $win2 "ContactsSearchBox"
    if (-not $searchBox2) {
        $contactsBtn2 = Find-ByAutoId $win2 "ContactsBtn"
        Invoke-Btn $contactsBtn2
        Start-Sleep -Milliseconds 800
    }
    $coAliceCached = $win2.FindFirst([System.Windows.Automation.TreeScope]::Descendants, $nameCond)
    if (-not $coAliceCached) {
        throw "Offline cache recovery failed: Company Alice missing after CSV removal"
    }
    Write-Output "PASS: Offline company directory cache recovery verified"

    $hwnd2 = [IntPtr]$win2.Current.NativeWindowHandle
    [Win32UiaV050]::PostMessage($hwnd2, [Win32UiaV050]::WM_CLOSE, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
    if (-not $p2.WaitForExit(5000)) {
        throw "Process did not exit cleanly on WM_CLOSE when close_to_tray=false"
    }
    Write-Output "PASS: Full exit on WM_CLOSE (close_to_tray=false) terminated cleanly"
    Write-Output "ALL CWS SOFTPHONE v0.5.0 UIA TESTS PASSED"
} finally {
    foreach ($pr in $procs) {
        if ($pr -and -not $pr.HasExited) {
            Stop-Process -Id $pr.Id -Force -ErrorAction SilentlyContinue
        }
    }
    Start-Sleep -Milliseconds 300
    if (Test-Path $dataDir) { Remove-Item -Path $dataDir -Recurse -Force -ErrorAction SilentlyContinue }
    if (Test-Path $backupDir) {
        Copy-Item -Path $backupDir -Destination $dataDir -Recurse -Force
        Remove-Item -Path $backupDir -Recurse -Force -ErrorAction SilentlyContinue
    }
    if (Test-Path $tempCsvDir) { Remove-Item -Path $tempCsvDir -Recurse -Force -ErrorAction SilentlyContinue }
}
