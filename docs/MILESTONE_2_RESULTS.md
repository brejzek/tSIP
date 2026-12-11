# Milestone 2 Results: WinUI 3 Fluent Softphone Interface

**Status:** **Complete (WinUI 3 x64 Debug/Release Built, Non-Blocking Core Interop Integrated, Visual Screenshots Captured)**

---

## 1. Architecture & Platform Separation

Milestone 2 preserves complete platform independence in `tsip_core`:

1. **`tsip_core` (Pure C ABI, Platform-Independent):**
   - Header [`tsip_core/include/tsip_core.h`](../tsip_core/include/tsip_core.h) (`TSIP_CORE_API_VERSION = 1`) contains zero Windows/WinRT types.
   - Extended with `tsip_core_send_dtmf()`, `tsip_core_mute()`, and `TSIP_BLF_OFFLINE = 4` (with `on_presence()` wired to emit `TSIP_EVENT_BLF_STATE` for `PRESENCE_OPEN` / `PRESENCE_BUSY` / `PRESENCE_CLOSED` / `PRESENCE_UNKNOWN`).
   - Windows audio (`wasapi` RX/TX with automatic `nullaudio` TX fallback when `waveInGetNumDevs() == 0`) and `g722` wideband codec are compiled into [`baresip_core`](../CMakeLists.txt).
2. **`SipCoreController` (Non-Blocking C++/WinRT Interop Layer):**
   - [`tsip_winui/SipCoreController.h`](../tsip_winui/SipCoreController.h) and [`tsip_winui/SipCoreController.cpp`](../tsip_winui/SipCoreController.cpp).
   - Executes `tsip_core_create` / `tsip_core_start` / `tsip_core_stop` / `tsip_core_destroy` on a serialized background lifecycle thread so Connect/Disconnect never block the WinUI UI thread.
   - Uses generation-tagged, weak-referenced `EventSink` callbacks marshaled onto `winrt::Microsoft::UI::Dispatching::DispatcherQueue::TryEnqueue()` so events from superseded core instances or closing windows cannot dereference UI objects.
3. **`tsip_winui` (Unpackaged Self-Contained WinUI 3 Desktop App):**
   - Built with Windows App SDK `1.6.250205002` and C++/WinRT `2.0.240405.15`, `WindowsPackageType=None`, `WindowsAppSDKSelfContained=true`, Mica backdrop, extended custom titlebar (`AppTitleBar`), and Fluent controls.

---

## 2. Implemented Features & Honest Status Matrix

| Category | Feature | Implementation Status | Verification Notes |
|---|---|---|---|
| **Layout & Visuals** | Windows 11 Mica backdrop, custom slim titlebar, rounded Fluent cards/buttons, `SymbolIcon`/`FontIcon` icons, Auto/Light/Dark theme toggle + titlebar caption colors | Implemented | **Verified visually** in Dark & Light screenshots (`1066x673`) |
| **Left Dialer Panel** | Number entry field (`Enter` to dial, Backspace, Clear), 3x4 keypad with T9 labels + live in-call DTMF (`tsip_core_send_dtmf`), Call & Hang Up buttons | Implemented | UI rendered & compiled; outbound call + in-call signaling verified against live PBX (`gw1.bmrsystems.net:5060` and `192.168.16.10:5060`); DTMF validation unit-tested |
| **Active Call Controls** | Active call state/peer/elapsed timer (`DispatcherTimer`), Answer, Mute/Unmute (`tsip_core_mute`), Hold/Resume (`tsip_core_hold`), Transfer dialog (Blind & Attended Consult), Multi-call Switch & Complete Attended Xfer | Implemented | Outbound call & Hold/Resume verified live against PBX; `tsip_core_mute` API validation unit-tested; Inbound Banner / Blind & Attended Transfer UI flows implemented & compiled (live inbound/transfer re-test ready in new build) |
| **Incoming Call Notification** | Accent-bordered `IncomingCallBanner` with caller ID, Answer & Decline buttons + `FlashWindowEx` taskbar alert | Implemented | Compiled cleanly; triggers on `TSIP_CALL_INCOMING` |
| **Right BLF Dashboard** | Always-visible split-pane BLF dashboard with filter search box, custom names + extension numbers, 5-state legend (`Available`, `Ringing`, `Busy`, `Offline`, `Unknown`), click-to-call, in-call Blind/Attended transfer mode | Implemented | Live `SUBSCRIBE`/`NOTIFY` BLF updates (`202`/`200 OK`) verified against PBX; tiles show `Offline` when disconnected and `Unknown` while awaiting PBX `NOTIFY` (never fabricated) |
| **Settings & Persistence** | `Account & BLF Settings` dialog with Server, Port, UDP/TCP, Proxy, User, Auth User, Display Name, in-memory Password, and interactive `[Extension][Name][Delete]` BLF row editor | Implemented | Non-sensitive fields & `{ext, name}` BLF list saved to `%LOCALAPPDATA%\tSIP\settings.json`; passwords remain in memory only |
| **Diagnostics** | Collapsible `DiagExpander` with status summary, Copy/Clear log toolbar, auto-scrolling `DiagLogBox`, header redaction (`Authorization:` -> `[REDACTED]`), flushed `%LOCALAPPDATA%\tSIP\tsip_winui.log` | Implemented | Verified cleanly capturing `[RE]`, `[REG]`, `[CALL]` events |

---

## 3. Known Limitations & Incomplete Functionality

1. **TLS / SRTP Encrypted Signaling & Media:** `TSIP_TRANSPORT_TLS` returns `ENOTSUP` (`OpenSSL 1.1` bundled in `openssl/` is EOL and disabled in modern CMake/MSVC builds until upgraded to OpenSSL 3.x LTS in a future milestone). Settings UI explicitly notes UDP/TCP only.
2. **Audio Device Selection & Additional Codecs:** Audio uses Windows `wasapi` default endpoints (`G.711 PCMU/PCMA` and `G.722` wideband; automatic fallback to `nullaudio` TX when no active capture device exists). Explicit mic/speaker device dropdowns and `opus`/`speex`/`gsm` codecs are not yet integrated into `tsip_winui`.
3. **Credential Storage:** SIP password is held in session memory only (`m_session_password`) and never written to `settings.json`; Windows Credential Manager (`CredWriteW` / `CredReadW`) persistence is not yet implemented.
4. **BLF `Offline` State vs RFC 4235 `dialog-info`:** Standard FreePBX/Asterisk/FreeSWITCH `dialog-info+xml` reports `terminated` / `early` / `confirmed`. `TSIP_BLF_OFFLINE` appears locally when disconnected/unregistered or when a server sends SIP PIDF `PRESENCE_CLOSED`; extensions subscribed over `;dlginfo=p2p` alone will show `Available`, `Ringing`, `Busy`, or `Unknown` depending on PBX `NOTIFY` payloads.

---

## 4. Exact Prerequisites & Build Process

### Prerequisites
- **OS:** Windows 10 (1809+, build `17763`) or Windows 11 (recommended for Mica & extended titlebar).
- **Toolchain:** Visual Studio 2022 (`v143` toolset, MSVC `19.44`) with Desktop C++ x64 tools and CMake (`>= 3.20`).
- **Windows SDK:** `10.0.26100.0`.
- **NuGet Packages (restored for `tsip_winui`):**
  - `Microsoft.Windows.CppWinRT` (`2.0.240405.15`)
  - `Microsoft.WindowsAppSDK` (`1.6.250205002`)

### Step 1: Configure & Build `tsip_core` (`Debug` and `Release`, `x64`)
`tsip_winui` links static libraries from `build_m1\Debug` and `build_m1\Release`. Build `tsip_core` first:

```powershell
# Configure CMake (once)
& "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" `
  -S . -B build_m1 -G "Visual Studio 17 2022" -A x64

# Build Debug x64
& "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" `
  --build build_m1 --config Debug -- /v:minimal /m:1

# Build Release x64
& "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" `
  --build build_m1 --config Release -- /v:minimal /m:1
```

### Step 2: Run Core Automated Tests (`ctest`)
```powershell
& "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe" `
  --test-dir build_m1 -C Debug --output-on-failure

& "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe" `
  --test-dir build_m1 -C Release --output-on-failure
```
- **Observed Result:** `100% tests passed, 0 tests failed out of 2` (`tsip_core_smoke`, `tsip_core_unit_tests`) in both `Debug` and `Release`.

### Step 3: Build `tsip_winui` (`Debug|x64` and `Release|x64`)
```powershell
# Restore NuGet packages if not already present under %USERPROFILE%\.nuget\packages
& "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\MSBuild.exe" `
  tsip_winui\tsip_winui.vcxproj /t:Restore

# Build Debug|x64 -> tsip_winui\build_winui\Debug\x64\tsip_winui.exe
& "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\MSBuild.exe" `
  tsip_winui\tsip_winui.vcxproj /p:Configuration=Debug /p:Platform=x64 /p:PreferredToolArchitecture=x64 /v:minimal

# Build Release|x64 -> tsip_winui\build_winui\Release\x64\tsip_winui.exe
& "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\MSBuild.exe" `
  tsip_winui\tsip_winui.vcxproj /p:Configuration=Release /p:Platform=x64 /p:PreferredToolArchitecture=x64 /v:minimal
```

### Step 4: Launch
```powershell
.\tsip_winui\build_winui\Release\x64\tsip_winui.exe
```
Optional startup theme flag for testing/screenshots: `--theme light`, `--theme dark`, or `--theme auto`.

---

## 5. Finished Interface Screenshots

### Dark Theme
![tSIP Softphone WinUI 3 Dark Theme](screenshots/tsip_winui_dark.png)

### Light Theme
![tSIP Softphone WinUI 3 Light Theme](screenshots/tsip_winui_light.png)
