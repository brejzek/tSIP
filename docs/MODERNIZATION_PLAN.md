# tSIP Modernization Plan & Architecture Recommendation

## 1. Evaluation of Architecture Options

### Option A: Modernize the Existing VCL UI Framework in Place
- **Description:** Keep the Borland VCL architecture (`TfrmMain`, `TProgrammableButton`, `TfrmButtonContainer`) and attempt to add Windows 11 styling, dark mode, and responsive layouts.
- **Development Effort:** Low initially, but hits a hard wall for dark mode, Per-Monitor DPI v2, and responsive layouts in BDS 2006 VCL.
- **Compatibility & Maintainability:** **Poor.** Turbo C++ Explorer 2006 is a 20-year-old, 32-bit-only, discontinued IDE/compiler. Upgrading to modern Embarcadero RAD Studio C++Builder requires a **paid commercial license**, which violates Requirement 9.
- **Performance:** Lightweight, but 32-bit only and lacks hardware-accelerated modern rendering.
- **Licensing:** Violates Requirement 9 if upgrading to modern C++Builder; stuck on unsupported legacy binary if staying on BDS 2006.
- **Risk to SIP Engine:** Low (no engine changes), but project remains unmaintainable.
- **Verdict:** **Rejected.**

---

### Option B: Migrate UI to Qt 6 + Reuse Existing SIP Engine
- **Description:** Port `re`, `rem`, `baresip`, and `tSIP/ua/` to MSVC + CMake (removing VCL types from the UA layer), then build a new UI in Qt 6 (Widgets or Qt Quick/QML).
- **Development Effort:** High. Requires both (1) decoupling `tSIP/ua` from VCL and porting the C/C++ build to MSVC/CMake, and (2) building a new Qt 6 UI + custom Windows 11 QSS/Fluent theming.
- **Compatibility & Maintainability:** **Good.** MSVC + CMake + Qt 6 is actively maintained and 64-bit capable.
- **Performance:** Good, though Qt 6 runtime adds ~40–80 MB of DLLs (`Qt6Core`, `Qt6Gui`, `Qt6Widgets`/`Qml`) and higher baseline memory than pure Win32/WinUI.
- **Licensing:** **LGPL v3 / GPL v3** (for Qt 6 Open Source). Requires dynamic linking and LGPL compliance (no static linking without commercial Qt license).
- **Risk to SIP Engine:** Medium during the MSVC/CMake port of `re`/`rem`/`baresip`; low once `tsip_core` is isolated behind `ControlQueue`/`CallbackQueue`.
- **Verdict:** **Viable runner-up**, especially if cross-platform were ever needed, but introduces LGPL v3 obligations and non-native Windows 11 theming work.

---

### Option C: Decoupled `tsip_core` Engine + New Modern Native Windows Frontend (Recommended)
- **Description:**
  1. **Core Extraction:** Strip VCL dependencies (`<vcl.h>`, `AnsiString`, `TThread`, `<mem.h>`) from `tSIP/ua/`, `UaConf`, `ButtonConf`, and `Settings` into a clean, pure standard C++ (`std::string`, `std::thread`, `std::mutex`) static library (`tsip_core.lib`) built with **CMake + MSVC (Visual Studio 2022, x64/x86)** alongside `re`, `rem`, `baresip`, and audio/codec libraries.
  2. **New Frontend:** Build a modern Windows 11-native UI around `tsip_core` using **WinUI 3 (Windows App SDK, MIT License)** — or alternatively **Win32 + Direct2D/DWrite** if minimal binary size is prioritized over XAML productivity.
- **Development Effort:** High (comparable to Option B, since both require the MSVC/CMake + VCL-decoupling step), but UI development in WinUI 3 XAML for Windows 11 Fluent Design, Light/Dark themes, and responsive `Grid`/`SplitView` layouts is faster and requires zero custom theme-emulation code.
- **Compatibility & Maintainability:** **Excellent.** Standard CMake + MSVC 2022 + Windows App SDK (WinUI 3) is Microsoft's primary actively maintained Windows desktop stack.
- **Performance:** Native C++/WinRT execution, hardware-accelerated composition, fast startup, no Chromium/WebView2/Electron overhead.
- **Licensing:** **100% Permissive.** Windows App SDK / WinUI 3 is MIT-licensed; `tsip_core` + `re`/`rem`/`baresip` remain BSD 3-Clause / Apache 2.0 / MIT. Zero LGPL or commercial licensing requirements.
- **Risk to SIP Engine:** Low-to-Medium. Because `re`/`rem`/`baresip` and `tSIP/ua` already communicate exclusively via `ControlQueue` and `CallbackQueue`, keeping that exact message-passing boundary preserves FreePBX SIP registration, `dialog-info` BLF, and `REFER`/`Replaces` transfer behavior without rewriting the SIP stack.
- **Verdict:** **Recommended.**

---

## 2. Recommended Phased Development Plan

### Phase 1: Repository Analysis & Architecture (Current Phase — Complete)
- Document current architecture, build requirements, feature matrix, and modernization plan.
- **Gate:** User approval of architecture and Milestone 1 scope.

### Phase 2 (Milestone 1): Build System Migration & VCL-Free `tsip_core` Proof of Concept
- Create a **CMake + MSVC (Visual Studio 2022)** build for the core C/C++ stack:
  - `re`, `rem`, `baresip` (including `dialog_info`, `wasapi`, `portaudio`, `opus`, `g711`, `g722`, `speex`, `gsm`, `webrtc_aec`, `srtp`).
  - `jsoncpp`, `portaudio`, `opus`, `speex`, `gsm`, `g722`, `webrtc`.
  - Upgrade or link modern **OpenSSL 3.x** (replacing EOL OpenSSL 1.1).
- Decouple `tSIP/ua/` from VCL:
  - Replace `AnsiString` with `std::string` in `ControlQueue`, `Callback`, `CallbackQueue`, `UaMain`, `Settings`.
  - Replace VCL `TThread` in `UaMain` with `std::thread`.
  - Replace `<mem.h>` with `<cstring>`.
- Build a minimal headless CLI/console test harness (`tsip_core_smoke`) that registers to a SIP/FreePBX server, subscribes to a BLF extension, logs `DLG_INFO_STATE`, and tests call/transfer commands.

### Phase 3: Modern Windows 11 UI Shell (MVP)
- Create the WinUI 3 (C++/WinRT) desktop application linking `tsip_core`:
  - **Main Window:** Resizable, responsive split layout showing **Call Controls + Dialpad** alongside the **BLF Extension Grid** simultaneously.
  - **Theming:** Automatic Windows 11 Light/Dark theme + manual toggle, Fluent/Mica styling.
  - **Live BLF Grid:** Visual status badges for Available (`DIALOG_INFO_TERMINATED`), Busy (`DIALOG_INFO_CONFIRMED`), Ringing (`DIALOG_INFO_EARLY`), and Unavailable (`DIALOG_INFO_UNKNOWN`), plus remote caller/callee identity.
  - **Click-to-Call & Transfers:**
    - Idle click -> dial extension (with per-state overrides such as directed pickup).
    - In-call -> explicit 1-click **Blind Transfer** (`UA->Transfer`) and **Attended Transfer** flow (Hold + Consult Call -> Complete Transfer via `UA->TransferReplace`).
  - **Settings & BLF Configuration:** Clean settings UI for SIP account(s), audio devices (WASAPI/PortAudio), and adding/editing/reordering BLF extensions, backed by JSON config.

### Phase 4: Feature Parity & Polish
- System tray icon + incoming call toast/popup notifier.
- Call History and Contacts (with CSV/XML import).
- Call recording, MWI indicator, global hotkeys, `sip:`/`tel:` URI handling.
- Automated unit/integration tests for JSON config, URI parsing, and `ControlQueue`/`CallbackQueue` state transitions.

---

## 3. Technical Blockers, Unsupported Assumptions & Unverified Functionality

1. **Legacy Compiler Unavailable in Current Environment:**
   - Borland BDS 4.0 / Turbo C++ Explorer 2006 is not installed on this machine, so the existing `.bdsgroup` build has **not** been compiled or verified.
2. **MSVC Compatibility of Embedded C/C++ Libraries:**
   - The in-tree `re`, `rem`, `baresip`, `webrtc`, and `zrtpcpp` sources were patched/configured for `bcc32` (`win32-tc`, `turbo_cpp_stdint_fix`, `bccsdk`). Compiling them under MSVC 2022 may require minor preprocessor/header adjustments (e.g., `snprintf`, `inline`, Winsock headers, `stdint.h`).
3. **OpenSSL 1.1 EOL:**
   - `tSIP/_dist/` ships `libcrypto-1_1.dll` / `libssl-1_1.dll` (EOL). Compatibility of `re` TLS code with OpenSSL 3.x is not yet verified.
4. **Live FreePBX Verification:**
   - SIP registration, `application/dialog-info+xml` BLF `NOTIFY` parsing, and `REFER` / `REFER Replaces` transfers against a live FreePBX/Asterisk PJSIP instance have **not** been tested yet in this session.
5. **WinUI 3 / Windows App SDK Availability:**
   - Visual Studio 2022 is installed, but whether the Windows App SDK / C++/WinRT workload is installed has not yet been verified.
