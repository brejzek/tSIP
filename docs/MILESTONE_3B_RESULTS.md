# tSIP Milestone 3B — Security, Audio Reliability & Production Hardening Results

**Date:** 2026-12-11  
**Scope:** Security & dependency audit, Windows Credential Manager storage & legacy migration, SIP over TLS 1.2+, SDES-SRTP media encryption, audio endpoint recovery, network & registration resilience, call-state hardening, sensitive diagnostic redaction & log rotation, deployment readiness inventory, and automated verification.  
**UI Layout:** Approved Milestone 3A.4 three-panel WinUI 3 layout preserved unchanged.

---

## 1. Security & Dependency Audit

### Actual Linked Dependencies (`tsip_winui.exe` Release|x64)
Inspected via `dumpbin /dependents tsip_winui\build_winui\Release\x64\tsip_winui.exe`:
- **Windows System DLLs:** `WS2_32.dll`, `IPHLPAPI.DLL`, `WINMM.dll`, `ole32.dll`, `ADVAPI32.dll` (Credential Manager `CredWriteW`/`CredReadW`/`CredDeleteW`), `CRYPT32.dll` (Windows `ROOT` CA store import for TLS), `KERNEL32.dll`, `USER32.dll`, `OLEAUT32.dll`, `api-ms-win-core-winrt-l1-1-0.dll`, `api-ms-win-core-winrt-error-l1-1-1.dll`.
- **OpenSSL 4.1.1 (x64, ShiningLight SDK `C:\Program Files\OpenSSL-Win64`):** `libssl-4-x64.dll` (`1,464,320` bytes) and `libcrypto-4-x64.dll` (`7,435,264` bytes), copied into `Debug\x64` and `Release\x64` via `CopyOpenSSLRuntimeDlls`.
- **Microsoft VC++ Runtime (`/MD` dynamic):** `MSVCP140.dll`, `VCRUNTIME140.dll`, `VCRUNTIME140_1.dll`, Universal CRT (`api-ms-win-crt-*.dll`). Requires **Microsoft Visual C++ 2015–2022 Redistributable (x64)** on target machines.
- **Microsoft Windows App SDK (`1.6.250205002`) & C++/WinRT (`2.0.240405.15`):** Self-contained (`<WindowsAppSDKSelfContained>true</WindowsAppSDKSelfContained>`), bundling 34 WinAppSDK/WinUI3 DLLs alongside `tsip_winui.exe`.

### Legacy / Unused In-Tree Components
- **`openssl/` (`OpenSSL 1.1.1d`, EOL Sep 2023, Win32-only):** **NOT** linked, loaded, or distributed. `CMakeLists.txt` explicitly requires `OpenSSL >= 3.0` (`4.1.1` detected).
- **`ffmpeg/` (LGPL v3), `portaudio/`, `opus/`, `speex/`, `gsm/`, `zrtpcpp/`, `sdl2/`, `lua/`, `scintilla/`, `jsoncpp/`:** Present in repository for legacy tSIP compatibility; **NOT** compiled or linked into `tsip_core` or `tsip_winui.exe`.
- **Third-Party Licensing:** All linked components (`re`, `rem`, `baresip_core` BSD-3-Clause; `sxmlc` BSD-2-Clause; `g722` Public Domain; OpenSSL 4.1.1 Apache-2.0; Windows App SDK MIT/Microsoft License) are permissive and compatible with commercial distribution when accompanied by standard copyright/Apache-2.0 notices.

---

## 2. Implemented Changes & Verification Matrix

| Feature | Implementation Summary | Verification Level |
|---|---|---|
| **Windows Credential Manager (`WindowsCredentialStore.h/.cpp`)** | Stores SIP passwords via `CredWriteW`/`CredReadW`/`CredDeleteW` (`CRED_TYPE_GENERIC`, target `tSIP:sip:<server>:<port>:<user>`). Zeroizes buffers with `SecureZeroMemory`. | **Unit-tested** (`tsip_winui_security_tests`, live Windows CredMan) + **Implemented** in `MainWindow` |
| **Plaintext Migration & Atomic Write** | `MigrateLegacySettingsSecret` reads legacy `"password"`/`"secret"` from `settings.json`, writes & verifies readback in CredMan, atomically rewrites `settings.json` (`WriteFileAtomic`), never creates plaintext `.bak`, and warns on existing `.bak` files containing secrets. | **Unit-tested** (`tsip_winui_security_tests`) + **Implemented** in `LoadSettings`/`SaveSettings` |
| **Config Import/Export Credential Guard (`ConfigExportImport.h`)** | Added `tls` transport & `media_enc` (`none`/`srtp`/`srtp-mand`); excludes passwords, CredMan secrets, local audio IDs, and local CA file paths; warns & ignores any credential field in untrusted imports; full import never overwrites saved passwords. | **Unit-tested** (`tsip_winui_security_tests` & `tsip_winui_blf_tests`) |
| **SIP over TLS 1.2+ (`re/src/tls/openssl/tls.c`, `tsip_core.cpp`)** | Enabled `USE_OPENSSL` + `USE_TLS` + `TLS_BIO_OPAQUE` in `CMakeLists.txt`; updated `tls_alloc` to `TLS_method()` with `TLS1_2_VERSION` minimum; imports Windows `ROOT` CA store (`tls_add_windows_ca`) + optional custom PEM CA (`tls_ca_file`); enforces `verify_server = true` with no downgrade to TCP/UDP and no global bypass. | **Unit-tested** (OpenSSL 4.1.1 `X509_STORE` chain, untrusted CA rejection, SAN/hostname match/mismatch in `tsip_core_unit_tests`) + **Implemented** in `tsip_core` & Settings UI; **Pending live FreePBX TLS test** |
| **SDES-SRTP Media Encryption (`baresip/modules/srtp/srtp_srtp.c`, `tsip_core.cpp`)** | Compiled and registered `exports_srtp` (`srtp`, `srtp-mand`, `srtp-mandf`); zeroizes `key_tx`/`key_rx` in `destructor()`; `TSIP_MEDIA_ENC_SRTP_MANDATORY` (`;mediaenc=srtp-mand`) rejects plaintext `RTP/AVP` answers without fallback. | **Integration-tested** (loopback `MockSipServer` plaintext `RTP/AVP` rejection under `SRTP_MANDATORY` in `tsip_core_unit_tests`) + **Implemented** in Settings UI; **Pending live FreePBX SRTP test** |
| **Audio Device Recovery (`AudioRecoveryHelper.h`, `MainWindow.xaml.cpp`)** | Event-driven `IMMNotificationClient` debounced (`250 ms`), enumerates off-UI-thread, distinguishes intentional Receive-Only vs unexpected missing mic/speaker, supports configurable fallback to Windows default, auto-recovers preferred endpoint on hot-plug, deduplicates error banners/logs, and keeps ringtone output separate. | **Unit-tested** (`tsip_winui_security_tests`) + **Integration-tested** (`tsip_core_unit_tests` invalid WASAPI device error + recovery) |
| **Network & Registration Resilience (`NetworkMonitor.h/.cpp`, `ReconnectPolicy.h`)** | `NotifyIpInterfaceChange` monitor + `1500 ms` debounce triggers `ResetTransport()` + `Register(0)` without storms; bounded exponential backoff (`2s..60s`) with `±20%` jitter; halts automatic retries on `401`/`403`/`404`/`407` auth rejection until credentials/settings change or manual Reconnect. | **Unit-tested** (`tsip_winui_security_tests`) + **Implemented** in `MainWindow` |
| **Call-State & Lifecycle Hardening (`tsip_core.cpp`, `MainWindow.xaml.cpp`)** | Atomic `calls.erase(call_uid)` check prevents duplicate `TSIP_CALL_CLOSED` events on rapid double hangup; `owned_account::password` zeroized in `tsip_core_destroy`; 1.2s double-dial guard in `OnCallClick`. | **Integration-tested** (`tsip_core_unit_tests` rapid double-hangup + 25-cycle stress test) |
| **Security Logging & Rotation (`tsip_core.cpp`, `LogRedactor.h`, `SipCoreController.cpp`)** | Case-insensitive redaction of `Authorization:`, `Proxy-Authorization:`, `password=`, `secret=`, `pass=`, `token=`, and SDP `a=crypto: ... inline:<key>`; `2 MB` log rotation (`tsip_winui.log` -> `.1` -> `.2`); verbose SIP trace disabled by default. | **Unit-tested** (`tsip_winui_security_tests`) + **Integration-tested** (`tsip_core_unit_tests`) |
| **WinUI Responsive Layout & Drag-and-Drop** | Preserved Milestone 3A.4 layout, densities (`44`/`60`/`76 px`), and drag-and-drop. | **GUI-tested** (`scripts/test_m3a4_responsive_uia.ps1` on `Release|x64`) |

> **Active Call Endpoint Transition Note:** During an active call, `MainWindow` applies updated device specifiers asynchronously via `tsip_core_set_audio_devices()`. If the selected Windows endpoint disappears mid-call and `audio_fallback_to_default` is enabled, `AudioRecoveryHelper` switches the target to `"default"` and reopens the WASAPI stream; if no active endpoint exists, capture/playback reports `TSIP_EVENT_AUDIO_ERROR` cleanly without crashing.

---

## 3. Build, CTest, and UIA Verification Results

### Builds
- `build_m1\ALL_BUILD.vcxproj` (`Debug|x64` & `Release|x64`): **Succeeded** (0 errors).
- `tsip_winui\tsip_winui.vcxproj` (`Debug|x64` & `Release|x64`): **Succeeded** (0 errors; `libssl-4-x64.dll` and `libcrypto-4-x64.dll` copied to `build_winui\Debug\x64` and `build_winui\Release\x64`).

### CTest (`6/6` Passed in both Debug and Release)
- **Debug (`38.68 s`):** `tsip_core_smoke` (0.11 s), `tsip_core_unit_tests` (38.06 s), `tsip_winui_audio_tests` (0.03 s), `tsip_winui_blf_tests` (0.07 s), `tsip_winui_sound_tests` (0.31 s), `tsip_winui_security_tests` (0.09 s).
- **Release (`38.68 s`):** `tsip_core_smoke` (0.13 s), `tsip_core_unit_tests` (38.06 s), `tsip_winui_audio_tests` (0.05 s), `tsip_winui_blf_tests` (0.06 s), `tsip_winui_sound_tests` (0.30 s), `tsip_winui_security_tests` (0.08 s).

### Release UIA Verification (`scripts/test_m3a4_responsive_uia.ps1`)
- Executed against `tsip_winui\build_winui\Release\x64\tsip_winui.exe` at `96 DPI (100%)`: **ALL MILESTONE 3A.4 RESPONSIVE & DENSITY UIA TESTS PASSED** (all 4 window sizes bounded, zero SIP/BLF log activity on resize, density heights `44 < 60 < 76`, drag-and-drop & Cancel verified).

---

## 4. Deployment Readiness Inventory (For Milestone 4C Installer)

Copying `tsip_winui.exe` alone is **not** sufficient. A standalone installation package must include:
1. **`tsip_winui.exe`** (`Release|x64`) + `resources.pri` + `MainWindow.xbf` / `App.xbf`.
2. **OpenSSL 4.1.1 x64 DLLs:** `libssl-4-x64.dll` and `libcrypto-4-x64.dll` in the application directory.
3. **Self-Contained Windows App SDK `1.6.250205002`:** All 34 bundled WinAppSDK/WinUI3 DLLs, `.winmd`, and locale resource directories from `tsip_winui\build_winui\Release\x64\`.
4. **Microsoft Visual C++ 2015–2022 Redistributable (x64):** Required prerequisite (`MSVCP140.dll`, `VCRUNTIME140.dll`, `VCRUNTIME140_1.dll`).
5. **Per-User Runtime State (`%LOCALAPPDATA%\tSIP\`):** `settings.json` (no secrets), `tsip_winui.log` (+ `.1`/`.2` rotated), and Windows Credential Manager entries (`tSIP:sip:<server>:<port>:<user>`).
6. **Third-Party Notices:** Include `LICENSE` (tSIP BSD-3-Clause), Creytiv `re`/`rem`/`baresip` BSD-3-Clause notices, `sxmlc` BSD-2-Clause, and OpenSSL 4.1.1 Apache-2.0 notice.

---

## 5. FreePBX TLS & SDES-SRTP Configuration Guide

1. **PJSIP TLS Transport (`Settings -> Asterisk SIP Settings -> SIP Settings [chan_pjsip]`):**
   - Enable **TLS (`0.0.0.0:5061`)**, select a server certificate signed by a trusted CA (public CA such as Let's Encrypt, or your internal enterprise/FreePBX CA) whose **Subject Alternative Name (SAN)** matches the SIP Server hostname/IP entered in tSIP.
   - Set **SSL Method** to `tlsv1_2` or `tlsv1_3` (tSIP enforces TLS 1.2+).
2. **Certificate Trust on Windows Clients:**
   - **Recommended:** Install your internal CA root certificate into Windows `Local Machine -> Trusted Root Certification Authorities` (`certlm.msc`) so `tls_add_windows_ca()` trusts it automatically.
   - **Alternative:** Specify the PEM CA bundle path in tSIP Settings → **Custom TLS CA File (PEM)**. Never disable server certificate verification.
3. **Extension Media Encryption (`Applications -> Extensions -> [ext] -> Advanced`):**
   - Set **Transport** to `0.0.0.0-tls`.
   - Set **Media Encryption** to `SRTP via in-SDP` (**SDES-SRTP**, NOT DTLS-SRTP).
   - In tSIP Settings, select **SRTP Required (SDES, reject plaintext)** (or **SRTP Optional** during phased migration).
4. **NAT & Firewall:** Open/forward `TCP 5061` (SIP TLS) and the FreePBX RTP UDP port range (default `10000–20000`), and verify `External Address` / `Local Networks` in FreePBX SIP Settings.
5. **Confirming Encryption Active:** On FreePBX CLI (`asterisk -rx "pjsip show endpoint <ext>"` and `"pjsip show channelstats"`), confirm `transport=0.0.0.0-tls` and `media_encryption=sdes`, and check `tsip_winui.log` for `SRTP is Enabled (cryptosuite=AES_CM_128_HMAC_SHA1_80)` with `inline:[REDACTED]`.

---

## 6. Manual FreePBX Acceptance Checklist

1. [ ] **UDP Registration:** Register extension, confirm `Registered` and BLF subscriptions active.
2. [ ] **Normal Calling & Two-Way Audio:** Place & receive calls, confirm bidirectional audio.
3. [ ] **Ringing & Notifications:** Confirm incoming ringtone, outgoing ringback, and Windows toast notification.
4. [ ] **BLF & Transfers:** Confirm BLF transitions (Available/Ringing/Busy), blind transfer, attended transfer, and parking transfer.
5. [ ] **TLS Registration (5061):** Configure PJSIP TLS + trusted CA, switch tSIP to `TLS`, confirm registration, BLF `SUBSCRIBE/NOTIFY`, and transfer over TLS.
6. [ ] **SDES-SRTP Negotiation:** Enable `sdes` on FreePBX + `SRTP Required` in tSIP, confirm call establishes and log shows `SRTP is Enabled` (and confirm plaintext `RTP/AVP` extension is rejected).
7. [ ] **Audio Endpoint Disconnect/Reconnect:** Unplug USB headset before/during call, confirm alert banner + fallback (if enabled) + automatic recovery when re-plugged.
8. [ ] **Network Interruption & Recovery:** Disconnect Wi-Fi/Ethernet or toggle VPN, confirm exponential backoff reconnect and automatic BLF resubscription upon recovery.
