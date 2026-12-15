# Milestone 3A.2 Results — Phone Sounds and Windows Notifications

## 1. Summary of Changes

All sound synthesis, WASAPI audio notification playback, and Windows desktop notification handling were implemented in `tsip_winui` without modifying `tsip_core/include/tsip_core.h`, `tsip_core/src/tsip_core.cpp`, or redesigning the Dialer/BLF layout.

### Files Added / Modified
- `tsip_winui/PhoneSoundLogic.h` — Pure C++17 (no Windows/WinRT headers):
  - `PhoneToneSynthesizer`: original synthesized incoming telephone ringtone (`440 Hz + 480 Hz` with `20 Hz` warble + `880 Hz` warmth, `2 x 850 ms` bursts on a `5 s` cycle), North American outgoing ringback (`440 Hz + 480 Hz`, `2000 ms ON / 4000 ms OFF` via `RingbackProfile` for future regional customization), ITU-T Q.23 DTMF keypad tone synthesis (`0–9`, `*`, `#`, `90 ms` with `8 ms` raised-cosine attack/release), and perceptual volume scaling (`0` = exact silence).
  - `PhoneSoundControllerLogic`: deterministic call-sound state machine tracking incoming calls (multi-call + retransmission deduplication), `100 Trying` (silent), `180 Ringing` (local ringback), `183 Session Progress` (waits `1500 ms` grace for network early RTP `rx_packets > 0` before local fallback ringback, and immediately stops local ringback if delayed RTP arrives so local and network early media never play simultaneously), and immediate cleanup on `ESTABLISHED` / `CLOSED` / `ResetAllCalls()`.
  - `IncomingNotificationTracker`: pure C++ deduplication and tag-based dismissal tracker for incoming call notifications.
- `tsip_winui/PhoneSoundManager.h`, `tsip_winui/PhoneSoundManager.cpp` — Native Windows WASAPI shared-mode render engine (`IMMDeviceEnumerator` / `IAudioClient` / `IAudioRenderClient`) on a dedicated worker thread:
  - Releases the WASAPI stream immediately when idle so zero audio streams remain open between calls and RTP/WASAPI mic capture are untouched.
  - Supports independent `ringtone_device_id` (falling back to Windows Default `eMultimedia`/`eCommunications` if unplugged) and `call_speaker_device_id` for ringback/keypad tones.
  - Recovers cleanly from `AUDCLNT_E_DEVICE_INVALIDATED` and `NotifyAudioDeviceChanged()`.
- `tsip_winui/WindowsNotificationManager.h`, `tsip_winui/WindowsNotificationManager.cpp` — Windows App SDK `AppNotificationManager` integration:
  - Checks `AppNotificationManager::IsSupported()`, hooks `NotificationInvoked` (bringing `MainWindow` to foreground via `ShowWindow(SW_RESTORE)` + `SetForegroundWindow` without auto-answering or declining), and calls `Register()`.
  - Deduplicates by `call_uid` (`call_<uid>` tag in group `incoming_calls`), only posts when tSIP is minimized or unfocused (`!IsWindowForeground()`), dismisses on answer/decline/close/disconnect, and checks `AppNotificationSetting` (permissions / Focus / DND).
  - Falls back to `FlashWindowEx` + in-app `IncomingCallBanner` when native notifications are unsupported, disabled, or blocked.
- `tsip_winui/MainWindow.xaml.h`, `tsip_winui/MainWindow.xaml.cpp`, `tsip_winui/tsip_winui.vcxproj`:
  - Wired `PhoneSoundControllerLogic`, `PhoneSoundManager`, `WindowsNotificationManager`, a `250 ms` early-media diagnostics polling timer, and `OnDigitClick` local keypad playback (independent of in-call RFC 2833 `SendDtmf`).
  - Added a compact **Sounds & Notifications** section inside the existing Settings `ContentDialog` with `settings.json` persistence (`ringtone_enabled`, `ringtone_volume`, `ringtone_device_id`, `ringtone_device_name`, `keypad_sounds_enabled`, `ringback_enabled`, `desktop_notifications_enabled`, defaults all enabled at `80%` volume) plus **Test Ringtone** and **Test Notification** controls.
- `tsip_core_test/phone_sound_tests.cpp`, `CMakeLists.txt` — Added `tsip_winui_sound_tests` to CTest.

---

## 2. Unpackaged Windows Notification Investigation

- `tsip_winui` deploys unpackaged (`<WindowsPackageType>None</WindowsPackageType>`, `<WindowsAppSDKSelfContained>true</WindowsAppSDKSelfContained>`).
- Windows App SDK `1.6.250205002` includes `Microsoft.Windows.AppNotifications` with unpackaged COM activator registration via `AppNotificationManager::Default().Register()`.
- Clicking a notification brings `MainWindow` to the foreground only; **Answer / Decline toast action buttons were intentionally not added** in this milestone because unpackaged toast action callbacks require a registered Start Menu shortcut/AUMID and background/foreground activation verification across Windows versions before they can be considered reliable.
- Native toast visibility depends on Windows notification settings, Focus/Do Not Disturb, and unpackaged registration on the target machine, so **native Windows notifications are NOT marked verified solely because `Show()` succeeds**.

---

## 3. Build and Automated Test Results

### Builds
- `build_m1\ALL_BUILD.vcxproj` (`Debug|x64` & `Release|x64`): **Succeeded** (0 errors), including `tsip_winui_sound_tests.exe`.
- `tsip_winui\tsip_winui.vcxproj` (`Debug|x64`): **Succeeded** (`tsip_winui\build_winui\Debug\x64\tsip_winui.exe`).
- `tsip_winui\tsip_winui.vcxproj` (`Release|x64`): **Succeeded** (`tsip_winui\build_winui\Release\x64\tsip_winui.exe`).

### CTest (`5/5` Passed in both Debug and Release)
Command:
```powershell
& "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe" --test-dir build_m1 -C Debug --output-on-failure
& "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe" --test-dir build_m1 -C Release --output-on-failure
```
- **Debug (`39.03 s`):** `tsip_core_smoke` (Passed), `tsip_core_unit_tests` (Passed), `tsip_winui_audio_tests` (Passed), `tsip_winui_blf_tests` (Passed), `tsip_winui_sound_tests` (Passed).
- **Release (`38.94 s`):** `tsip_core_smoke` (Passed), `tsip_core_unit_tests` (Passed), `tsip_winui_audio_tests` (Passed), `tsip_winui_blf_tests` (Passed), `tsip_winui_sound_tests` (Passed).

---

## 4. Verification Breakdown

### Automated / Mock-Verified (`tsip_winui_sound_tests`)
- Incoming call answered / declined / remote canceled before answer -> ringtone starts on `INCOMING` and stops immediately on `ESTABLISHED` or `CLOSED`.
- Multiple incoming calls & retransmitted `INCOMING` events -> deduplicated tracking, ringtone continues until all incoming calls resolve.
- Outgoing `100 Trying` (silent), `180 Ringing` (local ringback, repeated `180` idempotent, stops on `ESTABLISHED`/`CLOSED`/hangup).
- Outgoing `183 Session Progress` with immediate RTP (`rx_packets > 0`), absent RTP (fallback ringback after `1500 ms`), and delayed RTP (immediately stops local ringback).
- DTMF Q.23 frequency table (`0–9`, `*`, `#`), raised-cosine envelope smoothing, disabled-setting respect, volume `0` exact silence, and 25 repeated call cycles + `ResetAllCalls()` cleanup.
- `IncomingNotificationTracker` deduplication, per-call dismissal, `DismissAll()`, and `PhoneSoundManager` WASAPI worker start/play/device-change/shutdown lifecycle smoke test.

### Pending Manual Live Verification (FreePBX & Desktop UI)
1. Launch `tsip_winui\build_winui\Release\x64\tsip_winui.exe` (or `Debug\x64\tsip_winui.exe`).
2. Open Settings -> **Sounds & Notifications** -> click **Test Ringtone**, adjust volume slider, select an independent ringtone speaker, and click **Test Notification** (verify toast appears in Windows Action Center).
3. Dialpad tones: press `0–9`, `*`, `#` while idle (audible locally, no SIP traffic) and during an active call (audible locally + single RFC 2833 DTMF digit received by FreePBX).
4. Incoming call from FreePBX while tSIP is minimized/unfocused: verify repeating ringtone on the configured ringtone device, Windows desktop notification appears, clicking notification focuses tSIP without auto-answering, and ringtone + notification clear immediately on Answer, Decline, or remote caller Cancel.
5. Outgoing call to FreePBX extension (`180 Ringing`) vs early-media destination (`183` with SDP): verify local North American ringback plays on `180` and does NOT overlap network early media on `183`.
6. Unplug/switch headset during ringtone and disconnect/close window during playback: verify clean recovery and zero stuck audio.
