# tSIP Milestone 4C — Missed Call Fix, Release Packaging, and Windows Distribution (`v0.4.0`)

## Summary

Milestone 4C resolves the ignored incoming call classification defect (`Unclassified` / `"Call ended: Unknown error"`), refines SIP Digest authentication retry handling (`401`/`407` vs `403`/`404`), and packages a reproducible Windows 11 x64 Release (`v0.4.0`) as both a portable ZIP archive and a per-user Inno Setup installer.

---

## 1. Root Cause & Fix: Missed-Call Classification

### Root Cause
1. **`libre` error string lookup on MSVC/Windows (`re/src/fmt/str_error.c`)**:
   In `re/src/sipsess/accept.c`, an incoming call canceled by the remote caller invokes `sipsess_terminate(sess, E_SIP_SESSION_CLOSED_CANCEL, msg)`. On Windows (`MSVC x64`), `str_error()` in `re/src/fmt/str_error.c` fell directly through to `strerror_s()`, which does not recognize `re`'s custom negative error codes (`E_SIP_SESSION_CLOSED_BYE`, `E_SIP_SESSION_CLOSED_CANCEL`, etc.) and returned `"Unknown error"`.
2. **Core call-outcome classification (`tsip_core/src/tsip_core.cpp`, `tsip_core/include/tsip_core.h`)**:
   `tsip_core` did not track whether an inbound call was actually offered/ringing to the user (`was_offered`), and `"Unknown error"` did not match the missed-call termination branches. As a result, an ignored incoming call that rang and was canceled by the PBX/caller recorded `TSIP_CALL_OUTCOME_UNCLASSIFIED` and surfaced `"Call ended: Unknown error"` in the UI footer.

### Fixes Implemented
- **`re/src/fmt/str_error.c`**: Added explicit `switch (errnum)` mappings before `#ifdef HAVE_STRERROR_R` / `#elif defined(WIN32)` for `E_SIP_SESSION_CLOSED_BYE` (`"End of call (BYE received)"`), `E_SIP_SESSION_CLOSED_CANCEL` (`"End of call (CANCEL received)"`), `E_AUDIO_SOURCE_FILE_FOPEN_ERROR`, `E_AUDIO_SOURCE_DEV_OPEN_ERROR`, and `E_AUDIO_OUTPUT_DEV_OPEN_ERROR`.
- **`tsip_core/include/tsip_core.h` & `tsip_core/src/tsip_core.cpp`**:
  - Preserved `TSIP_CORE_API_VERSION = 4` (additive API).
  - Added `tsip_core_classify_call_outcome_v2(dir, was_offered, ever_established, local_hangup, sip_code, reason)` and tracked `call_meta::was_offered` (set on `UA_EVENT_CALL_INCOMING` and inbound `UA_EVENT_CALL_RINGING`).
  - Offered inbound calls that never established and terminate via `CANCEL`, `487`, `408`, `480`, or `"Unknown error"` now classify as `TSIP_CALL_OUTCOME_MISSED`.
  - Unoffered inbound calls remain non-missed (`FAILED` or `UNCLASSIFIED`), local decline remains `TSIP_CALL_OUTCOME_DECLINED`, and SIP-confirmed answered-elsewhere remains `TSIP_CALL_OUTCOME_ANSWERED_ELSEWHERE`.
- **`tsip_winui/MainWindow.xaml.cpp`**: Updated `TSIP_CALL_CLOSED` footer status text to display neutral, outcome-aware messages (`"Missed call from ..."`, `"Call declined."`, `"Call answered elsewhere."`, etc.) instead of `"Call ended: Unknown error"`.

---

## 2. SIP Authentication Retry Classification

- **`tsip_winui/ReconnectPolicy.h`**:
  - Separated `IsPermanentAuthFailure` (`403 Forbidden`, `404 Not Found` -> immediate halt without retry) from `IsAuthChallengeFailure` (`401 Unauthorized`, `407 Proxy Authentication Required`).
  - Normal Digest `401`/`407` challenges are allowed up to `kMaxConsecutiveAuthChallenges = 3` bounded-backoff retries before halting, preventing both premature permanent-failure lockouts during transient auth challenges and infinite registration storms on invalid credentials.

---

## 3. Build, CTest, and WinUI UIA Verification

### Native C/C++ Builds & CTest
- **`build_m1` (`tsip_core` & test suites)**:
  - **Debug x64**: `ctest --test-dir build_m1 -C Debug --output-on-failure` — **7/7 passed** (`39.57 s`).
  - **Release x64**: `ctest --test-dir build_m1 -C Release --output-on-failure` — **7/7 passed** (`38.83 s`).
  - Includes updated `test_m4_call_outcome_classification_and_metadata` (`tsip_core_unit_tests`) and `test_reconnect_policy` (`tsip_winui_security_tests`).
- **`tsip_winui/tsip_winui.vcxproj`**:
  - **Debug | x64**: Built cleanly (`0` errors).
  - **Release | x64**: Built cleanly (`0` errors).

### WinUI Automated UIA Verification
- `scripts/test_m3a4_responsive_uia.ps1` (Release x64): **ALL MILESTONE 3A.4 RESPONSIVE & DENSITY UIA TESTS PASSED**
- `scripts/test_m4ab_workspace_uia.ps1` (Release x64 build output): **ALL MILESTONE 4A+4B WORKSPACE UIA TESTS PASSED**
- `scripts/test_m4ab_workspace_uia.ps1 -ExePath c:\Dev\tSIP\dist\tSIP-0.4.0-win64-portable\tsip_winui.exe` (staged portable directory): **ALL MILESTONE 4A+4B WORKSPACE UIA TESTS PASSED**
  - Verified workspace collapsed by default, 900x650 and 1100x750 compact exclusive layout (zero overlap), 1920x1080 wide 3-panel layout (`Phone=336`, `Sidecar=780`, `Ws=340`), dynamic resize, keyboard focus, contact add/search, zero SIP/BLF activity during resize/navigation, and persistence across restart.

---

## 4. Release Packaging & Distribution (`v0.4.0`)

### Build & Packaging Scripts
- Portable package builder: `scripts/build_release_package.ps1`
- Inno Setup script: `installer/tSIP.iss` (Inno Setup `6.7.3`)
- Installer build script: `scripts/build_installer.ps1`
- End-user documentation: `docs/INSTALL_README.md`
- Third-party license notices: `docs/THIRD_PARTY_NOTICES.txt`

### Artifacts & SHA-256 Checksums

| Artifact | Path | SHA-256 |
|---|---|---|
| Release Executable | `C:\Dev\tSIP\tsip_winui\build_winui\Release\x64\tsip_winui.exe` | `01D2A2C155CFE713E9F2673032E8DB7D759A275EE5DEB76AB680E3465C66E299` |
| Portable Directory | `C:\Dev\tSIP\dist\tSIP-0.4.0-win64-portable` | — (242 staged files) |
| Portable ZIP | `C:\Dev\tSIP\dist\tSIP-0.4.0-win64-portable.zip` | `1960157484304C50A3F446D04FDA26FBF06862A37C4DC995ED1E0AE96B8E2023` |
| Windows Installer | `C:\Dev\tSIP\dist\tSIP-0.4.0-win64-setup.exe` | `3076A9EEEB2889BB28BA89EC3AFA4C1D2A86BC50CEEC738E5E9F52BE61D93074` |

### Release Dependency Inventory (`dumpbin /dependents`)
Verified on `c:\Dev\tSIP\dist\tSIP-0.4.0-win64-portable\tsip_winui.exe`:
- **Bundled app-local OpenSSL 3.x**: `libssl-4-x64.dll`, `libcrypto-4-x64.dll`
- **Bundled self-contained Windows App SDK**: `Microsoft.WindowsAppRuntime.dll`, `Microsoft.ui.xaml.dll`, `Microsoft.UI.Xaml.Controls.dll`, `resources.pri`, and supporting WinUI 3 runtime DLLs/PRI/XBF resources (`242` total staged files, **0** debug DLLs such as `*D.dll` or `ucrtbased.dll`).
- **OS system DLLs**: `WS2_32.dll`, `IPHLPAPI.DLL`, `WINMM.dll`, `ole32.dll`, `ADVAPI32.dll`, `CRYPT32.dll`, `KERNEL32.dll`, `USER32.dll`, `OLEAUT32.dll`, `api-ms-win-crt-*.dll`, `api-ms-win-core-winrt-*.dll`.
- **External prerequisite**: Microsoft Visual C++ 2015–2022 Redistributable (x64) (`MSVCP140.dll`, `VCRUNTIME140_1.dll`, `VCRUNTIME140.dll`).

### Installer Behavior (`installer/tSIP.iss`)
- Per-user installation (`PrivilegesRequired=lowest`) into `{localappdata}\Programs\tSIP` — no administrator privileges required.
- Creates Start Menu shortcut and optional Desktop shortcut.
- Registers Windows Uninstall entry (`tSIP 0.4.0`).
- Preserves `%LOCALAPPDATA%\tSIP\` (settings, phonebook, call history) and Windows Credential Manager secrets during upgrades and uninstall.
- **Code Signing**: Binaries and installer are **unsigned** (no Authenticode certificate applied; Windows SmartScreen may prompt on first launch).

---

## 5. Verification Scope & Tests NOT Performed

- **Passed on Developer Machine (Windows 11 x64)**:
  - `build_m1` Debug & Release CTest suites (`7/7` each).
  - `tsip_winui` Debug & Release x64 builds (`0` errors).
  - WinUI UIA suites (`test_m3a4_responsive_uia.ps1`, `test_m4ab_workspace_uia.ps1`) including direct launch of the staged portable `tsip_winui.exe`.
  - Portable ZIP and Inno Setup installer generation.
- **NOT Performed in This Session**:
  - **Clean fresh-machine VM validation** (a clean Windows 11 x64 machine without Visual Studio was not available in this environment).
  - **Live FreePBX ignored-call verification** (call-outcome fix is verified by unit tests against `tsip_core_classify_call_outcome_v2` and `re` `str_error` behavior; live PBX ring-then-cancel manual verification remains to be confirmed by the user).
  - **TLS and SDES-SRTP live interoperability** (previously deferred).
