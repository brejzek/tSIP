# tSIP Build Requirements & Dependencies

## Current Toolchain (Legacy)

According to `README.md` and the root project files (`tSIP.bdsgroup`, `tSIP/tSIP.bdsproj`):

- **IDE / Compiler:** **Turbo C++ Explorer 2006** (free edition of **Borland Developer Studio 2006 / BDS 4.0**, `bcc32` Win32 compiler, `dcc32`, `ilink32`, `tasm32`).
- **Target Architecture:** 32-bit Windows (`win32` / `win32b` toolset). There is no 64-bit build configuration.
- **Project Files:** `tSIP.bdsgroup` orchestrates 16 Borland project files (`.bdsproj`), producing 15 static `.lib` targets and `tSIP.exe`:
  1. `re\mk\win32-tc\re.bdsproj` -> `re.lib`
  2. `rem\mk\win32-tc\rem.bdsproj` -> `rem.lib`
  3. `baresip\mk\win32-tc\baresip.bdsproj` -> `baresip.lib`
  4. `portaudio\build\bc\portaudio.bdsproj` -> `portaudio.lib`
  5. `speex\build\libspeex.bdsproj` -> `libspeex.lib`
  6. `g722\g722.bdsproj` -> `g722.lib`
  7. `gsm\build\gsm.bdsproj` -> `gsm.lib`
  8. `opus\libopus.bdsproj` -> `libopus.lib`
  9. `opusenc\win32-tc\libopusenc.bdsproj` -> `libopusenc.lib`
  10. `jsoncpp\jsoncpp.bdsproj` -> `jsoncpp.lib`
  11. `lua\turbo_cpp\lua_static.bdsproj` -> `lua_static.lib`
  12. `webrtc\webrtc_tc.bdsproj` -> `webrtc_tc.lib`
  13. `scintilla\scintilla.bdsproj` -> `scintilla.lib`
  14. `common\common.bdsproj` -> `common.lib`
  15. `zrtpcpp\build\zrtpcpp.bdsproj` -> `zrtpcpp.lib`
  16. `tSIP\tSIP.bdsproj` -> `tSIP.exe`
- **Build Helpers:** `run_bds.bat` / `run_bds_x64.bat` (workarounds for `EditorLineEnds.ttr` lock issues when launching `C:\Program Files (x86)\Borland\BDS\4.0\Bin\bds.exe`).

---

## Can It Be Compiled Today With Modern Visual Studio / MSVC?

**Not as-is.**

1. **VCL Dependency:** All UI forms (`FormMain.cpp`, 25+ `Form*.cpp/.dfm` files), `TProgrammableButton`, and even the UA thread/queue wrappers (`UaMain.cpp`, `ControlQueue.h`, `Callback.h`, `Settings.h`) depend on Borland VCL/RTL headers (`<vcl.h>`, `<System.hpp>`, `<Classes.hpp>`, `<Controls.hpp>`, `<Forms.hpp>`, `AnsiString`, `__closure`, `TThread`, `TPanel`). MSVC does not ship VCL.
2. **Borland-Specific C++ Extensions & Headers:**
   - `#pragma hdrstop`, `#pragma package(smart_init)`, `#pragma link "..."`
   - `__closure` event delegates and `__fastcall` / `PACKAGE` macros
   - Legacy Borland headers such as `<mem.h>` (e.g., in `UaConf.h`, `ButtonConf.h`) and `inttypes/inttypes.h` / `tSIP/build-tools/turbo_cpp_stdint_fix`.
3. **No Top-Level CMake / MSBuild Solution:** Only `opus\win32\VS2015\opus.sln` and `baresip\modules\sdl\CMakeLists.txt` exist; there is no CMake or `.sln`/`.vcxproj` for `re`, `rem`, `baresip`, or `tSIP`.
4. **Current Machine Environment Check:**
   - **Installed:** Visual Studio 2022 and Visual Studio 18 (`C:\Program Files\Microsoft Visual Studio\2022` and `18`).
   - **Not Installed:** Borland BDS 4.0 / Turbo C++ Explorer 2006 (`bds.exe` / `bcc32` not present). Therefore, the legacy `.bdsgroup` build **cannot be compiled or verified** in this environment without installing BDS 2006 or migrating the build system.

---

## Third-Party Dependencies & Licensing

All core audio/SIP dependencies are permissively licensed or Apache 2.0 / LGPL-compatible (no paid or commercial licenses required):

| Component | Purpose | Location | License (per `tSIP/_doc/licenses.txt` & `LICENSE`) |
|---|---|---|---|
| **tSIP** | Application & custom modules | `tSIP/` | BSD 3-Clause |
| **re / rem / baresip** | SIP stack, media framework, UA | `re/`, `rem/`, `baresip/` | BSD 3-Clause |
| **OpenSSL (1.1)** | TLS, SRTP key exchange, crypto (`libcrypto-1_1.dll`, `libssl-1_1.dll`) | `openssl/` | Apache License 2.0 |
| **PortAudio** | Cross-platform audio I/O | `portaudio/` | MIT-style (PortAudio License) |
| **WASAPI module** | Native Windows audio I/O | `baresip/modules/wasapi/` | BSD 3-Clause |
| **Opus / opusenc** | Opus codec & Ogg/Opus recording | `opus/`, `opusenc/` | BSD 3-Clause + royalty-free patent grants |
| **Speex** | Speex codec, resampling, AEC | `speex/` | BSD 3-Clause |
| **GSM 6.10** | GSM audio codec | `gsm/` | Permissive (TU Berlin) |
| **G.722 / G.726** | Wideband/narrowband codecs | `g722/`, `baresip/modules/g726_32/` | Public Domain (Steve Underwood) / Sun |
| **WebRTC (AEC)** | Acoustic echo cancellation | `webrtc/` | BSD 3-Clause |
| **ZRTPCPP** | ZRTP media encryption | `zrtpcpp/` | Apache 2.0 (incl. `bnlib` Apache 2.0 exception when combined with ZRTPCPP) |
| **JsonCpp** | JSON config parsing/serialization | `jsoncpp/` | Public Domain / MIT |
| **sxmlc** | XML parser for `dialog-info+xml` | `baresip/` / `re` | BSD 3-Clause |
| **Lua** | Embedded scripting engine | `lua/` | MIT |
| **Scintilla** | Script editor control | `scintilla/` | Permissive (Scintilla License) |
| **FFmpeg / SDL2 / OpenH264** *(optional, `USE_VIDEO`)* | Video calls (disabled by default in essential builds) | `ffmpeg/`, `sdl2/` | LGPL v3 (FFmpeg), zlib (SDL2), BSD + Cisco Patent License (OpenH264) |

> **Security Note:** The bundled OpenSSL is **1.1** (`libcrypto-1_1.dll` / `libssl-1_1.dll`), which reached End-of-Life in September 2023. Upgrading to OpenSSL 3.x LTS should be planned during toolchain modernization.

---

## Automated Tests & CI Workflows

- **CI Workflows:** None. There is no `.github/workflows/` or CI configuration in the repository.
- **Automated Tests:** Minimal. Only `tSIP/SelfTests.cpp` exists, which runs `TestExtractNumberFromUri()` in `_DEBUG` builds only and logs the result to the application log. There are no unit test suites for SIP registration, BLF parsing, or call transfers.

---

## Modern CMake / MSVC Build (Milestone 1 — `tsip_core` x64)

A parallel, VCL-free CMake build is at the repository root (`CMakeLists.txt`) targeting **Visual Studio 2022 (MSVC x64)** without modifying the legacy `.bdsgroup` files:

- **Targets:** `g722.lib`, `re.lib`, `rem.lib`, `baresip_core.lib`, `tsip_core.lib`, `tsip_core_test.exe`, and `tsip_core_unit_tests.exe`.
- **Configure & Build (`Debug` and `Release`):**
  ```powershell
  cmake -S . -B build_m1 -G "Visual Studio 17 2022" -A x64
  cmake --build build_m1 --config Debug -- /v:minimal /m:1
  cmake --build build_m1 --config Release -- /v:minimal /m:1
  ```
- **Automated Tests:**
  ```powershell
  ctest --test-dir build_m1 -C Debug --output-on-failure
  ```

---

## Modern WinUI 3 Desktop Build (Milestone 2 — `tsip_winui` x64)

- **Project:** `tsip_winui\tsip_winui.vcxproj` (unpackaged self-contained WinUI 3 / C++17 / C++/WinRT).
- **SDK & Packages:** Windows SDK `10.0.26100.0` (min `10.0.17763.0`), `Microsoft.Windows.CppWinRT` `2.0.240405.15`, `Microsoft.WindowsAppSDK` `1.6.250205002`.
- **Prerequisite:** Build `build_m1` (`Debug` and/or `Release`) first so `tsip_core.lib` and `baresip_core.lib` exist.
- **Build & Launch:**
  ```powershell
  msbuild tsip_winui\tsip_winui.vcxproj /t:Restore
  msbuild tsip_winui\tsip_winui.vcxproj /p:Configuration=Release /p:Platform=x64 /p:PreferredToolArchitecture=x64 /v:minimal
  .\tsip_winui\build_winui\Release\x64\tsip_winui.exe
  ```

---

## Legacy Build Instructions (Reference)

1. Install **Turbo C++ Explorer 2006** (or Borland Developer Studio 2006) at `C:\Program Files (x86)\Borland\BDS\4.0\`.
2. Launch the IDE via `run_bds_x64.bat` (on 64-bit Windows) or `run_bds.bat`.
3. Open `tSIP.bdsgroup` (or `tSIP_essential.bdsgroup` to build without optional extras).
4. Select `Release Build` or `Debug Build` and build all projects in dependency order (`re.lib` -> `rem.lib` -> `baresip.lib` -> codecs/libs -> `tSIP.exe`).
5. Runtime files in `tSIP/_dist/` (`libcrypto-1_1.dll`, `libssl-1_1.dll`, `vcruntime140.dll`, `*.wav`, `certificates/`, `img/`) must be alongside `tSIP.exe`.
