# Milestone 3A.4 Results — Responsive Desktop Interface and Three-Panel Architecture

## 1. Summary of Changes

### Responsive Three-Panel Layout & Bounded Sizing (`tsip_winui/MainWindow.xaml`, `MainWindow.xaml.h`, `MainWindow.xaml.cpp`)
- **Left Panel — Phone (`PhonePanel`, `PhoneColDef`):**
  - Bounded width (`MinWidth=300`, `MaxWidth=350`; `308 px` below `960 px` window width, `336 px` at normal/maximized sizes).
  - Wrapped in a vertical `ScrollViewer` with `VerticalAlignment="Top"`.
  - Dialer inner `Grid` rows use `Auto, Auto, Auto, Auto`; `DialKeypadGrid` rows are fixed at `54 px` (`KeypadBtn_1` stays `54 eff px` even when maximized at `1920×1080` and `2560×1440`).
- **Center Panel — BLF Sidecar (`SidecarPanel`, `SidecarColDef`):**
  - Bounded `MaxWidth=780` (`MinWidth=420`), preserving the fixed two-column layout at all window sizes without changing column counts or BLF key positions on resize.
  - `SidecarGrid` is top-aligned inside `SidecarScrollViewer` so rows never stretch vertically.
  - Window `SizeChanged` calls `UpdateResponsiveLayout()` without touching `m_sidecar`, `m_controller`, or SIP subscriptions.
- **Right Panel — Collapsible Workspace (`WorkspacePanel`, `WorkspaceColDef`):**
  - Architectural region reserved for Milestone 4A (Phonebook) and Milestone 4B (Call History), collapsed by default (`Width="0"`, `Visibility="Collapsed"`), and auto-collapsed when window width `< 1120 px`. Contains zero placeholder records.

### Sidecar Density, Locked Appearance, and Readability
- **Sidecar Density (`BlfSidecarModel.h`, `ConfigExportImport.h`, `MainWindow.xaml`):**
  - Added `BlfDensity` (`Compact = 44 px`, `Standard = 60 px`, `Large = 76 px`) with `BlfDensityBox` selector in the sidecar legend bar.
  - Persisted in `settings.json` (`blf_sidecar.density`) and included in both **Export/Import BLF Layout** and **Export/Import Full Configuration** (defaulting to `Standard` when omitted in older files).
- **Clean Locked-Mode Appearance:**
  - When locked, empty slots render as transparent, borderless, label-free placeholders (`IsHitTestVisible=false`), preserving exact `(row, col)` grid positions while eliminating visual clutter.
  - When unlocked, empty slots show `"+ Empty Slot"` and accept clicks and drag-and-drop. Save/Cancel automatically return to Locked mode.
- **Improved BLF Readability:**
  - Increased extension-number contrast (`FontWeight::SemiBold`, `Opacity=0.92`), enforced single-line ellipsis truncation on display names (`MaxLines=1`), and added full-name + extension tooltips in Locked Mode.
- **Defensive JSON BOM Handling:** `LoadSettings()` strips an optional UTF-8 BOM before `JsonObject::TryParse`.

---

## 2. Phonebook Architecture Proposal (Milestone 4A)

### Design Principles
- **Separation from BLF:** Contacts are directory records, not SIP `SUBSCRIBE` targets. Editing or importing contacts must never automatically create BLF subscriptions.
- **Local-First with Future Directory Providers:** Define an interface `IPhonebookSource` so Milestone 4A starts with a local JSON/SQLite store (`LocalPhonebookStore`) and later plugs in LDAP/Active Directory/PBX XML directories without changing UI code.

### Proposed Data Model (`tsip_winui/PhonebookModel.h` — future)
```cpp
struct ContactPhoneNumber {
    std::string label;   // "Work", "Mobile", "Extension"
    std::string number;  // Raw dialable extension or E.164 / SIP URI
    bool is_internal{false};
};

struct PhonebookContact {
    std::string id;           // Stable UUID/GUID
    std::string display_name;
    std::string company;
    std::string department;
    std::string email;
    std::vector<ContactPhoneNumber> numbers;
    std::string source_id;    // "local" or future remote directory ID
    bool read_only{false};    // True for centrally managed directories
};
```

### Planned Capabilities & Integration Boundaries
- **CRUD & Search:** Indexed in-memory search over `display_name`, `company`, and normalized digits (`Search(query)`).
- **Click-to-Call:** Invokes the same `MainWindow` dial path (`m_controller.Dial(0, number, uid)`), keeping `tsip_core` completely unaware of contacts.
- **CSV Import/Export:** Pure C++ RFC-4180 CSV parser/writer with column-mapping preview and duplicate-merging rules.
- **Contact-to-BLF Shortcut:** Copies `(display_name, internal_extension)` into an empty slot in `m_sidecar` (prompting if the sidecar is locked or full), then triggers `ConnectWithCurrentConfig` only if `SubscriptionSetChanged` is true.
- **UI Hosting:** Hosted inside `WorkspacePanel` (`SetWorkspaceExpanded(true)`).

---

## 3. Call History Architecture Proposal (Milestone 4B)

### Review of Existing `tsip_core` Call Events (`tsip_core/include/tsip_core.h`)
Currently `tsip_call_event_t` provides `call_uid`, `account_id`, `state` (`TSIP_CALL_INCOMING`, `TSIP_CALL_OUTGOING`, `TSIP_CALL_TRYING`, `TSIP_CALL_RINGING`, `TSIP_CALL_PROGRESS`, `TSIP_CALL_ESTABLISHED`, `TSIP_CALL_CLOSED`), `sip_code`, `peer`, `peer_display`, and `reason`.

**Gap Identified:** Missed vs declined vs canceled vs failed calls cannot be reliably distinguished solely from UI state (e.g., if a call closes before `ESTABLISHED`, the UI does not know whether the local user clicked Decline, the remote caller canceled with `CANCEL`, the call was answered elsewhere (`Reason: Call completed elsewhere`), or a `486`/`404` error occurred).

### Required Core Event Additions for Milestone 4B (Additive, ABI-Safe)
Extend `tsip_call_event_t` (or bump `TSIP_CORE_API_VERSION` in Milestone 4B) with:
- `tsip_call_direction_t direction` (`INBOUND` / `OUTBOUND`) set deterministically by `baresip` `call_is_incoming(call)`.
- `tsip_call_disposition_t disposition` (`ANSWERED`, `MISSED`, `DECLINED`, `CANCELED`, `FAILED`, `ANSWERED_ELSEWHERE`), populated in `tsip_core.cpp` from SIP `Reason` header + `sip_code` + whether `STATE_ESTABLISHED` was ever reached.
- `uint64_t start_epoch_ms`, `uint64_t connect_epoch_ms`, `uint64_t end_epoch_ms` recorded on the core worker thread.

### Proposed Data Model (`tsip_winui/CallHistoryModel.h` — future)
```cpp
struct CallHistoryRecord {
    std::string id;
    std::string direction;     // "inbound" | "outbound"
    std::string disposition;   // "answered" | "missed" | "declined" | "canceled" | "failed" | "answered_elsewhere"
    std::string peer_uri;
    std::string peer_display;
    int sip_code{0};
    std::string reason;
    uint64_t started_utc_ms{0};
    uint64_t connected_utc_ms{0};
    uint64_t ended_utc_ms{0};
    uint32_t duration_sec{0};
};
```
- **Persistence:** Append-only / bounded ring buffer (e.g. last 1,000 records) in `%LOCALAPPDATA%\tSIP\call_history.json` (or SQLite), separate from `settings.json` and excluded from portable configuration exports.
- **UI Hosting:** Hosted inside `WorkspacePanel` with All / Missed / Inbound / Outbound filter tabs, search, and one-click Redial.

---

## 4. Build, Test, and Screenshot Verification

### Builds
- `build_m1\ALL_BUILD.vcxproj` (`Debug|x64` & `Release|x64`): **Succeeded** (0 errors).
- `tsip_winui\tsip_winui.vcxproj` (`Debug|x64`): **Succeeded** (`tsip_winui\build_winui\Debug\x64\tsip_winui.exe`).
- `tsip_winui\tsip_winui.vcxproj` (`Release|x64`): **Succeeded** (`tsip_winui\build_winui\Release\x64\tsip_winui.exe`, exit code `0`).

### CTest (`5/5` Passed in both Debug and Release)
- **Debug (`37.74 s`):** `tsip_core_smoke` (Passed), `tsip_core_unit_tests` (Passed), `tsip_winui_audio_tests` (Passed), `tsip_winui_blf_tests` (Passed), `tsip_winui_sound_tests` (Passed).
- **Release (`37.64 s`):** `tsip_core_smoke` (Passed), `tsip_core_unit_tests` (Passed), `tsip_winui_audio_tests` (Passed), `tsip_winui_blf_tests` (Passed), `tsip_winui_sound_tests` (Passed).

### Live WinUI GUI Interaction Verification (`scripts/test_m3a4_responsive_uia.ps1` on `Debug|x64` and `Release|x64`)
Executed at `96 DPI (100% scaling)` on a `2560×1440` primary display (`ALL MILESTONE 3A.4 RESPONSIVE & DENSITY UIA TESTS PASSED` on both `Debug|x64` and `Release|x64`):
- **900×650:** `PhonePanel` width = `308 px` (≤ 365), `KeypadBtn_1` height = `54 px` (≤ 68), `SidecarPanel` width = `516 px` (≤ 800), BLF positions unchanged.
- **1100×750:** `PhonePanel` width = `336 px`, `KeypadBtn_1` height = `54 px`, `SidecarPanel` width = `688 px`, BLF positions unchanged.
- **1920×1080:** `PhonePanel` width = `336 px`, `KeypadBtn_1` height = `54 px`, `SidecarPanel` width = `780 px`, BLF positions unchanged.
- **2560×1440 (Maximized):** `PhonePanel` width = `336 px`, `KeypadBtn_1` height = `54 px`, `SidecarPanel` width = `780 px`, BLF positions unchanged.
- **Zero SIP/BLF log activity** during window resizing.
- **Density scaling:** `Compact=44 px < Standard=60 px < Large=76 px` measured via UIA.
- **Drag-and-drop verified in all 3 densities:** Locked-mode rejection, Large drag-and-drop, Compact drag-and-drop, Standard swap, and Cancel restore all passed via `SendInput`.

### Display Scaling Disclosure
- Verified live at **100% scaling (96 DPI)** on a `2560×1440` monitor. Higher Windows DPI scaling configurations (125%, 150%, 200%) were not switched/tested on this machine and rely on WinUI 3 effective-pixel (`epx`) layout scaling.

### Before / After Screenshots
- Before (`m3a4_before_*.png`):
  - `docs/screenshots/m3a4_before_900x650.png`
  - `docs/screenshots/m3a4_before_1100x750.png`
  - `docs/screenshots/m3a4_before_1920x1080.png`
  - `docs/screenshots/m3a4_before_2560x1440.png`
- After (`m3a4_after_*.png`):
  - `docs/screenshots/m3a4_after_900x650.png`
  - `docs/screenshots/m3a4_after_1100x750.png`
  - `docs/screenshots/m3a4_after_1920x1080.png`
  - `docs/screenshots/m3a4_after_2560x1440.png`
