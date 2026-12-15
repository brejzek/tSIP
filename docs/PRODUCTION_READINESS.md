# tSIP Modernization — Production Readiness Backlog

**Baseline Commit:** `8ad7e8a` (+ Milestone 3A.1 BLF state correctness & regression updates)  
**Scope:** Prioritized engineering backlog and recommended implementation order for transitioning the Windows WinUI 3 softphone from Milestone 3A functional reliability to production deployment and eventual mobile expansion. **None of these items are implemented in Milestone 3A / 3A.1.**

---

## 1. Recommended Implementation Order

Execute in four sequential phases so security and distribution foundations are in place before desktop polish and mobile ports:

1. **Phase 1 — Security & Crypto Foundation (P0):**
   1. **P0.1:** TLS/SRTP and maintained crypto dependencies (OpenSSL 3.x LTS)
   2. **P0.2:** Windows Credential Manager (`CredWriteW`/`CredReadW`) & in-memory secret hygiene
   3. **P0.3:** SIP stack (`re` / `baresip` / `sxmlc`) security updates & x64 hardening
2. **Phase 2 — Build, Packaging & Telemetry (P1):**
   4. **P1.1:** Automated CI builds (GitHub Actions for Debug/Release x64 + CTest)
   5. **P1.2:** Windows installer (MSIX or Inno Setup / WiX + VC++ Redistributable + code signing)
   6. **P1.3:** Application crash reporting (WER local minidumps + sanitized diagnostic export)
3. **Phase 3 — Desktop Communications UX (P2):**
   7. **P2.1:** System tray & background incoming call notifications
   8. **P2.2:** Call history and contacts directory
4. **Phase 4 — Cross-Platform Mobile Expansion (P3):**
   9. **P3.1:** iOS and Android portability (`tsip_core` POSIX/Xcode/NDK builds, `audiounit`/`oboe`, `g_active_core` removal, push/CallKit shells)

---

## 2. Prioritized Backlog

### P0 — Critical Security & Crypto Blockers (Required Before Public/Internet Deployment)

#### P0.1 — TLS/SRTP and Maintained Crypto Dependencies
- **Current State:** `CMakeLists.txt` builds `re` and `baresip_core` without `USE_OPENSSL` or `USE_TLS`; `build_aor()` in `tsip_core/src/tsip_core.cpp` rejects `TSIP_TRANSPORT_TLS` with `ENOTSUP`; `srtp` / `gzrtp` media modules are not compiled; legacy `openssl/` (1.1.x, EOL September 2023) remains unused in-tree.
- **Work Required:**
  - Replace/ignore in-tree OpenSSL 1.1 with a maintained **OpenSSL 3.x LTS** (via vcpkg or pinned prebuilt SDK) and enable `USE_OPENSSL` / `USE_TLS` in `CMakeLists.txt`.
  - Compile and register `srtp` (and optionally `dtls_srtp`) in `baresip_core` and `tsip_core_static.c`.
  - Add TLS transport selection (`TSIP_TRANSPORT_TLS`), CA/cert verification options, and SRTP policy settings to `tsip_winui` Settings and `settings.json`.
- **Verification:** Loopback TLS/SRTP handshake tests in `tsip_core_unit_tests` + live FreePBX TLS/SRTP call and BLF verification.

#### P0.2 — Windows Credential Manager Integration
- **Current State:** `%LOCALAPPDATA%\tSIP\settings.json` stores zero secrets, and `m_session_password` is kept in plain `std::string` memory for the session (requiring re-entry on restart).
- **Work Required:**
  - Persist SIP account passwords in **Windows Credential Manager** (`CredWriteW` / `CredReadW` / `CredDeleteW`) keyed by server/user/account target name (`tSIP:<server>:<user>`).
  - Clear password buffers via `SecureZeroMemory` immediately after passing credentials into `tsip_core_create()` / `tsip_core_start()`, and provide a UI option to forget saved credentials.
- **Verification:** Unit/integration tests for credential store/load/delete + restart persistence check in `tsip_winui.exe`.

#### P0.3 — SIP Stack Security Updates & x64 Hardening
- **Current State:** The in-tree `re` / `rem` / `baresip` / `sxmlc` snapshot is an older fork with MSVC x64 pointer-truncation warnings (`C4311`, `C4312`, `C4180`) and legacy Win32/Borland patches.
- **Work Required:**
  - Audit or rebase `re`, `rem`, `baresip`, and `sxmlc` against upstream security advisories (SIP parser, SDP parser, HTTP/XML parser, RTP/RTCP bounds checks).
  - Resolve `C4311`/`C4312` pointer/handle truncation warnings in `re/src/fmt/print.c` and `re/src/thread/thread_win32.c`.
  - Remove unused `presence` module initialization cleanly or implement explicit `;presence=p2p` support.
- **Verification:** Fuzz/malformed-packet regression tests for SIP, SDP, and `dialog-info+xml` parsers + `/W4` clean build target for `tsip_core` and `tsip_winui`.

---

### P1 — Distribution, CI & Operational Reliability

#### P1.1 — Automated CI Builds & Test Gate
- **Current State:** Builds and CTest suites (`tsip_core_smoke`, `tsip_core_unit_tests`, `tsip_winui_audio_tests`, `tsip_winui_blf_tests`) are executed manually on a developer workstation.
- **Work Required:**
  - Add a GitHub Actions workflow (`windows-latest`) that configures CMake (`build_m1`), builds `Debug|x64` and `Release|x64` for both `ALL_BUILD.vcxproj` and `tsip_winui.vcxproj`, and runs `ctest --output-on-failure` on every PR and push to `master`.
  - Upload build artifacts and test logs on failure.
- **Depends On:** None (can start in parallel with P0, updating workflow once OpenSSL 3.x is integrated).

#### P1.2 — Windows Installer & Runtime Packaging
- **Current State:** `tsip_winui.exe` (`Release|x64`) bundles 34 self-contained Windows App SDK `1.6.250205002` DLLs (`<WindowsAppSDKSelfContained>true</WindowsAppSDKSelfContained>`), while VC++ Runtime (`/MD` `MSVCP140.dll`, `VCRUNTIME140.dll`, `VCRUNTIME140_1.dll`) is not bundled.
- **Work Required:**
  - Create a signed installer (MSIX package or WiX / Inno Setup) that installs `tsip_winui.exe`, bundled WinAppSDK dependencies, and ensures the **Microsoft Visual C++ 2015–2022 Redistributable (x64)** prerequisite is satisfied.
  - Evaluate upgrading `Microsoft.WindowsAppSDK` to the latest servicing release and trimming unused self-contained components if appropriate.
  - Establish Authenticode code signing for `tsip_winui.exe` and the installer package.

#### P1.3 — Application Crash Reporting & Diagnostics Bundle
- **Current State:** Runtime logs write asynchronously to `%LOCALAPPDATA%\tSIP\tsip_winui.log` with `Authorization:`/password redaction; crashes rely on local Windows Event Viewer / WER.
- **Work Required:**
  - Register a lightweight unhandled-exception / WER local minidump handler (`MiniDumpWriteDump` with `MiniDumpNormal`, avoiding full process heap memory so credentials/audio are excluded) in `%LOCALAPPDATA%\tSIP\crashes\`.
  - Add log rotation (size/age cap on `tsip_winui.log`) and a one-click **"Export Diagnostics Bundle"** action in Settings/Diagnostics that packages recent redacted logs and device inventory.

---

### P2 — Desktop Softphone Feature Completeness

#### P2.1 — System Tray & Background Incoming Call Notifications
- **Current State:** Closing `MainWindow` exits the process; incoming calls flash the taskbar (`FlashWindowEx`) and display `IncomingCallBanner` inside the window.
- **Work Required:**
  - Add a system tray (`Shell_NotifyIconW`) option ("Minimize to tray on close", Quick Status indicator, Exit/Restore menu).
  - Integrate Windows App SDK `AppNotificationManager` interactive toast notifications for incoming calls when minimized/backgrounded, with **Answer** and **Decline** actions marshaled onto the UI `DispatcherQueue`.
  - Add configurable ringtone / ringback audio device routing (note current log: `play: Could not load ringback.wav`).

#### P2.2 — Call History and Contacts
- **Current State:** Only BLF extensions (`m_blfs`) and current active calls (`m_calls`) are persisted or tracked.
- **Work Required:**
  - Persist recent call records (timestamp, direction, peer URI/display name, duration, disposition: answered/missed/canceled/failed) in `%LOCALAPPDATA%\tSIP\` (JSON or SQLite) with click-to-dial and clear controls.
  - Add a local searchable Contacts list integrated with the Dialer and BLF quick-add.

---

### P3 — Cross-Platform Mobile Portability (iOS & Android)

#### P3.1 — Portable `tsip_core` Mobile Builds & Audio Backends
- **Current State:** `tsip_core/include/tsip_core.h` (`TSIP_CORE_API_VERSION = 2`) is 100% free of Windows types (`<stdint.h>` only) and Windows MMDevice logic is isolated in `tsip_winui/WindowsAudioManager.*`, but only Windows x64 has been compiled/tested. `tsip_core.cpp` still relies on single-instance `std::atomic<tsip_core *> g_active_core` for `re` print/dbg and `baresip` `contact` callbacks.
- **Work Required:**
  - Validate CMake cross-compilation of `re`, `rem`, `baresip_core`, and `tsip_core` for **iOS** (Xcode / arm64 + simulator) and **Android** (NDK / arm64-v8a + x86_64), including IPv6/NAT64 support required by Apple App Store.
  - Implement and register `audiounit` (iOS) and `oboe` / `opensles` (Android) modules in `tsip_core_static.c`.
  - Refactor `baresip` `contact_add()` / `dialog_info` / `presence` and `re` `print_handler_set` to carry `void *user_data` if multi-instance `tsip_core_t*` support becomes necessary.
  - Build native Swift (`CallKit` / `PushKit` / `AVAudioSession`) and Kotlin (`ConnectionService` / `FCM` / `AudioManager`) app shells over `tsip_core.h`.
