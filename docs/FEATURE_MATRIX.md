# Feature Matrix: Existing tSIP vs. Modernized Requirements

## Primary Requirements Comparison

| # | Requirement | Existing tSIP Status | Gap / Notes for Modernization |
|---|---|---|---|
| 1 | **Modern Windows 11-style interface with dark and light themes** | **Missing.** Uses Borland VCL 2006 (Windows XP/7-era controls, custom `TPanel` buttons, bitmap/color overrides). No native dark mode or Mica/Fluent styling. | Requires replacing VCL UI or migrating to a modern Windows 11-capable UI framework (WinUI 3 / Win32+Direct2D / Qt 6). |
| 2 | **Dial pad and BLF extension buttons visible simultaneously in the main window** | **Partial.** `tsDialpad` and `btnSpeedDialPanel` exist, but BLF buttons are often in a separate/toggled console or fixed-pixel `TfrmButtonContainer` panels (`pnlMain` / `pcMain`). | New main window layout should present a unified split/grid view: Call Controls + Dialpad on one side, BLF/Extension Grid on the other, visible simultaneously. |
| 3 | **Live BLF monitoring showing available, busy, ringing, and unavailable states** | **Implemented (Backend & Logic).** `baresip/modules/dialog_info` parses RFC 4235 `application/dialog-info+xml` into `DIALOG_INFO_TERMINATED` (available), `DIALOG_INFO_CONFIRMED` (busy), `DIALOG_INFO_EARLY` (ringing), and `DIALOG_INFO_UNKNOWN` (unavailable/unsubscribed). | Backend works via `UaMain.cpp` -> `Callback::DLG_INFO_STATE`. UI needs modern status indicators (color badges, icons, caller/callee remote identity display) instead of legacy `TBitmap` swaps. |
| 4 | **Click-to-call directly from BLF buttons** | **Implemented.** Clicking a `Button::BLF` button when idle calls `MakeCallOnAccount(dial, callUid, btnAccountId)` (`FormMain.cpp:3257`), with optional per-state number overrides (e.g., directed call pickup on `DIALOG_INFO_EARLY`). | Preserve exact click-to-call and per-state override semantics (e.g., `*8` / pickup prefix when ringing). |
| 5 | **Blind and attended transfers using BLF extension buttons** | **Implemented.** `ButtonConf::blfActionDuringCall` supports `BLF_IN_CALL_TRANSFER` (blind via `UA->Transfer` / SIP `REFER`), `BLF_IN_CALL_MAKE_ANOTHER_CALL` (starts 2nd call), `BLF_IN_CALL_TRANSFER_OR_MAKE_ANOTHER_CALL` (Ctrl+Click), and `Button::ATTENDED_TRANSFER` (`UA->TransferReplace` / SIP `REFER` with `Replaces`). | Improve UX: instead of hidden `Ctrl+Click`, provide explicit, discoverable in-call BLF actions (e.g., 1-click Blind Transfer, Consult/Attended Transfer + "Complete Transfer" button). |
| 6 | **Support for multiple configurable BLF extensions** | **Implemented.** `ProgrammableButtons` supports up to 215 buttons (`BASIC_PANEL_CONSOLE_BTNS` 15 + `EXTRA_BTNS` 200) persisted in `<exeName>_buttons.json`, deduplicated into `UaConf::contacts` for SIP `SUBSCRIBE`. | Modernize configuration UI (no pixel-coordinate drag-and-drop required; responsive grid with add/edit/reorder/import) while optionally preserving JSON compatibility. |
| 7 | **Resizable window with responsive layouts** | **Missing / Limited.** `TfrmMain` and `TfrmButtonContainer` rely on fixed pixel coordinates (`left`, `top`, `width`, `height`) and manual percentage scaling (`scalingPct`), with `ScaleBy()` workarounds. | Must be replaced with true layout-manager / DPI-aware responsive grids that adapt cleanly when resized or moved across monitors. |
| 8 | **Lightweight resource usage** | **Implemented.** Native C/C++ Win32 binary (~few MB RAM, no Chromium/Electron/WebView2 runtime overhead). | Must preserve native C++ performance; avoid Electron/WebView2 bloat. |
| 9 | **No paid libraries, commercial licensing requirements, subscriptions, or cloud dependencies** | **Implemented.** All dependencies are BSD, MIT, Apache 2.0, Public Domain, or LGPL (optional video). | **Critical Constraint:** Rules out commercial-only UI toolkits or paid VCL/DevExpress components. If Qt 6 is considered, LGPL v3 compliance (dynamic linking) must be respected; pure Win32/WinUI 3/C++ avoids LGPL entirely. |
| 10 | **Preserve compatibility with FreePBX using standard SIP/PJSIP functionality** | **Implemented.** Uses `re`/`baresip` SIP stack (UDP/TCP/TLS, Digest auth, `SUBSCRIBE Event: dialog`, `REFER`, `REFER Replaces`, DTMF RFC 2833/INFO/inband, MWI, G.711/G.722/Opus). | Preserve `re`/`rem`/`baresip` core and custom `dialog_info` module intact; do not replace the SIP engine. |

---

## Additional Existing tSIP Features to Preserve (Phased)

- **SIP Accounts & Registration:** Multi-account support (`UaConf::Account`), UDP/TCP/TLS, outbound proxies, STUN, SRTP/ZRTP (`zrtpcpp`).
- **Audio Engine:** WASAPI (`baresip/modules/wasapi`), PortAudio, WebRTC AEC, Speex, Opus, G.711, G.722, GSM, call recording (WAV/Opus).
- **Call Management:** Multiple simultaneous calls, Hold/Resume, Mute, DTMF, Call History, Contacts (CSV/XML import).
- **System Integration:** System tray icon & incoming call tray notifier (`FormTrayNotifier`), global hotkeys, `tel:`/`sip:` URI/command-line dialing, autostart.
- **Extensibility (Secondary):** Lua scripting (`tSIP/scripting/`) and native phone plugins (`tSIP/phone/`). *(Lower priority than core FreePBX calling/BLF/transfer workflow; evaluate in later phases).*
