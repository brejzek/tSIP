# CWS Softphone v0.5.1 — Voicemail, DTMF & Dialer Reliability (`MILESTONE_5_1_RESULTS.md`)

## Summary

**CWS Softphone v0.5.1** resolves physical keyboard DTMF input during established calls (including FreePBX `*97` voicemail PIN entry), dial-field lifecycle cleanup after call termination, RFC 3842 new-vs-old voicemail count badge accuracy, initial MWI snapshot notification suppression, audible voicemail chimes on the notification audio device, and voicemail toast click routing.

---

## 1. Fixes & Improvements Implemented

### Phase 1 — Physical Keyboard DTMF (`tsip_winui/DialerDtmfLogic.h`, `MainWindow.xaml`, `MainWindow.xaml.cpp`)
- Added `PreviewKeyDown="OnRootPreviewKeyDown"` on `RootGrid` in `MainWindow.xaml` so physical keyboard DTMF works during an established call without clicking the dial field first, and never intercepts keys when CWS Softphone is unfocused.
- `MapVirtualKeyToDtmf(...)` supports top-row `0–9`, NumPad `0–9`, NumPad `*`, `Shift+8` (`*`), and `Shift+3` (`#`), while ignoring `Ctrl`/`Alt` shortcuts.
- `ShouldCaptureKeyboardDtmf(...)` restricts capture to established calls (`TSIP_CALL_ESTABLISHED`), ignores key auto-repeats (`WasKeyDown`), and suppresses capture when modal dialogs are open or when a non-dial text control (`Contacts`, `History`, `Settings`, `Sidecar Filter`, etc.) has focus.
- Routes both physical keyboard and on-screen keypad input during established calls through `SendInCallDtmf(char digit)` (`m_controller.SendDtmf`), without appending digits to `DialBox` and without displaying, logging, or persisting any DTMF or voicemail PIN digits.

### Phase 2 — Dial Field Lifecycle (`tsip_winui/DialerDtmfLogic.h`, `MainWindow.xaml.cpp`)
- Tracked per-call dialed targets in `m_call_dialed_targets[call_uid]` across manual dial, directory/voicemail dial, and Sidecar dial.
- On `TSIP_CALL_CLOSED` (local hangup, remote hangup, failed call, or voicemail call), `ShouldClearDialFieldOnCallClosed(...)` clears `DialBox` and `m_last_dial_target` when no other active call remains and `DialBox` still holds the ended call's destination, while preserving any separately entered new-call text.

### Phase 3 & 4 — Voicemail Message Counts & Notifications (`tsip_core.cpp`, `PhoneSoundLogic.h`, `PhoneSoundManager.cpp`, `WindowsNotificationManager.cpp`)
- `tsip_core_parse_mwi_body`: Strictly parses `Voice-Message: new/old` (e.g. `2/7` -> `voice_new = 2`, `voice_old = 7`) and formats clear status text (`"2 new, 7 saved"` / `"No new messages (7 saved)"`).
- `MwiNotificationTracker::BadgeCount`: Displays only `voice_new` when `mwi_supported && voice_new > 0`; hides badge at `0` or when MWI state is unknown.
- `MwiNotificationTracker::ShouldNotify`: Treats the initial MWI snapshot at startup/connect separately (updates badge without firing a startup toast/chime), then notifies only when `voice_new` increases, suppressing unchanged counts and old-only changes.
- `PhoneSoundManager::PlayVoicemailAlert`: Plays a 220 ms two-tone chime on the configured **Ringtone & Notification Output Device** when a new voicemail arrives (including while minimized to tray).
- `WindowsNotificationManager`: Voicemail toast sets `action=voicemail` and includes mailbox/account and new message count; clicking restores CWS Softphone from tray and focuses `VoicemailBtn`.
- `tsip_core.cpp`: Forces MWI resubscription on `UA_EVENT_REGISTER_OK` after registration recovery (`had_reg_failure`).

### Phase 5 — Voicemail UX
- `VoicemailBtn` remains accessible next to the dialer (`*97` default, customizable per account), displays live unread count badge and `new / old` tooltip, and Settings displays live `MWI Status: ...`.

---

## 2. Build, CTest, and WinUI UIA Verification

- **`build_m1` Debug x64 CTest**: **7/7 passed** (`39.10 s`)
- **`build_m1` Release x64 CTest**: **7/7 passed** (`38.91 s`)
  - Includes `test_v050_mwi_parser_and_pcm16_volume` (`Voice-Message: 2/7` -> `2` new / `7` old, `0/2` -> `0` new, malformed MWI), `test_mwi_notification_tracker_dedup` (initial snapshot suppressed, `BadgeCount` checks, deduplication), and `test_keyboard_dtmf_and_dial_field_lifecycle` (top-row/NumPad/modifier/gating/dial-clear).
- **`tsip_winui.vcxproj`**: Built `Debug|x64` and `Release|x64` cleanly (`0` errors).
- **WinUI UIA Suites (Release x64)**:
  - `scripts/test_m3a4_responsive_uia.ps1`: **PASSED**
  - `scripts/test_m4ab_workspace_uia.ps1`: **PASSED**
  - `scripts/test_v050_uia.ps1` (on staged `dist\CWS-Softphone-0.5.1-win64-portable\tsip_winui.exe`): **PASSED**

---

## 3. Release Packaging (`v0.5.1`, Unsigned) & SHA-256 Checksums

| Artifact | Path | SHA-256 |
|---|---|---|
| Release Executable | `C:\Dev\tSIP\tsip_winui\build_winui\Release\x64\tsip_winui.exe` | `63950561AE71DF708D04B3A6F8C3FDDBC34B6DD7C6EDDD8C60A8A9CAA600986A` |
| Portable ZIP | `C:\Dev\tSIP\dist\CWS-Softphone-0.5.1-win64-portable.zip` | `B9145752C4A2A9674F5ADFAA8ACF289A1307A59835E17D98318AF2A7C3F9D845` |
| Windows Installer | `C:\Dev\tSIP\dist\CWS-Softphone-0.5.1-win64-setup.exe` | `D70DBE483076876DFE25EF517FBCE2CD2CECB865B91E5298736DF3D734BA84DE` |

- **Code Signing**: Binaries and installer are **unsigned**.
- **Prerequisite**: Microsoft Visual C++ 2015–2022 Redistributable (x64).

---

## 4. Remaining Manual / Live PBX Checks

- Live FreePBX `*97` voicemail call with physical keyboard & NumPad PIN entry (`0–9`, `*`, `#`).
- Live FreePBX MWI `SUBSCRIBE`/`NOTIFY` (`Voice-Message: new/old`), initial snapshot badge vs new voicemail toast/chime while minimized to system tray, and MWI resubscription after network disconnect/reconnect.
