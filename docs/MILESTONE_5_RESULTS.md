# CWS Softphone v0.5.0 — Business Features, Company Directory Caching & System Tray (`MILESTONE_5_RESULTS.md`)

## Summary

**CWS Softphone v0.5.0** upgrades tSIP v0.4.0 with business telephony features, shared company directory caching with metadata/SHA-256 change detection, Windows system tray integration, Settings-relocated diagnostics, and CWS branding while preserving full upgrade compatibility with tSIP v0.4.0 user data (`%LOCALAPPDATA%\tSIP\`, Windows Credential Manager targets, and Inno Setup `AppId={{8A4E9C21-3B7F-4D8A-9E12-6F1C4B8D2A10}`).

---

## 1. Deliverables Implemented

1. **Voicemail Access (`*97` Default, Customizable)**:
   - Added `VoicemailBtn` with unread badge (`VoicemailBadge` / `VoicemailCountText`) in `MainWindow.xaml`.
   - Configurable dial string (`voicemail_dial`, default `*97`) per account in Settings and persisted in `settings.json` + `ConfigExportImport.h`; routes through `DialFromDirectory`.
2. **SIP Message Waiting Indication (MWI, RFC 3842)**:
   - `tsip_core/include/tsip_core.h` & `tsip_core/src/tsip_core.cpp`: Added `TSIP_EVENT_MWI_STATE`, `tsip_core_parse_mwi_body`, `tsip_core_set_mwi_config`, per-account `message-summary` `sipevent_subscribe` (with graceful `405`/`489`/`501`/`403`/`404` unsupported handling), and unsolicited `NOTIFY` handling via `sipevent_register_unsolicited_handler("message-summary", ...)`.
   - `tsip_winui/PhoneSoundLogic.h` & `tsip_winui/WindowsNotificationManager.cpp`: Added `MwiNotificationTracker` deduplication and `ShowVoicemailNotification(...)` desktop toast when unread count increases.
3. **Independent Call & Ringtone Volume Controls (0–100%)**:
   - `baresip/modules/wasapi/wasapi_play.cpp` & `tsip_core`: Added `wasapi_set_play_volume` / `tsip_core_set_speaker_volume` / `tsip_core_scale_pcm16` PCM16 output scaling with clipping protection (never alters Windows global master volume or outgoing microphone audio, applies immediately without reconnecting SIP).
   - Compact `CallVolumeSlider` in the main dialer + `Call Speaker Volume` and `Ringtone Volume` sliders in Settings.
4. **Independent Notification Sound Output**:
   - Settings clearly separate **Microphone / Input Device**, **Call Speaker / Output Device**, and **Ringtone & Notification Output Device**, each supporting Windows Default, device hot-plug recovery, and Test Ringtone, with machine-local device IDs excluded from portable exports.
5. **Mixed BLF + Speed Dial Sidecar**:
   - Renamed visible labels from `BLF Sidecar` / `BLF Layout` to `Sidecar` / `Sidecar Layout`.
   - `tsip_winui/BlfSidecarModel.h` & `ConfigExportImport.h` (schema v4): Added `SidecarKeyType::Blf` and `SidecarKeyType::SpeedDial` + optional `description`. Speed Dial keys use a distinct icon, click-to-dial, and are excluded from `BuildUniqueSubscriptionEntries` (zero SIP `SUBSCRIBE` traffic).
6. **Shared Company Phonebook with Caching & Change Detection**:
   - `tsip_winui/CompanyDirectoryModel.h`: Read-only CSV loader (local or UNC SMB path using existing Windows/AD permissions; no SMB credentials stored) with local atomic cache `%LOCALAPPDATA%\tSIP\company_contacts_cache.json`.
   - Immediate startup load from cache (`Stale`), mtime+size comparison (skips SMB read/parse when unchanged), SHA-256 content comparison (`ComputeSha256Hex`), partial/malformed CSV protection (`InvalidSource`, retains previous valid contacts), offline fallback (`Offline`), 5-minute background refresh, network/Windows-resume refresh, manual Refresh button, and `All` / `Personal` / `Company` source filtering + Call History matching (`FindBestContactMatchCombined`).
7. **System Tray Integration & General Settings**:
   - `tsip_winui/WindowsTrayManager.h` & `.cpp`, `App.xaml.cpp`, `MainWindow.xaml.cpp`:
     - Closing main window minimizes to Windows system tray by default (`close_to_tray = true`), keeping SIP registration, BLF, ringing, MWI, and notifications active.
     - Double-click restores window; context menu offers **Open CWS Softphone**, **Voicemail**, **Settings**, and **Exit**.
     - Handles `TaskbarCreated`, `WM_POWERBROADCAST` (Windows resume), and `WM_QUERYENDSESSION`/`WM_ENDSESSION` (Windows sign-out/shutdown).
     - **Settings → General & System Tray**: Close Behavior (`Minimize to system tray` / `Exit application`), `Start minimized to tray`, and `Launch at Windows sign-in` (HKCU Run, disabled by default).
8. **Diagnostics Relocated to Settings**:
   - Removed footer `DiagExpander` from `MainWindow.xaml`; replaced with compact `FooterStatusBar`.
   - Added **Settings → Diagnostics** with Verbose SIP trace toggle (15-minute auto-off timer), live Registration/MWI/RTP/Network summary, **Copy Sanitized Diagnostics**, **Export Diagnostic Bundle** (redacted via `RedactSensitiveLogText`), and **Open Log Folder**.
9. **CWS Softphone Branding & Icons**:
   - Generated multi-resolution `tsip_winui/Assets/cws_logo.ico` and `cws_logo_32.png` / `cws_logo_256.png` via `scripts/generate_cws_icons.ps1`.
   - Added `tsip_winui/resource.h` & `tsip_winui/tsip_winui.rc` (`0.5.0.0`, `ProductName = "CWS Softphone"`), updated window/titlebar/taskbar icons, About section, and preserved tSIP / third-party notices in `THIRD_PARTY_NOTICES.txt`.

---

## 2. Build, CTest, and WinUI UIA Verification

- **`build_m1` Debug x64 CTest**: **7/7 passed** (`39.14 s`)
- **`build_m1` Release x64 CTest**: **7/7 passed** (`39.06 s`)
  - Covers `tsip_core_smoke`, `tsip_core_unit_tests` (including `test_v050_mwi_parser_and_pcm16_volume`), `tsip_winui_audio_tests`, `tsip_winui_blf_tests` (including mixed BLF+Speed Dial & v4 config round-trip), `tsip_winui_sound_tests` (including `test_mwi_notification_tracker_dedup`), `tsip_winui_phonebook_history_tests` (including `test_company_directory_csv_cache_fallback_and_matching` for metadata skip, SHA-256 skip, invalid/partial CSV protection, offline cache, and combined matching), and `tsip_winui_security_tests` (including `test_diagnostics_bundle_redaction` and `test_tray_close_decision_and_shutdown`).
- **`tsip_winui.vcxproj`**: Built `Debug|x64` and `Release|x64` cleanly (`0` errors).
- **WinUI UIA Suites (Release x64)**:
  - `scripts/test_m3a4_responsive_uia.ps1`: **PASSED**
  - `scripts/test_m4ab_workspace_uia.ps1`: **PASSED**
  - `scripts/test_v050_uia.ps1` (on both `build_winui\Release\x64\tsip_winui.exe` and staged `dist\CWS-Softphone-0.5.0-win64-portable\tsip_winui.exe`): **PASSED**
    - Verified `"CWS Softphone"` window title, `VoicemailBtn`, `CallVolumeSlider`, no footer `DiagExpander`, v0.4.0 -> v0.5.0 Sidecar/Contacts/History migration survival, Company CSV load + offline cache recovery, `WM_CLOSE` hide-to-tray keeping process alive, and full exit when `close_to_tray = false`.

---

## 3. Release Packaging (`v0.5.0`, Unsigned)

| Artifact | Path | SHA-256 |
|---|---|---|
| Release Executable | `C:\Dev\tSIP\tsip_winui\build_winui\Release\x64\tsip_winui.exe` | `40CA8DCAB22A3E9E231CCB6DDC7C9F46185DB7D8B9B282234878DC5FF8049631` |
| Portable ZIP | `C:\Dev\tSIP\dist\CWS-Softphone-0.5.0-win64-portable.zip` | `60981B0CD49E772A4C33C1A40765A6B9BA8148F66C22546CBED0EF8BE93E8B80` |
| Windows Installer | `C:\Dev\tSIP\dist\CWS-Softphone-0.5.0-win64-setup.exe` | `D9388906C4A0EA0685A9368114C2FCBD40F98DCAD13F5C928D1FD66465E45A07` |

- **Code Signing**: Binaries and installer are **unsigned** (no Authenticode certificate applied).
- **Prerequisite**: Microsoft Visual C++ 2015–2022 Redistributable (x64).

---

## 4. Remaining Manual / Environment Checks

- **Live FreePBX MWI & Voicemail**: Verify live `message-summary` SUBSCRIBE/NOTIFY, unread badge updates, voicemail toast deduplication, and `*97` dialing against your FreePBX server.
- **Interactive Tray Context Menu & Hidden-Window Call Flow**: Manually verify right-clicking the Windows notification-area icon (`Open`, `Voicemail`, `Settings`, `Exit`), incoming call ringing/toast while hidden to tray, and Windows sign-out cleanup.
- **UNC SMB Share & Clean Windows 11 VM**: Verify live `\\server\share\CWS\phonebook.csv` access and clean-machine installation without Visual Studio.
