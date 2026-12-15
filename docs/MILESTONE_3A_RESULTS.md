# Milestone 3A — Real Audio and Calling Reliability Results

**Date:** `2026-11-19`  
**Overall Status:** **Partially Complete (Critical Bug-Fix Pass Verified Locally)** — Implementation, Milestone 3A critical bug fixes (Bug 1 BLF extension / `Refresh Devices` Settings crash; Bug 2 stuck call state & secondary hangup crash), `Debug|x64` and `Release|x64` builds, `4/4` CTest suites (incl. new BLF config & call termination/redial regressions), local UDP loopback integration & 25-cycle stress tests, and live `Release|x64` `tsip_winui.exe` UIA3 Settings dialog verification of Bug 1 are complete and passing. **Manual live FreePBX re-verification against `192.168.16.10` (confirming Bug 2 local hangup -> idle -> redial, live BLF `Save & Connect`, real hardware mic/speaker calls, USB hotplug, G.711/G.722, DTMF IVR, and blind/attended transfers) is pending user execution.**

> [!IMPORTANT]
> **Verification Tier Separation:** No automated test in this repository runs against a production PBX. Live FreePBX call-quality, physical microphone capture, and two-party hardware endpoint behaviors remain **Unverified Live** until tested manually against FreePBX (`192.168.16.10` / test extensions). All automated protocol checks in Section 2–6 were executed offline against the local UDP loopback `MockSipServer` (`127.0.0.1`).

---

## 1. Summary of Implemented Changes

### 1.1 Audio Investigation & Portable Core Hardening
- **Removed silent WinMM `nullaudio` fallback (`tsip_core/src/tsip_core.cpp`):** Removed `#include <mmsystem.h>` and `waveInGetNumDevs() == 0` auto-substitution. On `_WIN32`, `tsip_core` now defaults both TX (`audio_src_mod`) and RX (`audio_play_mod`) to `"wasapi"` unless explicitly overridden via `tsip_core_config_t` or `tsip_core_set_audio_devices()`. Receive-only mode (`"nullaudio"` TX) is now an explicit user opt-in in Settings.
- **Persistent endpoint IDs & default-device robustness (`baresip/modules/wasapi/wasapi.cpp`):**
  - Updated `wasapi_open_device()` to resolve `"id:<endpoint-id>"` UTF-8 endpoint identifiers via `IMMDeviceEnumerator::GetDevice()`, verify `DEVICE_STATE_ACTIVE`, and return `E_FAIL` (instead of silently falling back to another device) if the requested endpoint is missing/disabled/unplugged. Legacy friendly-name lookup remains intact for backward compatibility.
  - Updated `get_default()` to try `eCommunications`, then `eConsole`, then the first active endpoint for that flow.
- **Mid-call capture failure reporting & non-fatal audio open (`baresip/modules/wasapi/wasapi_src.cpp`, `baresip/src/audio.c`):**
  - `wasapi_src.cpp` retains `ausrc_error_h *errh`, emits an error once when `stream_poll()` fails mid-call (e.g., USB unplug / `AUDCLNT_E_DEVICE_INVALIDATED`), and emits recovery (`err=0`) upon reopen.
  - `baresip/src/audio.c` saves `rx->auplay_prm` / `tx->ausrc_prm` before device open (so mid-call `audio_set_player` / `audio_set_source` recovery works even if initial open fails), uses `tx->mod[0] ? tx->mod : a->cfg.src_mod`, starts playback and capture independently with `a->errh` error callbacks, and logs `audio_start()` failures as non-fatal during `audio_encoder_set()` / `audio_decoder_set()` so an unavailable microphone surfaces an error banner and allows in-call recovery instead of dropping the SIP dialog.
- **Portable Diagnostics & Codec Helpers (`baresip/include/baresip.h`, `baresip/src/audio.c`, `baresip/src/stream.c`, `tsip_core/include/tsip_core.h`, `tsip_core/src/tsip_core.cpp`):**
  - Added read-only helpers `audio_get_tx_aucodec_name()`, `audio_has_active_source()`, `audio_has_active_player()`, and `stream_laddr()`.
  - Bumped `TSIP_CORE_API_VERSION` to `2` (remaining 100% free of Windows types/headers), adding `tsip_core_set_audio_devices()`, `tsip_core_set_sip_trace()`, `tsip_core_request_call_diagnostics()`, `TSIP_EVENT_AUDIO_ERROR`, `TSIP_EVENT_TRANSFER_STATE` (`TSIP_TRANSFER_IN_PROGRESS` / `SUCCEEDED` / `FAILED`), `TSIP_EVENT_CALL_DIAGNOSTICS`, `blf.extension[64]`, and `audio_src_dev` / `audio_play_dev` fields.
  - Fixed `format_local_rtp_str()` in `tsip_core.cpp` so wildcard-bound RTP sockets (`0.0.0.0:<port>` from `stream_sock_alloc`) resolve via `net_laddr_af()` + bound RTP port instead of leaving `local_rtp` empty.

### 1.2 Native Windows Audio Management (`tsip_winui`)
- Added `tsip_winui/WindowsAudioManager.h` and `tsip_winui/WindowsAudioManager.cpp` outside `tsip_core`:
  - COM MMDevice enumeration across `eCapture` and `eRender` (`DEVICE_STATE_ACTIVE | DEVICE_STATE_DISABLED | DEVICE_STATE_UNPLUGGED`), recording `default_capture_id`, `default_render_id`, `eCommunications` / `eConsole` flags, and stable `id:<endpoint-id>` specifiers (`MakeCoreDeviceSpec`).
  - Real-time `IMMNotificationClient` hotplug and default-device monitoring marshaled onto the WinUI `DispatcherQueue` via weak-pointer guards.
- Integrated into `tsip_winui/MainWindow.xaml` and `MainWindow.xaml.cpp` (preserving existing Fluent UI layout):
  - Independent Microphone and Speaker dropdowns in Settings (including `Windows Default (...)`, per-endpoint entries, `[Unavailable]` markers for disconnected saved devices, and explicit `Receive-Only Mode (No Microphone / nullaudio TX)`), `Refresh Devices`, and `Apply Audio Now` (live switching without restarting).
  - Persistent settings `mic_id`, `mic_name`, `speaker_id`, `speaker_name`, `receive_only_mode`, and `verbose_sip_trace` in `%LOCALAPPDATA%\tSIP\settings.json`.
  - Collapsible `AudioAlertBanner` surfacing missing/disabled/unplugged/runtime capture/playback failures with `Retry Audio` and `Audio Settings` actions.
  - `RtpDiagText` inside `DiagExpander` polled every 2s during active calls showing TX/RX codec, local/remote RTP `ip:port`, packet counts, jitter-buffer loss, RTCP jitter, and Mic/Spk device health.

### 1.3 Call Handling, DTMF, Transfer & BLF Reliability
- **RFC 2833 DTMF key release (`tsip_core/src/tsip_core.cpp`):** Added 120ms `re` timer `dtmf_tmr` invoking `call_send_digit(c, 0)` so remote PBX DTMF detectors receive the RFC 2833 end-of-event packet.
- **Incoming call UID & map thread-safety (`tsip_core/src/tsip_core.cpp`):** Assigned UIDs via `call_set_uid` on `UA_EVENT_CALL_INCOMING`/`OUTGOING` and guarded `core->calls` with `calls_mutex`.
- **Transfer state confirmation (`baresip/src/call.c`, `baresip/src/ua.c`, `tsip_core.cpp`, `MainWindow.xaml.cpp`):**
  - Updated `sipsub_notify_handler` and `sipsub_close_handler` in `baresip/src/call.c` to emit `CALL_EVENT_TRANSFER_FAILED` on REFER error or `>= 300` sipfrag; updated `ua.c` to forward `str` reason text.
  - Mapped `CALL_EVENT_TRANSFER_FAILED` to `TSIP_TRANSFER_FAILED`, `REFER` send success to `TSIP_TRANSFER_IN_PROGRESS`, and `CALL_EVENT_CLOSED` with `"Call transfered"` to `TSIP_TRANSFER_SUCCEEDED`. Original call remains active on REFER failure.
  - Updated `OnCompleteTransferClick()` in `MainWindow.xaml.cpp` to deterministically pair the held leg and active leg for `tsip_core_transfer_attended()`.
- **BLF reliability (`baresip/modules/dialog_info/dialog_info_subscriber.c`, `tsip_core.cpp`, `MainWindow.xaml.cpp`):**
  - Malformed `dialog-info+xml` `NOTIFY` sets `ctx.dialog_data_cnt = 0` so the extension transitions cleanly to `TSIP_BLF_UNKNOWN`.
  - Resubscribes on `CMD_RESET_TRANSPORT` and on `UA_EVENT_REGISTER_OK` recovery after a prior `UA_EVENT_REGISTER_FAIL` (`had_reg_failure`), skipping unused `presence` module loading and flushing `contact_list()` + resetting `conf_config()` fields on startup.
  - `CMD_STOP` closes `dialog_info_subscriber` / `presence_subscriber` before `ua_stop_all(false)` for prompt unsubscribe during teardown.
  - `MainWindow.xaml.cpp` cross-checks `ev.data.blf.extension` against `m_blfs[contact_id].extension` to drop stale notifications after contact changes.

### 1.4 Logging, Diagnostics & Lifecycle Safety
- `log_sip` defaults to `0` (`false`), controllable at runtime via `VerboseSipTraceCheck` (`tsip_core_set_sip_trace`).
- `redact_sensitive_lines()` redacts `Authorization:`, `Proxy-Authorization:`, `password=`, and `secret=`.
- `SipCoreController` writes `%LOCALAPPDATA%\tSIP\tsip_winui.log` asynchronously on a dedicated writer thread (`m_log_thread` / `LogLoop`).
- `g_active_core` converted to `std::atomic<tsip_core *>` with `compare_exchange_strong` teardown cleanup and `print_handler_set(nullptr)` / `dbg_handler_set(nullptr, nullptr)` deregistration.

---

## 2. Detailed Audio Capability Matrix

### Root Cause Finding: Legacy WinMM (`waveInGetNumDevs()`) vs Windows MMDevice / WASAPI
- On the development host (`tsip_winui_audio_tests`), native MMDevice enumeration measured:
  - **Capture (`eCapture`):** `0` active, `1` disabled, `3` unplugged, `default=(none)`
  - **Render (`eRender`):** `3` active (`DELL S2725DS`, `DELL S2725DS -2` [Default], `Speakers (Realtek(R) Audio)`), `0` disabled, `5` unplugged, `default={0.0.0.00000000}.{48008706-2b0c-43ec-8fb7-f184bfacf70d}`
- Previously, legacy `wasapi` logged `[RE] wasapi: output entries: 4, input entries: 5` even when `0` microphones existed because `wasapi_enum_devices(false)` appends `"default"` + `"loopback:default"` + 3 `eRender` loopback entries to the input list, while `tsip_core.cpp` silently substituted `nullaudio` whenever `waveInGetNumDevs() == 0`.
- Replacing WinMM probing with `WindowsAudioManager` outside `tsip_core` accurately surfaces `0` active microphones + disabled/unplugged counts, prevents silent `nullaudio` TX substitution, and exposes explicit user selection of Capture/Render endpoints or Receive-Only mode.

| Capability | Compiled & Wired | Unit-Tested (`Mock` / API) | Locally Integration-Tested (`127.0.0.1` / Host COM) | Live FreePBX-Verified | Status / Notes |
|---|---|---|---|---|---|
| **MMDevice Enumeration (`WindowsAudioManager`)** | Yes | Yes (`MakeCoreDeviceSpec`) | **Yes** (`tsip_winui_audio_tests` Debug & Release) | Pending | Enumerates active/disabled/unplugged counts + `id:{...}` specs on this host. |
| **Persistent Device IDs (`id:<endpoint-id>`) in WASAPI** | Yes | N/A | **Yes** (`test_audio_failure_handling_and_nullaudio_opt_in`) | Pending | Invalid `id:...` returns error instead of falling back; active valid ID pending live mic test. |
| **Missing / Failed Mic Error Detection (`TSIP_EVENT_AUDIO_ERROR`)** | Yes | Yes | **Yes** (loopback call stays open; `tx_audio_active=0`, `err_code!=0`) | Pending | Verified call remains alive and alerts user when `wasapi` capture fails to open. |
| **Mid-Call Device Recovery / Switching (`tsip_core_set_audio_devices`)** | Yes | Yes | **Yes** (`wasapi` failure -> `nullaudio` recovery -> `tx_audio_active=1`) | Pending | Verified via `TSIP_EVENT_AUDIO_ERROR(err=0)` and `TSIP_EVENT_CALL_DIAGNOSTICS`; live USB mic switch pending. |
| **Explicit Opt-In Receive-Only Mode (`nullaudio` TX)** | Yes | Yes | **Yes** (Subcase B establishes clean call with zero audio errors) | Pending | Only activated when user explicitly picks `Receive-Only Mode` in Settings. |
| **USB Hotplug & Default Device Change Monitoring (`IMMNotificationClient`)** | Yes | Yes (`StartMonitoring`/`StopMonitoring` 5x) | Partial (callback registration tested; physical unplug pending) | Pending | Real USB plug/unplug mid-call requires manual hardware test on FreePBX. |
| **WASAPI Render (Speaker Playback)** | Yes | Compiled | Host endpoint enumeration verified | Prior M2 / **Pending re-verify in M3A** | M2 verified RX playback on FreePBX; M3A `id:<endpoint-id>` selection needs live re-test. |
| **WASAPI Capture (Hardware Mic TX)** | Yes | Compiled | **No active mic on dev host (`0` active)** | **No** | Requires test host with physical/USB microphone against FreePBX. |
| **G.711 (`PCMU` / `PCMA`)** | Yes | N/A | **Yes** (SDP negotiated `PCMU` in loopback diag) | Prior M2 (`PCMU`) / **Pending M3A re-verify** | Confirmed in `test_call_dtmf_hold_mute_diagnostics_and_transfer`. |
| **G.722 Wideband** | Yes | Compiled & registered | Not specifically negotiated in loopback | **No** | Scheduled for manual live FreePBX wideband audio test. |
| **Opus / Speex / PortAudio** | Intentionally omitted / excluded | — | — | — | Excluded by Milestone 3A scope (`Do not add Opus or Speex`). |

---

## 3. Call-Handling Verification Matrix

| Feature | Implementation | Unit / Loopback Integration Test Result | Live FreePBX Result | Notes |
|---|---|---|---|---|
| **Outbound Dial / Early / Establish / Hangup** | Complete (`tsip_core_dial`, `tsip_core_hangup`) | **Passed** (`test_outbound_dial_loopback`, `test_audio_failure_handling...`, `test_call_dtmf_hold_mute_diagnostics_and_transfer`) | Prior M2 / **Pending M3A re-verify** | Verifies SIP `INVITE` -> `100` -> `200 OK` -> `ESTABLISHED` -> `BYE`. |
| **Inbound Call (`TSIP_CALL_INCOMING`, `tsip_core_answer`)** | Complete (`call_set_uid` on incoming, banner + answer/reject) | Argument validation only (no inbound INVITE injected by `MockSipServer`) | **No** | Needs manual live FreePBX inbound ring/answer/reject test. |
| **Hold & Resume (`tsip_core_hold`)** | Complete (`call_hold`) | **Passed** (hold -> resume API + re-INVITE exchange without dropping call) | Prior M2 (`Hold works`) / **Pending M3A re-verify** | Hold toggle executes cleanly during established loopback call. |
| **Mute / Unmute (`tsip_core_mute`)** | Complete (`audio_mute`) | **Passed** (`tx` mute/unmute during active loopback call) | **No** | Audible TX muting requires live microphone test on FreePBX. |
| **RFC 2833 DTMF Press + Release (`tsip_core_send_dtmf`)** | Complete (`call_send_digit` + 120ms `dtmf_tmr` calling `call_send_digit(c, 0)`) | **Passed** (API validation + send/release timer execution during active call) | **No** | Requires live FreePBX IVR / voicemail test to confirm remote digit decoding. |
| **Blind Transfer (`tsip_core_transfer_blind`) — Success & Failure** | Complete (`call_transfer` + `CALL_EVENT_TRANSFER_FAILED` / `TSIP_TRANSFER_*`) | **Passed** (`503` sipfrag -> `TSIP_TRANSFER_FAILED` keeping original call open; `200 OK` sipfrag + `BYE` -> `TSIP_TRANSFER_SUCCEEDED` + `TSIP_CALL_CLOSED`) | **No** | Tested both failure and success `REFER` `NOTIFY` paths in `MockSipServer`. |
| **Attended Transfer (`tsip_core_transfer_attended`)** | Complete (`call_replace_transfer` + `OnCompleteTransferClick` held/active leg pairing) | API validation (`EINVAL` guards) + code audit; two-dialog `REFER Replaces` not simulated in `MockSipServer` | **No** | Requires manual two-call consultation + Complete Transfer test on FreePBX. |
| **RTP / Codec Diagnostics (`TSIP_EVENT_CALL_DIAGNOSTICS`)** | Complete (`stream_rtp_summary`, `stream_laddr` + `net_laddr_af`, `audio_get_tx/rx_aucodec_name`) | **Passed** (reports `tx_codec=PCMU`, `rx_codec=PCMU`, non-empty `local_rtp`, `remote_rtp=127.0.0.1:49998`, `tx_audio_active`, `rx_audio_active`) | **No** | Loopback SDP does not stream actual audio packets (`TX/RX` packet & RTCP counters need live call verification). |

---

## 4. BLF Verification Results

Verified in `test_registration_and_blf_loopback`, `test_blf_malformed_xml_and_resubscribe`, `test_reconnection_stress_25_cycles`, and code review of `dialog_info_subscriber.c` / `tsip_core.cpp` / `MainWindow.xaml.cpp`:

- **XML State Sequence (`test_registration_and_blf_loopback`):** Verified exact sequence `TSIP_BLF_TERMINATED` -> `TSIP_BLF_EARLY` (`remote_display="Alice"`) -> `TSIP_BLF_CONFIRMED` -> `TSIP_BLF_UNKNOWN` (terminated subscription), with `extension == "102"`.
- **Malformed `dialog-info+xml` Rejection (`test_blf_malformed_xml_and_resubscribe`):** Sending `<dialog-info><broken` caused `dialog_info_sxmlc_callback` `XML_EVENT_ERROR` -> `ctx.error = true` -> `ctx.dialog_data_cnt = 0`, transitioning the extension safely to `TSIP_BLF_UNKNOWN` without crashing or fabricating idle/busy state, and subsequently recovering cleanly on valid XML NOTIFYs.
- **Resubscribe Without Duplicates (`test_blf_malformed_xml_and_resubscribe` & `test_reconnection_stress_25_cycles`):**
  - Calling `tsip_core_reset_transport()` increased unique-Call-ID `SUBSCRIBE` count from `1` to `2` (`== 2`), confirming transport recovery re-subscribes without duplicate subscriptions.
  - Across 25 start/stop cycles with 3 configured BLF contacts (`101`, `102`, `103`), every single cycle produced `3` active unique-Call-ID `SUBSCRIBE`s (`sub_diff == 3`) and shut down cleanly via `SUBSCRIBE Expires: 0`.
  - Code-verified in `tsip_core.cpp`: `UA_EVENT_REGISTER_OK` after `had_reg_failure` invokes `dialog_info_subscriber_resubscribe()`.
- **UI Cross-Check (`MainWindow.xaml.cpp`):** `TSIP_EVENT_BLF_STATE` drops any update where `ev.data.blf.extension` does not match `m_blfs[contact_id].extension`.
- **Live FreePBX Status:** M2 previously observed live Asterisk/FreePBX `SUBSCRIBE`/`NOTIFY` exchanges; M3A malformed/recovery/UI cross-check behavior awaits manual FreePBX confirmation.

---

## 5. Performance Baseline and Resource Measurements

### 5.1 `tsip_winui.exe` (`Release|x64`) Idle Process Baseline
Measured on Windows (28 logical processors) with `tsip_winui\build_winui\Release\x64\tsip_winui.exe` running idle (no PBX registration):

| Measurement Point | Working Set | Private Bytes | Threads | Handles | Cumulative CPU Time | Idle CPU% (`t=4s` -> `t=7s`) | Clean Exit |
|---|---|---|---|---|---|---|---|
| **Sample 1 (`t = 4s`)** | `140,333,056 B` (`133.8 MB`) | `87,113,728 B` (`83.1 MB`) | `23` | `898` | `0.734375 s` | — | — |
| **Sample 2 (`t = 7s`)** | `145,334,272 B` (`138.6 MB`) | `89,886,720 B` (`85.7 MB`) | `24` | `924` | `1.1875 s` (`+0.4531 s`) | `0.539%` total CPU capacity | `CloseMainWindow()` -> `True`, `exit_code=0` |

### 5.2 `tsip_core` 25-Cycle Reconnection Stress Resource Growth (`test_reconnection_stress_25_cycles`)
Measured via `GetProcessMemoryInfo` / `GetProcessHandleCount` / `CreateToolhelp32Snapshot` inside `tsip_core_unit_tests.exe` across 25 consecutive `tsip_core_create` -> `tsip_core_start` -> `REGISTER_OK` -> `3x BLF SUBSCRIBE` -> `tsip_core_stop` -> `tsip_core_destroy` cycles:

| Build Configuration | Checkpoint | Working Set (KB) | Private Bytes (KB) | Handles | Threads | Delta Cycle 1 -> Cycle 25 |
|---|---|---|---|---|---|---|
| **Debug \| x64** | Baseline (pre-loop) | `12,696 KB` | `1,964 KB` | `168` | `5` | — |
| **Debug \| x64** | After Cycle 1 | `12,976 KB` | `2,184 KB` | `170` | `5` | — |
| **Debug \| x64** | After Cycle 25 | `13,060 KB` | `2,256 KB` | `169` | `4` | `+84 KB` WS, `+72 KB` Private, `-1` Handle, `-1` Thread |
| **Release \| x64** | Baseline (pre-loop) | `11,540 KB` | `2,092 KB` | `168` | `5` | — |
| **Release \| x64** | After Cycle 1 | `11,564 KB` | `2,080 KB` | `170` | `5` | — |
| **Release \| x64** | After Cycle 25 | `11,560 KB` | `2,052 KB` | `169` | `4` | `-4 KB` WS, `-28 KB` Private, `-1` Handle, `-1` Thread |

*Conclusion:* Zero handle leaks, zero thread leaks, and flat steady-state memory across 25 full SIP + BLF engine lifecycles in the same process.

---

## 6. Reconnection and Lifecycle Test Results

All lifecycle/stress assertions ran locally against loopback `127.0.0.1` `MockSipServer` (never against a live/production PBX):

1. **Invalid config startup failure (`test_invalid_config_handling`):** Passed — invalid bind address reliably triggers `TSIP_APP_INIT_FAILED` and clean teardown.
2. **Repeated engine start/stop (`test_repeated_start_stop_cycles`):** Passed — 3 consecutive `start`/`stop`/`destroy` cycles cleanly emit `TSIP_APP_STARTED` and `TSIP_APP_STOPPED`.
3. **25-cycle connect/disconnect + 3x BLF stress (`test_reconnection_stress_25_cycles`):**
   - Each of 25 cycles achieved `TSIP_REG_REGISTER_OK` and `3/3` active BLF `SUBSCRIBE`s (`sub_diff == 3`).
   - Each `tsip_core_stop()` emitted `TSIP_APP_STOPPED` cleanly (and unsubscribed `Expires: 0` cleanly after closing `dialog_info` before `ua_stop_all`).
   - Post-destroy callback guard confirmed `rec.stale_after_destroy == 0` across all 25 cycles.
   - Resource bounds asserted (`Cycle 25` within tolerance: zero thread/handle growth).
4. **Transport reset BLF resubscription (`test_blf_malformed_xml_and_resubscribe`):** Passed — `tsip_core_reset_transport()` re-subscribed cleanly (`subscribe_count` `1 -> 2`).

---

## 7. Cross-Platform Architecture Risks & Safeguards

### 7.1 `g_active_core` Singleton Audit
- **Why it exists:** Creytiv `re`/`baresip` globals (`print_handler_set`, `dbg_handler_set`, `contact_add()` -> `on_dialog_info` / `on_presence`) do not pass a `void *user_data` context pointer through `contact` notifications or logging callbacks.
- **Milestone 3A Hardening (`tsip_core/src/tsip_core.cpp`):**
  - Converted `g_active_core` to `std::atomic<tsip_core *>` protected alongside `g_core_mutex`.
  - Enforced single-active-instance startup guard (`tsip_core_start` returns `EBUSY` if a second instance is started simultaneously).
  - Unregistered `print_handler_set(nullptr)` and `dbg_handler_set(nullptr, nullptr)` on worker exit/failure, flushed `contact_list()`, reset `conf_config()` fields (`sip.local`, `audio.src_dev`, `audio.play_dev`) on startup, and cleared `g_active_core` via `compare_exchange_strong` in `tsip_core_destroy()`.
- **Remaining Constraint:** Only one `tsip_core_t*` instance can be active per process (acceptable for a desktop softphone and single-app mobile VoIP client, but prevents running two independent `tsip_core_t*` engines concurrently in the same process).
- **Concrete Removal Path (Future Milestone):** Add `void *arg` to `contact_add()` / `dialog_info` / `presence` handlers in `baresip` (or replace `contact_dialog_info` with an explicit context-bearing registry), and add a context pointer to `print_handler_set` in `re`, eliminating `g_active_core` completely.

### 7.2 Mobile Portability (`TSIP_CORE_API_VERSION = 2`)
- `tsip_core/include/tsip_core.h` uses only `<stdint.h>` and plain C types/structs/callbacks — **zero** Windows headers, `HWND`, `HANDLE`, `DWORD`, or `wchar_t`.
- Windows MMDevice enumeration (`WindowsAudioManager.h/.cpp`) lives strictly in `tsip_winui`, completely outside `tsip_core`.
- `tsip_core` accepts abstract module/device strings (`"wasapi"` + `"id:..."` on Windows, `"audiounit"` on iOS, `"oboe"`/`"opensles"` on Android, `"nullaudio"` for explicit receive-only/headless testing).
- **Pre-mobile caveats carried forward:** Only Windows x64 has been built/tested; POSIX/iOS/Android CMake toolchains, mobile audio modules (`audiounit` / `oboe`), OpenSSL 3.x TLS, and IPv6/NAT64 validation remain future milestones.

---

## 8. Remaining Bugs and Limitations

1. **Live FreePBX Hardware Verification Pending:** Development machine has `0` active physical capture microphones (`capture_active=0, disabled=1, unplugged=3`), so live WASAPI capture TX, audible two-way voice quality, G.722 negotiation, real DTMF IVR interaction, and physical USB headset hotplug could not be exercised locally.
2. **Attended Transfer Simulation Gap in Loopback Tests:** `tsip_core_transfer_attended()` is validated at the C ABI boundary (`EINVAL` checks) and audited end-to-end against `call_replace_transfer()` + `MainWindow::OnCompleteTransferClick()`, but `MockSipServer` tests single-dialog blind `REFER` only (not two simultaneous SIP dialogs with `REFER ...?Replaces=...`).
3. **RTP Audio Packet Streaming in Loopback Tests:** `MockSipServer` negotiates SDP (`PCMU/8000` at `127.0.0.1:49998`) and verifies `TSIP_EVENT_CALL_DIAGNOSTICS` metadata (`tx_codec`, `rx_codec`, `local_rtp`, `remote_rtp`, `tx_audio_active`, `rx_audio_active`), but does not generate/echo synthetic RTP/RTCP media packets; real packet/loss/jitter counter increments are UI-wired and ready for live verification.
4. **TLS / SRTP & Credential Storage Out of Scope:** Cleartext UDP/TCP only (`TSIP_TRANSPORT_TLS` returns `ENOTSUP`); passwords remain session-only in memory (`settings.json` stores zero secrets). Deferred to Milestone 3B.
5. **Pre-existing x64 Warnings:** Upstream `re`/`baresip` still emit existing C4180/C4311/C4312 warnings (`baresip.h(807)`, etc.).

---

## 9. Exact Build Commands and Test Results

All commands run from `C:\Dev\tSIP` after final Milestone 3A edits (`exit code 0` for all builds and tests):

### Build Commands
```powershell
# 1. CMake Build (Debug)
& "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" --build build_m1 --config Debug -- /v:minimal /m:1

# 2. CMake Build (Release)
& "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" --build build_m1 --config Release -- /v:minimal /m:1

# 3. WinUI 3 Build (Debug x64)
& "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\MSBuild.exe" tsip_winui\tsip_winui.vcxproj /p:Configuration=Debug /p:Platform=x64 /p:PreferredToolArchitecture=x64 /v:minimal

# 4. WinUI 3 Build (Release x64)
& "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\MSBuild.exe" tsip_winui\tsip_winui.vcxproj /p:Configuration=Release /p:Platform=x64 /p:PreferredToolArchitecture=x64 /v:minimal
```

### Automated CTest Results (Executed Unsandboxed for Loopback UDP Sockets)
```powershell
& "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe" --test-dir build_m1 -C Debug --output-on-failure --verbose
& "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe" --test-dir build_m1 -C Release --output-on-failure --verbose
```

- **Debug (`100% tests passed, 0 tests failed out of 4`, Total: `37.36 sec`):**
  1. `tsip_core_smoke` — **Passed** (`0.04 sec`)
  2. `tsip_core_unit_tests` (12 suites incl. missing/delayed/malformed/valid BLF NOTIFY, local/remote hangup/cancel/reject/redial, BLF add/remove/reconnect/call sequence, and 25-cycle stress) — **Passed** (`37.27 sec`)
  3. `tsip_winui_audio_tests` — **Passed** (`0.03 sec`)
  4. `tsip_winui_blf_tests` — **Passed** (`0.01 sec`)
- **Release (`100% tests passed, 0 tests failed out of 4`, Total: `37.42 sec`):**
  1. `tsip_core_smoke` — **Passed** (`0.09 sec`)
  2. `tsip_core_unit_tests` (12 suites incl. missing/delayed/malformed/valid BLF NOTIFY, local/remote hangup/cancel/reject/redial, BLF add/remove/reconnect/call sequence, and 25-cycle stress) — **Passed** (`37.24 sec`)
  3. `tsip_winui_audio_tests` — **Passed** (`0.05 sec`)
  4. `tsip_winui_blf_tests` — **Passed** (`0.03 sec`)

---

## 10. Manual Live Acceptance Test Procedure (Pending User Execution)

Execute these steps against FreePBX (`192.168.16.10`) using `tsip_winui\build_winui\Release\x64\tsip_winui.exe` before declaring Milestone 3A complete for live deployment:

1. **BLF State Correctness & `CustomPresence` Recovery:**
   - Connect to FreePBX (`192.168.16.10`) and wait 3 seconds without clicking any BLF tile.
   - Confirm extensions with no initial `NOTIFY` remain `Unknown (awaiting PBX)` (never fabricated `Available`), while extensions that send an initial `NOTIFY` (e.g., Park `701`) show `Available`.
   - Call/ring a monitored extension (or have it answer/hang up) -> confirm the tile transitions immediately to `Ringing` / `Busy` / `Available` upon receiving the authoritative `NOTIFY`.
2. **WASAPI Microphone/Speaker Selection & Two-Way RTP (G.711 & G.722):**
   - With a physical or USB headset attached, select explicit Microphone and Speaker endpoints in Settings -> place and answer a test call -> confirm clear two-way audio on **G.711 (PCMU)** and **G.722**, and verify `RtpDiagText` TX/RX packet and jitter counters increment in `Diagnostics`.
   - Test **Receive-Only Mode** when no mic is connected -> confirm warning banner behavior and speaker playback without unexpected `nullaudio` substitution.
3. **USB Headset Hotplug & Mid-Call Device Switch:**
   - During an active call, unplug/replug a USB headset or switch endpoints in Settings -> **Apply Audio Now** -> confirm `AudioAlertBanner` surfaces/clears and two-way audio recovers without dropping the call.
4. **Inbound Calls (Answer & Decline):**
   - Call extension `104` from another phone -> confirm `IncomingCallBanner` + taskbar flash -> test **Answer** (verify two-way audio + hang up returns to idle) and test **Decline** (`486 Busy Here`).
5. **In-Call Controls (Mute, Hold/Resume, DTMF):**
   - During an active call, verify **Mute/Unmute** silences mic TX, **Hold/Resume** plays MoH and restores two-way audio, and keypad digits to an IVR/voicemail box decode reliably.
6. **Blind & Attended Transfers:**
   - **Blind Transfer:** Place active call -> enter/click target BLF (`Blind Transfer` mode) -> confirm `Transfer in progress` -> `Transfer succeeded (200 OK NOTIFY)` and idle reset; repeat to an invalid/busy target -> confirm `Transfer failed` while original call stays active.
   - **Attended Transfer:** Place leg A -> Hold -> consult leg B -> click **Complete Transfer** -> confirm A and B bridge and local UI returns to idle. Repeat and cancel leg B instead of transferring -> confirm leg A can be resumed cleanly.
7. **BLF During Calls & Registration/Subscription Recovery:**
   - Monitor BLF tiles during active calls and transfers, then click **Reconnect** (or toggle network briefly) -> confirm registration recovers and BLF subscriptions re-establish without duplicates.
8. **Logging Hygiene:**
   - Confirm `%LOCALAPPDATA%\tSIP\tsip_winui.log` omits SIP message dumps when `Verbose SIP Trace` is unchecked and redacts `Authorization:` / passwords (`[REDACTED]`) when checked.

---

## 11. Critical Bug Fixes: BLF Extension Crash & Stuck Call State

### 11.1 Bug 1 — Crash Adding BLF Extension (and `Refresh Devices`) in Settings
- **Forensic Evidence:** Windows Event Viewer (`Application` / WER) recorded two identical crashes on `2026-11-19` at `1:18:36 PM` and `1:20:38 PM`: `BEX64` / exception code `0xc0000005` (Exception Data `0x8`) inside `Microsoft.UI.Xaml.dll` (`3.1.6.0`, offset `0x00b2af50`).
- **Root Cause:** In `tsip_winui/MainWindow.xaml.cpp`, `MainWindow::OnSettingsClick()` previously opened `ContentDialog dlg` asynchronously via `dlg.ShowAsync()` (non-blocking) and immediately returned, destroying its local stack frame. However:
  1. `addBlfRow` captured local `StackPanel blfRowsPanel` by reference (`[blfRows, &blfRowsPanel]`), so clicking **Add Extension** dereferenced a destroyed stack reference / corrupted COM pointer.
  2. `populateAudioCombos` used a catch-all reference capture (`[&]`), creating the same dangling-stack crash when clicking **Refresh Devices**.
  3. Clicking BLF tiles in `RebuildBlfGrid()` previously captured vector index `idx` rather than the immutable extension string.
- **Fixes Implemented:**
  - Replaced all `[&` / `[=` captures across `tsip_winui/MainWindow.xaml.cpp` (0 remaining) with explicit by-value WinRT handle captures and `get_weak()` lifetime guards (`addBlfRow`, `delBtn.Click`, `populateAudioCombos`, `readAudioSelection`, `refreshAudioBtn.Click`, `applyAudioNowBtn.Click`, `addBlfBtn.Click`, `applyDraftSettings`, `dlg.PrimaryButtonClick`, `dlg.SecondaryButtonClick`, `OnTransferClick` handlers), and updated `RebuildBlfGrid()` tile clicks to capture `blfExt` by value.
  - Added pure-C++ configuration helper `tsip_winui/BlfConfigHelper.h` (`IsValidBlfExtension`, `ValidateAndNormalizeBlfList`): skips blank rows, requires an extension when a display name is entered, defaults blank display names to `"Ext <ext>"`, rejects whitespace/control/delimiter/oversized (`>63`) characters and malformed `sip:` URIs, and rejects numeric or case-insensitive SIP URI duplicates.
  - Added inline `blfValidationText` inside the Settings dialog with `args.Cancel(true)` on validation error so `m_blfs` and `%LOCALAPPDATA%\tSIP\settings.json` are never mutated on invalid drafts or mid-edit.
  - Updated Settings secondary button to offer **`Save Only`** when disconnected (preserving **`Disconnect`** when connected) so BLF entries can be added, renamed, and removed cleanly in both connected and disconnected states.

### 11.2 Bug 2 — Stuck Call State After Hangup (and Secondary Hangup Crash)
- **Forensic Evidence:** `%LOCALAPPDATA%\tSIP\tsip_winui.log` and Event Viewer (`1:24:51 PM` `APPCRASH` / `0xc0000005` in `tsip_winui.exe` offset `0x0006c9ab`) showed:
  - Outbound dialing `uid=1` (`sip:105`, `180 Ringing`) -> Hangup logged `[RE] terminate call with sip:105...` with **no** `TSIP_CALL_CLOSED` event ever emitted.
  - Outbound dialing `uid=2` (`sip:6304337565`) -> Hangup logged `[RE] terminate call with sip:6304337565...` with **no** `TSIP_CALL_CLOSED` event.
  - Clicking Hangup a second time logged `[RE] terminate call with ` (garbage `peer_uri` read from a freed `struct call *`) immediately followed by `0xc0000005`.
- **Root Cause:** In upstream `baresip/src/ua.c` (`ua_hangup`), `call_hangup()` tears down `call->sess` (sending `BYE`/`CANCEL`/`486`) and stops media streams, then `mem_deref(call)` frees `call` **without** invoking `call_event_handler(call, CALL_EVENT_CLOSED, ...)`. Consequently, `tsip_core.cpp` never removed `uid` from `core->calls` (leaving a dangling `struct call *`) and never delivered `TSIP_CALL_CLOSED` to `MainWindow`.
- **Fixes Implemented (`tsip_core/src/tsip_core.cpp`, `baresip/modules/wasapi/wasapi.cpp`, `tsip_winui/MainWindow.xaml.cpp`):**
  - Updated `CMD_HANGUP` in `tsip_core.cpp` to atomically look up and erase `cmd.call_uid` from `core->calls` under `calls_mutex` **before** calling `ua_hangup()`, cancel `dtmf_tmr` if active for that UID, snapshot peer/account/reason metadata, invoke `ua_hangup(ua, c, scode, ...)`, and emit `TSIP_EVENT_CALL_STATE` with `TSIP_CALL_CLOSED` (while safely logging & ignoring duplicate hangup calls on already-closed UIDs).
  - Added explicit `TSIP_CALL_CLOSED` error emission in `CMD_DIAL` if the SIP account/UA is unavailable, and canceled matching `dtmf_tmr` in `UA_EVENT_CALL_CLOSED`.
  - Updated `baresip/modules/wasapi/wasapi.cpp` (`wasapi_open_device`) to accept lowercase `"default"` alongside `WASAPI_DEV_DEFAULT`, eliminating spurious `[RE] device [default] not found, using default` warnings.
  - Kept `MainWindow::OnHangupClick()` and `MainWindow::OnDeclineClick()` strictly protocol-driven: they enqueue `m_controller.Hangup(...)`, display `"Ending call..."` / `"Declining call..."` (or surface the enqueue error code), and let `TSIP_EVENT_CALL_STATE` (`TSIP_CALL_CLOSED`) return the UI to `Idle - Ready`.

### 11.3 Bug 3 — FreePBX / Asterisk `22.11.0` Missing Initial `NOTIFY` on `CustomPresence` BLF Hints
- **Forensic Evidence (`tsip_winui.log` against `FPBX-17.0.33.4(22.11.0)`):**
  - Subscribing to `105,701,102` produced `200 OK` for all three `SUBSCRIBE` dialogs (`0` subscription close/error events across the 60s refresh cycle).
  - FreePBX immediately sent an initial `NOTIFY` (`<dialog id="701"><state>terminated</state></dialog>`) **only for `701` (Park 1)** (`exten => 701,hint,park:701@parkedcalls`), whereas user extensions **`105`** and **`102`** (`exten => 105,hint,PJSIP/105&...,CustomPresence:105`) received `200 OK` to `SUBSCRIBE` with **no initial `NOTIFY`** until a device state transition occurred (e.g., clicking `105` to ring it).
- **Root Cause:** Upstream Asterisk regression (**Asterisk GitHub Issue #2179** in `22.11.0` / older FreePBX hint configurations where `CustomPresence:<ext>` has no initialized AstDB entry) causes `res_pjsip_exten_state` to accept `SUBSCRIBE` (`Event: dialog`) with `200 OK` while skipping the initial `NOTIFY`.
- **Fix Implemented (`re/include/re_sipevent.h`, `re/src/sipevent/subscribe.c`, `re/src/sipevent/sipevent_listen.c`, `baresip/modules/dialog_info/dialog_info_subscriber.c`):**
  - Exposed `sipsub_is_subscribed(const struct sipsub *sub)` in `re` (`sub->subscribed && !sub->terminated && !sub->termconf`).
  - Added a 1500ms `init_tmr` check in `dialog_info_subscriber.c` (`init_fallback_handler()`):
    - **Milestone 3A.1 Correction:** A successful `SUBSCRIBE 200 OK` without an initial `NOTIFY` does **not** prove the extension is idle. `init_fallback_handler()` now keeps `got_notify = false`, logs `[BLF] No initial NOTIFY after SUBSCRIBE 200 OK <...>; keeping UNKNOWN until authoritative NOTIFY arrives`, and invokes `contact_set_dialog_info(dlg_info->contact, NULL, 0)` so the extension remains `TSIP_BLF_UNKNOWN` (never fabricating `Available`).
    - Any subsequent delayed or state-change `NOTIFY` (valid or malformed) immediately cancels `init_tmr`, sets `got_notify = true`, and applies the authoritative PBX state; failed/closed subscriptions (`close_handler`) cancel `init_tmr` and keep/reset the contact to `UNKNOWN`.

### 11.4 Diagnostic Logging Added (Zero Passwords / Auth Headers)
- **`re/src/sipevent/sipevent_listen.c` & `baresip/modules/dialog_info/dialog_info_subscriber.c`:** `[BLF]` dialog `NOTIFY` rejections, `NOTIFY` content-type/length, single-line sanitized XML preview, parsed state, post-`200 OK` fallback activation, and `SUBSCRIBE` close/error reasons.
- **`tsip_core/src/tsip_core.cpp`:** `[CALL]` dial start, local hangup signaling (`uid`, `peer`, `code`, `reason`), duplicate hangup ignore, local/remote call removal, and `[BLF]` contact subscription/resubscription and core event emission (`id`, `ext`, `cnt`, `state`, `dir`).
- **`tsip_winui/SipCoreController.cpp`:** `[CTRL]` `ConnectAsync`, `DisconnectAsync`, `Hangup` (`uid`, `code`, `rc`).
- **`tsip_winui/MainWindow.xaml.cpp`:** `[BLF]` draft row add/remove, validation rejections, BLF list count updates; `[UI]` BLF state application/drop logging, hangup/decline requests, enqueue failures, active call map add/update/remove (`count` / `remaining`). Passwords and SIP `Authorization:` headers remain excluded/redacted.

### 11.5 Modified and Added Files
- `re/include/re_sipevent.h`
- `re/src/sipevent/subscribe.c`
- `re/src/sipevent/sipevent_listen.c`
- `baresip/modules/dialog_info/dialog_info_subscriber.c`
- `baresip/modules/wasapi/wasapi.cpp`
- `tsip_core/src/tsip_core.cpp`
- `tsip_winui/BlfConfigHelper.h` *(new)*
- `tsip_winui/MainWindow.xaml.cpp`
- `tsip_winui/SipCoreController.cpp`
- `tsip_winui/tsip_winui.vcxproj`
- `CMakeLists.txt`
- `tsip_core_test/blf_config_tests.cpp` *(new)*
- `tsip_core_test/unit_tests.cpp`

### 11.6 Verification Summary
- **`tsip_winui_blf_tests` (Debug & Release, Passed):** Validated extension/SIP URI checks, blank-row skipping, missing-extension/bad-char rejection, numeric & case-insensitive URI duplicate rejection, and 20-iteration add/rename/remove sequences.
- **`tsip_core_unit_tests` (Debug & Release, Passed against local UDP `MockSipServer`):**
  - `test_blf_malformed_xml_and_resubscribe`: Verified malformed XML rejection (`TSIP_BLF_UNKNOWN`), subsequent valid XML recovery, transport-reset resubscription, missing initial `NOTIFY` after `SUBSCRIBE 200 OK` keeping `TSIP_BLF_UNKNOWN` (never fabricating `Available`), and recovery when delayed authoritative `NOTIFY`s (`early`, `terminated`) subsequently arrive.
  - `test_local_hangup_remote_hangup_cancel_reject_and_redial`: Verified local `BYE` hangup emitting `TSIP_CALL_CLOSED`, safe duplicate `tsip_core_hangup()` on an already-closed UID, ringing `180` -> `CANCEL` -> `TSIP_CALL_CLOSED`, immediate redial, remote `BYE` hangup, and `486 Busy Here` rejection + recovery call.
  - `test_blf_add_remove_reconnect_and_call_sequence`: Verified repeated BLF list additions/removals across core reconnects combined with outbound calls, hangups, and redials.
- **Live WinUI 3 UI & Live FreePBX Verification (`Release|x64` `tsip_winui.exe`):**
  - **Bug 1 (Live UI & FreePBX):** Verified via Win32 COM UIA3 (`CUIAutomation8`) and confirmed live by the user on FreePBX (`192.168.16.10`) adding extension `102` (`105,701,102`) and reconnecting without crashing.
  - **Bug 2 (Live FreePBX):** Confirmed in `%LOCALAPPDATA%\tSIP\tsip_winui.log` (`lines 226-232`, `259-265`): dialing `105` -> `180 Ringing` -> clicking Hangup immediately emitted `TSIP_CALL_CLOSED` (`[UI] Active call removed uid=1 remaining=0`), returned to idle, and allowed immediate redial.
  - **Bug 3 (Milestone 3A.1 Missing-NOTIFY Correctness):** Unit-tested in Debug & Release CTest (missing, delayed, malformed, and valid `NOTIFY` responses) and ready for live FreePBX confirmation.

---

## 12. Milestone 3A.1 Functional Calling Audit Summary

| Capability | Live PBX-Verified | Locally Simulated / Unit-Tested | Remaining Live Test Needed |
|---|---|---|---|
| **SIP Registration (`REGISTER`) & Reconnect** | **Yes** (`200 OK` on FreePBX `192.168.16.10`) | **Yes** (Loopback + 25-cycle stress) | Network drop / Wi-Fi toggle recovery |
| **Two-Way RTP Audio (`PCMU`) & `G.722`** | **Partial** (`PCMU` RX/TX pipeline logged in M2; `G.722` unverified live) | **Yes** (`PCMU` SDP diag metadata) | Live two-way voice test with physical mic (`PCMU` + `G.722`) |
| **WASAPI Mic / Speaker Selection & Hotplug** | **Partial** (default WASAPI start verified; `0` active mics on dev host) | **Yes** (COM inventory + `tsip_core_set_audio_devices` recovery) | Live USB headset selection + mid-call unplug/replug |
| **Outbound Call, Local Hangup (`CANCEL`/`BYE`), Redial** | **Yes** (`105` Ringing -> Hangup -> idle -> immediate redial) | **Yes** (`BYE`, `CANCEL`, remote `BYE`, `486`, duplicate hangup) | Live connected `200 OK` `BYE` hangup confirmation |
| **Inbound Call Handling (Answer / Decline)** | **No** | Argument validation only | Live incoming ring banner + **Answer** + **Decline (`486`)** |
| **Mute, Hold/Resume, RFC 2833 DTMF** | **Partial** (Hold/Resume verified live; Mute/DTMF not live-tested) | **Yes** (Loopback API + 120ms DTMF release timer) | Live mic **Mute** + IVR **DTMF** digit decoding |
| **Blind Transfer (`REFER`)** | **Partial** (Success transfer to `701` verified in M2) | **Yes** (`503` failure keeping call open + `200 OK` success) | Live failed blind transfer confirmation on FreePBX |
| **Attended Transfer (`REFER Replaces`)** | **No** | API validation + code audit only | Live two-call consultation + **Complete Transfer** & consult cancel |
| **BLF (`SUBSCRIBE`/`NOTIFY` + Settings Edit)** | **Partial** (Park `701` `NOTIFY` + Settings add/reconnect verified) | **Yes** (Missing, delayed, malformed, valid XML + add/remove/reconnect) | Live ringing/busy/idle `NOTIFY` transitions on FreePBX |

See [PRODUCTION_READINESS.md](PRODUCTION_READINESS.md) for the prioritized post-3A backlog.
