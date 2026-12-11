# tSIP Current Architecture

## Overview

tSIP is a native 32-bit Windows SIP softphone written in C++ and C, built with **Borland Developer Studio 2006 / Turbo C++ Explorer 2006 (Win32 VCL)**. Its SIP, media, and RTP/SRTP/ZRTP engine is based on **Creytiv `re` / `rem` / `baresip`** (embedded in-tree and statically linked), wrapped by a thin C++ User Agent layer (`tSIP/ua/`) and driven by a Borland VCL desktop GUI (`tSIP/FormMain.cpp` and ~25 other VCL forms).

---

## High-Level Architecture

```
+-------------------------------------------------------------------+
|                        VCL UI Thread                              |
|  tSIP.cpp (WinMain) -> TfrmMain (FormMain.cpp)                    |
|   - Dialpad, Call Controls, Tabs (Dialpad / Contacts / History)   |
|   - ProgrammableButtons -> TfrmButtonContainer ->                 |
|     TProgrammableButton (TPanel subclass)                         |
|   - TTimer (tmrCallbackPoll) polls CallbackQueue                  |
+-------------------------------+-----------------------------------+
                                |
        ControlQueue (cmds)     |     CallbackQueue (events)
        [VCL AnsiString]        |     [VCL AnsiString + structs]
                                v
+-------------------------------------------------------------------+
|                   UA Worker Thread (UaMain.cpp)                   |
|  Ua (TThread) -> re_main() event loop                             |
|   - Account allocation & SIP registration (ua_alloc / ua_register)|
|   - Call control (MakeCall, Answer, Transfer, TransferReplace)    |
|   - BLF / dialog-info & presence subscriptions (contact_add)      |
|   - Custom baresip modules: dialog_info, presence, mwi, wasapi,   |
|     webrtc_aec, gzrtp, portaudio, opus, etc.                      |
+-------------------------------+-----------------------------------+
                                |
                                v
+-------------------------------------------------------------------+
|                 C Protocol & Media Stack                          |
|  re (SIP/SDP/DNS/TLS/Timers) + rem (Audio/Video buffers/resamp)   |
|  + baresip + codecs + OpenSSL 1.1 + PortAudio/WASAPI + ZRTPCPP    |
+-------------------------------------------------------------------+
```

---

## Core Subsystems & Important Source Files

### 1. Application Entry Point & Lifecycle
- [`tSIP/tSIP.cpp`](../tSIP/tSIP.cpp): `WinMain` initializes VCL `Application`, resolves profile directory (`Paths::SetProfileDir`), loads JSON settings (`appSettings.Read`), applies branding overrides (`Branding::fixedSettings`), initializes translation, and instantiates all VCL forms (`USEFORM(...)` macros) and `TdmButtons`.
- [`tSIP/Paths.cpp`](../tSIP/Paths.cpp): Resolves the profile directory (defaults to executable directory) and config file path (`<exeName>.json`).

### 2. SIP Engine & Thread Bridge (`tSIP/ua/`)
- [`tSIP/ua/UaMain.h`](../tSIP/ua/UaMain.h) & [`tSIP/ua/UaMain.cpp`](../tSIP/ua/UaMain.cpp):
  - `Ua` singleton manages a VCL `TThread` running `re_main(signal_handler, control_handler)` (line 1736).
  - **SIP Registration:** `ua_init(...)` (line 879) initializes baresip; accounts are created via `ua_alloc(uap, buf, pwd, cuser)` (line 455) using account config from `UaConf::Account`.
  - **Command Dispatch:** Processes `Command` items from `ControlQueue`: `CALL`, `ANSWER`, `HANGUP`, `TRANSFER` (`call_transfer`), `TRANSFER_REPLACE` (`call_replace_transfer`), `HOLD`, `MUTE`, `SEND_DIGIT`, `REREGISTER`, `UNREGISTER`, `RESUBSCRIBE`, etc.
  - **Event Callbacks:** Registers baresip handlers (`dialog_info_handler`, `presence_handler`, `unsolicited_mwi_handler`, `unsolicited_event_talk_handler`, UA/call state callbacks) which push `Callback` objects onto `CallbackQueue`.
- [`tSIP/ua/ControlQueue.h`](../tSIP/ua/ControlQueue.h) & [`tSIP/ua/ControlQueue.cpp`](../tSIP/ua/ControlQueue.cpp): Thread-safe command queue from UI to UA thread. **Note:** Public method signatures use VCL `AnsiString`.
- [`tSIP/ua/Callback.h`](../tSIP/ua/Callback.h) & [`tSIP/ua/CallbackQueue.h`](../tSIP/ua/CallbackQueue.h): Thread-safe event queue from UA thread to UI thread (`CALL_STATE`, `REG_STATE`, `DLG_INFO_STATE`, `PRESENCE_STATE`, `MWI_STATE`, etc.). **Note:** Uses `<System.hpp>` and `AnsiString`.
- [`tSIP/ua/UaConf.h`](../tSIP/ua/UaConf.h) & [`tSIP/ua/UaConf.cpp`](../tSIP/ua/UaConf.cpp): Pure C++ (`std::string`, `std::vector`, `stdint.h`, plus Borland `<mem.h>`) configuration model for SIP accounts, contacts/subscriptions, audio/video devices, codecs, and network/TLS settings.
- [`tSIP/ua/Calls.h`](../tSIP/ua/Calls.h) & [`tSIP/ua/Call.h`](../tSIP/ua/Call.h): Tracks active call objects (`uid`, state, connected flag, remote party, codec, recording, etc.).

### 3. BLF Subscriptions, `NOTIFY` Handling, and Status Display
- [`baresip/modules/dialog_info/`](../baresip/modules/dialog_info/): Custom in-tree baresip module (`dialog_info.c`, `dialog_info_subscriber.c`, `dialog_info_notifier.c`).
  - Subscribes to `Event: dialog` (`application/dialog-info+xml`, RFC 4235) using `sxmlc` XML parser.
  - Maps XML `<state>` into `enum dialog_info_status` (`baresip/include/baresip_dialog_info_status.h`):
    - `DIALOG_INFO_UNKNOWN` (not subscribed / failed / unavailable)
    - `DIALOG_INFO_TERMINATED` (idle / available)
    - `DIALOG_INFO_EARLY` (ringing)
    - `DIALOG_INFO_CONFIRMED` (busy / in-call)
  - Captures `dialog_data` (`direction`, `identity`, `identity_display`, `status`).
- [`tSIP/buttons/ProgrammableButtons.cpp`](../tSIP/buttons/ProgrammableButtons.cpp): `UpdateContacts(std::vector<UaConf::Contact> &contacts)` (line 299) scans configured `Button::BLF` and `Button::PRESENCE` buttons, deduplicates by `(number, accountId)`, and populates `UaConf::Contact` entries with `sub_dialog_info = true`.
- [`tSIP/ua/UaMain.cpp`](../tSIP/ua/UaMain.cpp):
  - Registers each contact via `contact_add(&c, &pl_addr, i, dialog_info_handler, presence_handler)` (line 1106) with `;dlginfo=p2p;dlginfo_expires=...`.
  - `dialog_info_handler` forwards `dialog_data` to `UA_CB->ChangeDlgInfoState(id, ddata, ddata_cnt)` (line 487).
- [`tSIP/FormMain.cpp`](../tSIP/FormMain.cpp): `tmrCallbackPollTimer` (line 1907) dequeues `Callback::DLG_INFO_STATE` (line 2582), selects the preferred dialog entry (`DIALOG_INFO_PREFERRED_FIRST`, `_EARLY`, or `_CONFIRMED`), and updates matching `TProgrammableButton` instances via `TProgrammableButton::SetState(...)`.

### 4. Transfers (Blind & Attended)
- **Blind Transfer:**
  - `TfrmMain` button click handler (`FormMain.cpp` lines 3221–3223, 3236–3237, 3268–3280) calls `UA->Transfer(call->uid, target)` -> `Command::TRANSFER` -> `call_transfer(cmdCall, cmd.target.c_str())` (`UaMain.cpp` line 1325), which sends SIP `REFER`.
- **Attended Transfer:**
  - `FormMain.cpp` (`Button::ATTENDED_TRANSFER`, lines 3283–3325): Requires 2 simultaneous `CALL_STATE_ESTABLISHED` calls and invokes `UA->TransferReplace(call->uid, secondCall->uid)` -> `Command::TRANSFER_REPLACE` -> `call_replace_transfer(cmdCall, replaceCall)` (`UaMain.cpp` line 1334), which sends SIP `REFER` with `Replaces` header.
  - BLF buttons support `blfActionDuringCall` (`ButtonConf.h` lines 143–152):
    - `BLF_IN_CALL_NONE`
    - `BLF_IN_CALL_DTMF`
    - `BLF_IN_CALL_TRANSFER` (blind transfer on click)
    - `BLF_IN_CALL_MAKE_ANOTHER_CALL` (initiates second call for attended transfer/conference)
    - `BLF_IN_CALL_TRANSFER_OR_MAKE_ANOTHER_CALL` (blind transfer by default, or second call when `Ctrl` is held)

### 5. Programmable Buttons & Main Window UI
- [`tSIP/FormMain.h`](../tSIP/FormMain.h) & [`tSIP/FormMain.cpp`](../tSIP/FormMain.cpp): Main VCL `TForm`. Contains `pnlCallControls` (URI combo box, call/hangup/transfer/volume controls), `pnlMain` with `TPageControl pcMain` (`tsDialpad`, `tsContacts`, `tsHistory`), and `TfrmButtonContainer` panels for programmable buttons.
- [`tSIP/buttons/ProgrammableButtons.h`](../tSIP/buttons/ProgrammableButtons.h) & `.cpp`: Manages `BASIC_PANEL_CONSOLE_BTNS` (15) + `EXTRA_BTNS` (200) = 215 total button slots, persisted as a JSON array (`btnConf`) in `<exeName>_buttons.json`.
- [`tSIP/buttons/ProgrammableButton.h`](../tSIP/buttons/ProgrammableButton.h) & `.cpp`: Custom `TPanel` subclass (`TProgrammableButton`) rendering up to 2 `TLabel`s, 1 `TImage` (per-state bitmaps `bmpIdle`, `bmpTerminated`, `bmpEarly`, `bmpConfirmed`), custom bevel/frame, and fixed/scaled coordinates (`left`, `top`, `width`, `height`).
- [`tSIP/buttons/ButtonConf.h`](../tSIP/buttons/ButtonConf.h) & [`tSIP/buttons/ButtonType.h`](../tSIP/buttons/ButtonType.h): Defines button types (`SPEED_DIAL`, `BLF`, `PRESENCE`, `DTMF`, `TRANSFER`, `ATTENDED_TRANSFER`, `HOLD`, `REDIAL`, `SCRIPT`, etc.) and per-state BLF number overrides (`blfOverrideIdle`, `blfOverrideTerminated`, `blfOverrideEarly`, `blfOverrideConfirmed`).

### 6. Settings & Persistence
- [`tSIP/Settings.h`](../tSIP/Settings.h) & [`tSIP/Settings.cpp`](../tSIP/Settings.cpp):
  - All application settings are stored as JSON in `<profileDir>\<exeName>.json` (e.g., `tSIP.json`) via `jsoncpp` and `common/SettingsUtils.cpp` (with automatic backup recovery on parse/IO error).
  - Button layouts and BLF configurations are stored separately in `<profileDir>\<exeName>_buttons.json`.
  - Contacts and call history are stored in separate JSON files in the profile directory.
  - **VCL Coupling:** `Settings.h` includes `<System.hpp>` and `<Graphics.hpp>` and uses `AnsiString` in public methods (`Read`, `Write`, `UpdateFromText`) and window geometry/font structs.

### 7. Legacy UI Dependencies vs. Reusable Components
- **Tightly coupled to VCL (cannot be compiled with MSVC as-is):**
  - All `Form*.cpp/.h/.dfm` and `Frame*.cpp/.h/.dfm` files (`VCL` forms, `TForm`, `TPanel`, `TPageControl`, `TTimer`, `TImageList`, etc.).
  - `tSIP/buttons/ProgrammableButton.*`, `ProgrammableButtons.*`, `FormButtonContainer.*`, `ButtonsDataModule.*`.
  - `tSIP/ua/UaMain.cpp/.h` (uses `#include <vcl.h>`, `TThread`, `AnsiString`).
  - `tSIP/ua/ControlQueue.h`, `Callback.h`, `CallbackQueue.h` (use `<System.hpp>`, `AnsiString`).
  - `tSIP/Settings.h/.cpp` (uses `<System.hpp>`, `<Graphics.hpp>`, `AnsiString`).
  - `common/` utilities: mixed — some files are pure Win32/C++, others use VCL types.
- **Pure C / Standard C++ (reusable with minimal or no VCL removal):**
  - `re/`, `rem/`, `baresip/` (C99/C89 libraries; `baresip` modules including `dialog_info`, `wasapi`, `portaudio`, `opus`, `webrtc_aec`, `gzrtp`).
  - `jsoncpp/`, `lua/`, `opus/`, `opusenc/`, `speex/`, `gsm/`, `g722/`, `webrtc/`, `zrtpcpp/`, `portaudio/`.
  - `tSIP/ua/UaConf.h/.cpp` (uses `<mem.h>` and `stdint.h` shim, otherwise standard C++).
  - `tSIP/buttons/ButtonConf.h/.cpp`, `ButtonType.h/.cpp`.
