# Milestone 1 Results: SIP Core Feasibility & Validation

**Status:** **Complete (Core Criteria Met — Live SIP Registration & Clean Shutdown Verified; BLF/Calls/Transfers Tested Offline / Ready for Live Verification)**

---

## 1. Feature & Verification Matrix

| Category | Item | Status |
|---|---|---|
| **Implemented Features** | Versioned C ABI (`tsip_core.h`, `TSIP_CORE_API_VERSION = 1`), async `mqueue` command dispatch, `TSIP_EVENT_*` callbacks | Implemented (`tsip_core.cpp`, `tsip_core.h`) |
| | SIP account config (UDP/TCP, port, optional outbound proxy, optional auth user, `Authorization:` log redaction) | Implemented |
| | SIP registration (`ua_alloc` / `ua_reregister` / `ua_unregister`), transport reset (`uag_reset_transp`) | Implemented |
| | BLF subscription & `dialog-info+xml` parsing (`baresip/modules/dialog_info`), multi-dialog state priority (`EARLY > CONFIRMED > TERMINATED > UNKNOWN`) | Implemented |
| | Outbound dial, answer, hangup, hold/resume, blind transfer (`REFER`), attended transfer (`REFER Replaces`) | Implemented (calls real `baresip` APIs) |
| | Secure interactive console harness (`--smoke`, masked password prompt, `--pass` blocked) & automated CTest suite | Implemented (`tsip_core_test`, `tsip_core_unit_tests`) |
| **Verified Features** | VCL-free x64 MSVC 19.44 build (`re`, `rem`, `baresip_core`, `tsip_core`, `tsip_core_test`, `tsip_core_unit_tests`) | **Verified** (`cmake --build build_m1 --config Debug`) |
| | Startup/shutdown smoke test (`--smoke`) | **Verified** (`ctest` #1: Passed in 0.07s) |
| | API argument validation, invalid `bind_addr` handling, 3x repeated start/stop cycles | **Verified** (`tsip_core_unit_tests`) |
| | Live SIP registration (`401 Unauthorized` Digest challenge -> `Authorization: [REDACTED]` -> `200 OK` -> `TSIP_REG_REGISTER_OK`) | **Verified** (`gw1.bmrsystems.net:5060` UDP with `--bind 192.168.16.26:0`) |
| | Live SIP deregistration (`REGISTER expires=0` -> `200 OK`) & clean shutdown (`TSIP_APP_STOPPED`) | **Verified** (`quit` in `tsip_core_test.exe`) |
| | Local UDP loopback SIP `REGISTER` (`200 OK` / `403 Forbidden` / `unreg`) & `SUBSCRIBE`/`NOTIFY` `application/dialog-info+xml` (`IDLE`, `RINGING`, `BUSY`, `UNAVAILABLE`) | **Verified** (`tsip_core_unit_tests`) |
| **Untested Features** | Live PBX BLF `NOTIFY` interoperability, outbound/inbound calls, hold/resume, blind & attended transfers, network interruption recovery | **Untested Live** (ready via `tsip_core_test.exe --blf <ext>`) |
| | Two-way audio (WASAPI / PortAudio / Opus / G.722) | **Untested / Deferred to M2** (`nullaudio` only in M1) |
| **Known Limitations** | Single active `tsip_core_t*` instance per process (due to `re`/`baresip` global state) | Documented |
| | Multi-NIC / WSL virtual adapter selection: without `--bind`, `re` selected `172.26.96.1` (WSL) instead of `192.168.16.26` (Ethernet), causing `REGISTER` timeout; explicit `--bind` works around this until M2 adds default-route interface selection | Verified & Documented |
| | `TLS` transport disabled (`TSIP_TRANSPORT_TLS` returns `ENOTSUP` cleanly) until OpenSSL 1.1 is upgraded to OpenSSL 3.x | Documented |
| | `nullaudio` only in M1 (no microphone/speaker audio yet; calls establish signaling only) | Documented |
| | POSIX/iOS/Android `CMakeLists.txt` branches written for portability but not yet compiled on macOS/NDK | Documented |
| **Build Warnings** | `baresip.h(806)`: `C4180` qualifier applied to function type ignored; `re/src/fmt/print.c(331)`: `C4311` pointer truncation on x64; `re/src/thread/thread_win32.c(108)`: `C4312` `unsigned long` to `thrd_t` cast; `re` Borland `#pragma warn`/`#pragma link` (`C4068`) | Non-blocking; x64 casts should be audited before release |
| **Remaining Security Concerns** | Bundled OpenSSL 1.1 is EOL (kept disabled in M1; upgrade to OpenSSL 3.x LTS required before enabling TLS/SRTP) | Open |
| | `Authorization:` / `Proxy-Authorization:` headers are redacted in `on_re_dbg`, but full SIP trace logging should remain off by default in production | Mitigated |

---

## 2. Exact Build & Automated Test Results

### Build (Visual Studio 2022 BuildTools, MSVC 19.44, x64 Debug)
```powershell
& "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" -S . -B build_m1 -G "Visual Studio 17 2022" -A x64
& "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" --build build_m1 --config Debug -- /v:minimal /m:1
```
- **Result:** Exit code `0`.

### Offline Automated Test Suite (`ctest`)
```powershell
& "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe" --test-dir build_m1 -C Debug --output-on-failure
```
- **Result:** `100% tests passed, 0 tests failed out of 2` (`tsip_core_smoke` 0.07s, `tsip_core_unit_tests` 1.44s).

---

## 3. Live FreePBX Interactive Test Procedure (No Admin/SSH Required)

### Launch Interactive Setup
```powershell
.\build_m1\Debug\tsip_core_test.exe
```
Or pass non-sensitive parameters on the command line (password is **always** entered via hidden console prompt or `TSIP_TEST_PASSWORD`; `--pass` is rejected):
```powershell
.\build_m1\Debug\tsip_core_test.exe --server <freepbx-host> --port 5060 --transport udp --user <ext> --blf <other-ext>
```

### Interactive Verification Checklist
1. **Registration:** Confirm `[REG] acc=0 state=REGISTER_OK code=200` (or inspect `code` / `reason` if `REGISTER_FAIL`).
2. **BLF Monitoring:** Observe `[BLF] contact=0 state=AVAILABLE/IDLE`; place a call to/from `<other-ext>` on another phone and confirm `RINGING` -> `BUSY` -> `AVAILABLE/IDLE`.
3. **Outbound Call & Hold:** Run `dial <target_ext>`, note `uid`, confirm `OUTGOING` -> `RINGING` -> `ESTABLISHED`, then test `hold <uid>`, `unhold <uid>`, and `hangup <uid>`. *(Note: audio is `nullaudio` in M1).*
4. **Inbound Call:** Call your test extension from another phone, note `uid` from `[CALL] ... state=INCOMING`, run `answer <uid>`, then `hangup <uid>`.
5. **Blind Transfer:** Establish a call (`uid`), run `transfer <uid> <target_ext>`, confirm `CLOSED` after `REFER`.
6. **Attended Transfer:** Establish call `uid1`, `hold <uid1>`, `dial <target_ext>` (`uid2` becomes `ESTABLISHED`), run `attended <uid1> <uid2>`.
7. **Network Recovery:** Toggle Wi-Fi/Ethernet or change IP, run `reset-net`, confirm re-registration (`REGISTER_OK`).
8. **Clean Shutdown:** Type `quit` and confirm `[REG] acc=0 state=UNREGISTER_OK` and `[APP] state=4` (`TSIP_APP_STOPPED`).
