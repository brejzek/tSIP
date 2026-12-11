# tSIP Modernization — Build and Runtime Audit

**Scope:** Milestone 1 (`tsip_core`, `build_m1`) and Milestone 2 (`tsip_winui`, `build_winui`) as of `2026-11-19`.

---

## 1. Runtime Dependency List (`tsip_winui.exe`)

Inspected via `dumpbin /dependents` on `tsip_winui\build_winui\Release\x64\tsip_winui.exe` (`952,320` bytes) and `Debug\x64\tsip_winui.exe`, plus directory inspection of `tsip_winui\build_winui\Release\x64\`.

### Direct PE Import Dependencies (`Release|x64`)
- **Windows OS System DLLs:** `KERNEL32.dll`, `USER32.dll`, `WS2_32.dll` (Winsock2), `IPHLPAPI.DLL` (IP Helper), `WINMM.dll` (`waveInGetNumDevs` / timers), `ole32.dll` (COM/WASAPI), `OLEAUT32.dll`, `api-ms-win-core-winrt-l1-1-0.dll`, `api-ms-win-core-winrt-error-l1-1-1.dll`.
- **Microsoft VC++ Runtime (`/MD` dynamic):** `MSVCP140.dll`, `VCRUNTIME140.dll`, `VCRUNTIME140_1.dll`, plus Universal CRT `api-ms-win-crt-*.dll` (`Debug|x64` links `MSVCP140D.dll`, `VCRUNTIME140D.dll`, `VCRUNTIME140_1D.dll`, `ucrtbased.dll`).
  - *Note:* The VC++ runtime DLLs are **not** bundled in `build_winui\Release\x64\`; target machines require the **Microsoft Visual C++ 2015–2022 Redistributable (x64)** (or app-local VC++ deployment).

### Bundled Self-Contained Windows App SDK DLLs (34 DLLs in `Release\x64\`)
Because `tsip_winui.vcxproj` sets `<WindowsPackageType>None</WindowsPackageType>` and `<WindowsAppSDKSelfContained>true</WindowsAppSDKSelfContained>`, Windows App SDK **`1.6.250205002`** (with C++/WinRT `2.0.240405.15`) is deployed app-locally alongside `tsip_winui.exe`:
- Core runtime & bootstrap: `Microsoft.WindowsAppRuntime.dll`, `Microsoft.WindowsAppRuntime.Bootstrap.dll`, `Microsoft.WindowsAppRuntime.Insights.Resource.dll`, `Microsoft.Internal.FrameworkUdk.dll`, `WindowsAppRuntime.DeploymentExtensions.OneCore.dll`, `WindowsAppSdk.AppxDeploymentExtensions.Desktop*.dll`.
- WinUI 3 / XAML / Composition: `Microsoft.ui.xaml.dll`, `Microsoft.UI.Xaml.Controls.dll`, `Microsoft.UI.Xaml.Internal.dll`, `Microsoft.UI.Xaml.Phone.dll`, `Microsoft.ui.xaml.resources.{19h1,common}.dll`, `Microsoft.UI.dll`, `Microsoft.UI.Input.dll`, `Microsoft.UI.Windowing.dll`, `Microsoft.UI.Windowing.Core.dll`, `Microsoft.UI.Composition.OSSupport.dll`, `Microsoft.Graphics.Display.dll`, `Microsoft.InputStateManager.dll`, `Microsoft.DirectManipulation.dll`, `CoreMessagingXP.dll`, `dcompi.dll`, `dwmcorei.dll`, `DwmSceneI.dll`, `DWriteCore.dll`, `WinUIEdit.dll`, `wuceffectsi.dll`, `marshal.dll`, `MRM.dll`.
- Other SDK components: `Microsoft.Web.WebView2.Core.dll`, `Microsoft.Windows.ApplicationModel.Resources.dll`, `Microsoft.Windows.Widgets.dll`, `PushNotificationsLongRunningTask.ProxyStub.dll`, plus `.winmd` / `.pri` and locale folders (`af-ZA`..`zh-TW`).

### Legacy OpenSSL 1.1 Check
- **None linked, loaded, or required.** `dumpbin /dependents` and the `Release\x64` output directory contain zero `libcrypto*` or `libssl*` DLLs.
- `CMakeLists.txt` compiles `re` and `baresip_core` **without** `USE_OPENSSL` or `USE_TLS`, and `build_aor()` in `tsip_core.cpp` explicitly rejects `TSIP_TRANSPORT_TLS` with `ENOTSUP`.

### Windows App SDK Version Review
- **Current Version:** `Microsoft.WindowsAppSDK` `1.6.250205002` (1.6 servicing release), targeting Windows SDK `10.0.26100.0` (min `10.0.17763.0`).
- **Recommendation:** **No immediate upgrade is required for Milestone 2.** Windows App SDK 1.6 is a stable servicing release that provides everything currently used (`MicaBackdrop`, `ExtendsContentIntoTitleBar`, `AppWindowTitleBar`, `DispatcherQueue`, `ContentDialog`, Fluent controls). Upgrade to **1.7+** only when adopting newer APIs or aligning with Microsoft's latest support window prior to production distribution (note that `WindowsAppSDKSelfContained=true` also bundles `Microsoft.Web.WebView2.Core.dll` and `Microsoft.Windows.Widgets.dll` even though `tsip_winui` does not use them).

---

## 2. Audio Capability Matrix

Modules compiled and statically registered in `tsip_core/src/tsip_core_static.c` (`mod_table[]`) and `CMakeLists.txt`:

| Component | Compiled & Registered in `tsip_core` | Available to Calls | Runtime Verification Status | Notes |
|---|---|---|---|---|
| **WASAPI (`wasapi`)** | Yes (`#ifdef _WIN32`, `exports_wasapi`) | **RX Yes / TX Conditional** | **Verified Live** (RX playback) | `tsip_core.cpp` checks `waveInGetNumDevs()`; when `0` active capture devices exist, TX falls back to `nullaudio` while RX uses `wasapi` (`8000 Hz, 1ch, 16-bit`). Hardware mic TX via `wasapi` is compiled & wired when `waveInGetNumDevs() > 0`, not yet live-verified with a physical mic. |
| **NullAudio (`nullaudio`)** | Yes (`exports_nullaudio`) | Yes (fallback / test) | **Verified Live** (TX fallback) & CTest | Used automatically for TX when no active Windows capture device exists, and in `tsip_core_unit_tests`. |
| **G.711 (`g711`: PCMU/PCMA)** | Yes (`exports_g711`) | **Yes** | **Verified Live** | Verified end-to-end (`PCMU 8000Hz 1ch` TX/RX pipelines) against FreeSWITCH (`gw1.bmrsystems.net`) and FreePBX (`192.168.16.10`). |
| **G.722 (`g722`)** | Yes (`exports_g722`, `g722.lib`) | **Yes** | Compiled & registered; **not yet live-verified** | Static library `g722` and `baresip/modules/g722/g722.c` are linked; needs a wideband G.722 call test. |
| **PortAudio (`portaudio`)** | **No** | **No** | Not compiled | Present in `portaudio/` and `baresip/modules/portaudio/`, excluded from `CMakeLists.txt` and `mod_table[]` (replaced by native `wasapi` on Windows). |
| **Opus (`opus`)** | **No** | **No** | Not compiled | Present in `opus/` and `baresip/modules/opus/`, excluded from `CMakeLists.txt` and `mod_table[]`. |
| **Audio Device Selection** | **No** | Default endpoints only | Not implemented | `tsip_core_config_t` selects module name (`wasapi`/`nullaudio`), not specific Windows endpoint IDs; UI has no mic/speaker dropdowns yet. |

---

## 3. SIP Feature Implementation Status

Audited in `tsip_core/src/tsip_core.cpp`, `baresip/src/{ua.c,call.c}`, `baresip/modules/{dialog_info,presence}`, `tsip_winui/SipCoreController.cpp`, and `tsip_winui/MainWindow.xaml.cpp`:

| Feature | Implementation Status | Verification Status | Findings / Gaps |
|---|---|---|---|
| **SIP Registration (`REGISTER`)** | Complete for UDP/TCP (`build_aor`, `ua_alloc`, `ua_reregister`, `ua_unregister`) | **Verified Live** (`200 OK` on FreeSWITCH & FreePBX) + CTest loopback | `TLS` (`TSIP_TRANSPORT_TLS`) returns `ENOTSUP`. Default `reg_expires` in WinUI is hardcoded to `60`s. |
| **BLF (`dialog-info` RFC 4235)** | Complete (`;dlginfo=p2p`, `dialog_info_subscriber.c`, `on_dialog_info`) | **Verified Live** (`202`/`200 OK` + `NOTIFY`) + CTest loopback | Real XML `dialog-info` parsing (`early`, `trying`, `confirmed`, `terminated`) and multi-dialog priority. No fabricated states. |
| **Presence (`presence` PIDF)** | Partial | Compiled only (**unused at runtime**) | `presence` module is loaded and `on_presence()` maps `PRESENCE_OPEN`/`BUSY`/`CLOSED`, but `tsip_core.cpp` only appends `;dlginfo=p2p` (not `;presence=p2p`) to `contact_add()`. Thus `TSIP_BLF_OFFLINE` is only reached locally on disconnect/reg-fail, not from server `NOTIFY`s. |
| **Outbound & Inbound Calls** | Complete (`tsip_core_dial`, `tsip_core_answer`, `tsip_core_hangup`) | Outbound **Verified Live**; Inbound banner/answer **compiled, not yet live-verified** | `ua_connect` passes `""` for `extra_hdr_lines` (avoiding `baresip` NULL bug). Incoming call banner + `FlashWindowEx` implemented in WinUI. |
| **Hold / Resume** | Complete (`tsip_core_hold` -> `call_hold`) | **Verified Live** (`Hold works` reported on FreePBX) | Toggles Hold/Resume cleanly on `TSIP_CALL_ESTABLISHED`. |
| **Mute / Unmute** | Complete (`tsip_core_mute` -> `call_audio` + `audio_mute`) | Argument validation unit-tested; **not yet live-verified** | Newly added in M2; needs live call verification with an active mic. |
| **In-Call DTMF** | Complete (`tsip_core_send_dtmf` -> `call_send_digit`) | Argument validation unit-tested; **not yet live-verified** | Sends RFC 2833 / SIP INFO via `call_send_digit` during `ESTABLISHED` or `PROGRESS`. |
| **Blind Transfer (`REFER`)** | Complete (`tsip_core_transfer_blind` -> `call_transfer`) | **Compiled, not yet live-verified** | Accessible via BLF in-call click (`Blind Transfer` mode) and Dialer `Transfer` dialog. |
| **Attended Transfer (`REFER Replaces`)** | Complete (`tsip_core_transfer_attended` -> `call_replace_transfer`) | **Compiled, not yet live-verified** | `OnCompleteTransferClick` passes `(m_current_call_uid, other_uid)` to `call_replace_transfer(call, source_call)`. Needs live PBX verification to confirm which leg stays active/replaced matches user expectation. |
| **Non-Blocking Lifecycle** | Complete (`SipCoreController`) | **Verified** (UI launches/closes cleanly; CTest 3x start/stop) | `ConnectAsync` / `DisconnectAsync` run on a dedicated background thread; UI thread is never blocked by `tsip_core_stop()` (up to 1.5s timeout). |

---

## 4. Security Findings

1. **No Transport or Media Encryption (High — Expected for M1/M2, Blocker for Production):**
   - SIP signaling is cleartext UDP/TCP (`TLS` disabled) and RTP media is unencrypted (`srtp` / `gzrtp` modules are not compiled). Must not be deployed over untrusted networks without TLS + SRTP.
2. **Legacy OpenSSL 1.1.x In-Tree (`openssl/`) (High if ever enabled):**
   - OpenSSL 1.1 reached EOL in September 2023. It is **not** linked in M1/M2, and must be replaced with OpenSSL 3.x LTS (or OS-native TLS) before enabling `USE_TLS` / `srtp`.
3. **In-Memory Session Password Only (Medium):**
   - `settings.json` (`%LOCALAPPDATA%\tSIP\settings.json`) stores zero secrets. However, `m_session_password` is held in plain `std::string` in process memory until exit; production should integrate **Windows Credential Manager** (`CredWriteW`/`CredReadW` / DPAPI) and zero memory on clear.
4. **SIP Trace Logging & Redaction (Low — Mitigated):**
   - `tsip_core.cpp` redacts `Authorization:` and `Proxy-Authorization:` headers (`[REDACTED]`), and `MainWindow.xaml.cpp` writes flushed logs to `%LOCALAPPDATA%\tSIP\tsip_winui.log`. For production, `cfg.log_sip = 1` should be disabled by default and gated behind an explicit diagnostics toggle.
5. **Unmaintained Upstream `re` / `baresip` / `sxmlc` Snapshot (Medium):**
   - The in-tree Creytiv `re`/`rem`/`baresip` + `sxmlc` snapshot is an older fork with MSVC x64 pointer-truncation warnings (`re/src/fmt/print.c(331)` `C4311`, `re/src/thread/thread_win32.c(108)` `C4312`). Audit or update before production exposure to untrusted SIP traffic.

---

## 5. Licensing Findings

### Components Linked / Distributed in `tsip_winui.exe` (`Release|x64`)
All currently compiled/linked/distributed components are permissive or standard Microsoft redistributables (no GPL/LGPL copyleft obligations triggered in the current build):

| Component | Usage in `tsip_winui.exe` | License |
|---|---|---|
| **tSIP & `tsip_core` / `tsip_winui`** | Application & core wrapper | **BSD 3-Clause** (`LICENSE`) |
| **`re`, `rem`, `baresip_core`** | SIP stack, media framework, UA, `wasapi`, `g711`, `g722`, `stun`, `presence`, `dialog_info` | **BSD 3-Clause** (`re/docs/COPYING`, `rem/docs/COPYING`, `tSIP/_doc/licenses.txt`) |
| **`sxmlc`** (in `re/src/sxmlc/`) | XML SAX parser for `dialog-info+xml` | **BSD 2-Clause** (`re/include/re_sxmlc.h`) |
| **`g722`** (`g722/`) | G.722 wideband codec | **Public Domain / permissive CMU** (`g722/g722_encode.c`) |
| **Microsoft Windows App SDK (`1.6.250205002`) & C++/WinRT (`2.0.240405.15`)** | Self-contained WinUI 3 runtime DLLs | **MIT / Microsoft Software License Terms** (NuGet) |
| **Microsoft VC++ Runtime** | Dynamically linked (`/MD`) | **Microsoft Visual C++ Redistributable License** |

### Repository Components **NOT** Compiled or Distributed in M1/M2
- `openssl/` (Apache 2.0), `portaudio/` (MIT-style), `opus/` (BSD 3-Clause + patent grant), `speex/` (BSD 3-Clause), `gsm/` (permissive TU Berlin), `zrtpcpp/` (Apache 2.0), `ffmpeg/` (**LGPL v3**), `sdl2/` (zlib), `tSIP/_dist_extra_video` OpenH264 (**Cisco Binary License**), `scintilla/`, `lua/`, `jsoncpp/`.
- Because `ffmpeg/` and `openh264` are excluded, no LGPL v3 or Cisco H.264 binary redistribution notices apply to `tsip_winui.exe`.

---

## 6. Mobile Portability Concerns (Future iOS & Android)

- **Clean C ABI (`tsip_core.h`):** Already 100% free of Windows types (`HWND`, `HANDLE`, `DWORD`, `wchar_t`) and directly usable from Swift (iOS) and JNI (Android).
- **Platform Guards in `tsip_core`:**
  - `tsip_core.cpp` properly guards `<winsock2.h>`, `<ws2tcpip.h>`, `<mmsystem.h>`, `waveInGetNumDevs()`, and `closesocket()` under `#ifdef _WIN32`, and `tsip_core_static.c` guards `exports_wasapi` under `#ifdef _WIN32`.
  - `CMakeLists.txt` includes POSIX `else()` branches for `re`, though **only Windows x64 has been compiled and tested**.
- **Gaps to Address Before Mobile Builds:**
  1. **Single Global Instance (`g_active_core` / `re` / `baresip` globals):** `tsip_core.cpp` relies on `g_active_core` for `on_re_print`, `on_re_dbg`, `on_dialog_info`, and `on_presence` because `baresip`'s `contact` callbacks do not pass a `user_data` pointer. Only one `tsip_core_t*` can exist per process.
  2. **Mobile Audio Backends:** `tsip_core_static.c` currently only registers `nullaudio` and `wasapi`. iOS will require `audiounit` and Android will require `opensles` or `oboe`.
  3. **Legacy `re`/`baresip` Fork Age:** The in-tree `re`/`baresip` snapshot was patched for Borland `bcc32` / Win32 and lacks modern Apple/NDK CMake fixes, IPv6/NAT64 handling required by Apple App Store, and OpenSSL 3.x TLS support.
  4. **Mobile Lifecycle & Push:** iOS CallKit/PushKit and Android ConnectionService/FCM wakeups must be driven by the native Swift/Kotlin app shells via `tsip_core_register` / `tsip_core_reset_transport` / `tsip_core_stop`.

---

## 7. Recommended Fixes in Priority Order

1. **[P0 — Security] Upgrade OpenSSL to 3.x LTS & Enable TLS + SRTP:** Replace/ignore in-tree OpenSSL 1.1, wire OpenSSL 3.x into `re` (`USE_TLS`) and `baresip_core` (`srtp`), and enable TLS in `tsip_winui` Settings.
2. **[P1 — Functional Verification] Live PBX Verification of Remaining Call Flows:** Test inbound call banner/answer, `Mute`, in-call `DTMF`, `Blind Transfer`, `Attended Transfer` (`call_replace_transfer` leg direction), `G.722`, and `wasapi` TX with an active microphone.
3. **[P1 — Audio UX & Codecs] Audio Device Selection + Opus:** Expose Windows audio input/output device enumeration/selection in `tsip_core` + Settings UI, and compile `opus/` + `baresip/modules/opus` in `CMakeLists.txt`.
4. **[P2 — Credentials & Logging] Windows Credential Manager + Opt-In SIP Trace:** Store SIP secrets via `CredWriteW`/`CredReadW` instead of session-only memory, and default `cfg.log_sip = 0` unless diagnostics are enabled.
5. **[P2 — Core Hygiene] Audit x64 Warnings & Production-Harden `re`:** Resolve `C4311`/`C4312` pointer/handle truncation warnings in `re/src/fmt/print.c` and `re/src/thread/thread_win32.c`, and disable `Presence` module loading (or add `;presence=p2p` support cleanly) so unused modules aren't initialized.
6. **[P3 — Mobile Readiness] Validate POSIX/NDK/Xcode Build of `tsip_core`:** Test compiling `tsip_core` on Android NDK / Xcode early to decide whether to patch the in-tree `re`/`baresip` or swap `baresip_core` to upstream `baresip` behind `tsip_core.h`.
