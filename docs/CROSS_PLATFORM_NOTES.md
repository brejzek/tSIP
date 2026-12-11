# Cross-Platform Portability Review (`tsip_core`)

**Target Platforms:**
- **Windows:** WinUI 3 (C++/WinRT)
- **iOS (First Mobile Platform):** SwiftUI (Swift C interop / XCFramework)
- **Android (Second Mobile Platform):** Kotlin / Jetpack Compose (JNI / NDK)

---

## 1. Review of Existing Milestone 1 Work

### What Is Already Portable
- **`tsip_core/include/tsip_core.h`:**
  - Pure C ABI (`extern "C"`), versioned (`TSIP_CORE_API_VERSION`), using only fixed-width `<stdint.h>` types, opaque `tsip_core_t*`, plain C structs/enums, and a single `tsip_event_callback_t` function pointer.
  - **Zero Windows types** (`HWND`, `HANDLE`, `DWORD`, `wchar_t`, etc.). Directly consumable from C++/WinRT (Windows), Swift C bridging headers / modulemaps (iOS), and thin JNI wrappers (Android).
- **`tsip_core/src/tsip_core.cpp`:**
  - Pure standard C++17 (`std::thread`, `std::mutex`, `std::atomic`, `std::string`, `std::vector`, `std::map`) + `re`/`baresip` C APIs.
  - **Zero Win32 API calls.** Uses `re`'s `mqueue` (`mqueue_alloc` / `mqueue_push`) to wake the `re_main()` event loop asynchronously from any caller thread.

### Conflicts Identified & Corrective Changes Applied
1. **Unconditional Win32 `re` Sources & Libraries in `CMakeLists.txt`:**
   - *Conflict:* `CMakeLists.txt` previously listed `re/src/*/win32/*`, `WIN32`, and `ws2_32 iphlpapi winmm` unconditionally.
   - *Fix Applied:* Gated Win32 `re` sources (`win32_lock.c`, `thread_win32.c`, `pipe.c`, `wif.c`, `srv.c`, `dll.c`), `WIN32` compile definition, and Winsock/WinMM libraries under `if(WIN32) ... else() ... endif()` with POSIX equivalents (`rwlock.c`, `posix.c`, `pipe.c`, `pif.c`, `dl.c`, `pton.c`). *(Note: Only the Windows x64 path has been compiled and tested so far; iOS/Android CMake toolchains are not yet tested).*
2. **MSVC `inet_pton` & Recorder Stubs in `re_msvc_compat.c`:**
   - *Conflict:* `re_msvc_compat.c` included `<winsock2.h>` / `<ws2tcpip.h>` unconditionally and also hosted the `baresip_recorder_st_from_enc/dec` stubs.
   - *Fix Applied:* Guarded `re_msvc_compat.c` with `#ifdef _WIN32` (and only included in `TSIP_CORE_SOURCES` when `WIN32` is true), and moved the portable recorder stubs into `tsip_core_static.c`.

---

## 2. Platform Abstraction Boundaries (Future Milestones)

To keep `tsip_core` clean across Windows, iOS, and Android, platform-specific concerns stay outside the core or behind `baresip` module/config boundaries:

1. **Audio Backend:**
   - `tsip_core` selects audio modules via `baresip` `conf_config()->audio` (currently `nullaudio` for M1).
   - Platform targets will link their native `baresip` audio module: **WASAPI** (Windows), **AudioUnit** (iOS), **OpenSL ES / Oboe** (Android), exposed via optional `audio_src_mod` / `audio_play_mod` fields in `tsip_core_config_t` when audio is enabled.
2. **Networking, Background Lifecycle & Push (Mobile):**
   - Desktop keeps `re_main()` running continuously.
   - iOS (CallKit + PushKit/VoIP push) and Android (ConnectionService + Foreground Service / FCM) require OS-driven suspend/resume, network-change (`uag_reset_transp`), and incoming-call wakeups; these belong in the Swift/Kotlin app shell calling `tsip_core` lifecycle/registration APIs, not inside `tsip_core`.
3. **Credentials & Config Storage:**
   - `tsip_core` receives account credentials in memory via `tsip_account_config_t` and never touches disk or OS keychains.
   - Each frontend stores secrets natively: Windows Credential Manager / DPAPI (WinUI 3), Keychain (iOS), EncryptedSharedPreferences / Keystore (Android).
4. **TLS / Crypto (OpenSSL 1.1 EOL):**
   - The in-tree `openssl/` is OpenSSL 1.1 (EOL). Cross-platform builds (especially iOS/Android) should link **OpenSSL 3.x LTS** (or BoringSSL/mbedTLS if migrating to upstream `baresip`).

---

## 3. In-Tree Legacy `re`/`baresip` vs. Upstream Maintained `baresip`

- **Current Status:** The in-tree `re`/`rem`/`baresip` snapshot compiles cleanly on Windows x64 MSVC 19.44 and already includes tSIP's custom `dialog_info` module (`baresip/modules/dialog_info/`), preserving FreePBX BLF compatibility.
- **Risk for iOS / Android:** The in-tree `re`/`baresip` snapshot is an older Creytiv fork patched for Borland `bcc32` and Win32; it lacks modern upstream CMake support, Apple `audiounit` / Android `oboe` fixes, modern OpenSSL 3.x support, and IPv6/NAT64 improvements required by App Store / Play Store.
- **Recommendation:** Keep the in-tree `re`/`rem`/`baresip` for Milestone 1 & Windows bring-up so we don't rewrite working SIP/BLF logic. When starting iOS/Android in a later milestone, evaluate compiling the in-tree `re`/`baresip` with the Android NDK / Xcode CMake toolchain first; if legacy POSIX/mobile gaps prove impractical, swap the `baresip_core` backend behind `tsip_core.h` to **upstream maintained `re` + `baresip`** and port `baresip/modules/dialog_info/` onto it—the `tsip_core.h` C ABI remains unchanged.
