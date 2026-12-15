# tSIP Milestones 4A + 4B — Integrated Phonebook & Persistent Call History Results

**Date:** 2026-12-15  
**Scope:** Integrated Contacts (Phonebook), RFC 4180 CSV Import/Export, Deterministic `tsip_core` Call Outcome Tracking (ABI v4), Persistent Call History, Shared Contact Matching, Optional Contact-to-BLF Workflow, and Adaptive Three-Panel Workspace UI.  
**PBX Baseline:** UDP/RTP FreePBX setup preserved untouched.

---

## 1. Summary of Implemented Deliverables

1. **Workspace UI (`tsip_winui/MainWindow.xaml`, `MainWindow.xaml.h/.cpp`):**
   - Added **Contacts** (`ContactsBtn`) and **History** (`HistoryBtn` with live `HistoryMissedBadge`) buttons to the header bar.
   - Populated the existing collapsible `WorkspacePanel` (`Grid.Column="2"`) with `Contacts` and `History` tabs and a close button.
   - Collapsed by default (`workspace_expanded=false`); remembers `workspace_expanded` and `workspace_tab` across restarts in `settings.json`.
   - At `>= 1120 px`, docks `WorkspacePanel` at `340 px` without changing `PhoneColDef` (`308/336 px`) or `SidecarColDef` (`MaxWidth=780`). At `< 1120 px`, adaptively overlays `WorkspacePanel` over the center column so the Dialer stays usable without interrupting active calls.
   - Empty states contain clear user guidance with zero fake/placeholder records.

2. **Local Phonebook (`tsip_winui/PhonebookModel.h`):**
   - Stores `id`, `display_name`, `company`, `department`, `email`, multi-number entries (`label`, `number`, `is_internal`), and `created_utc_ms`/`updated_utc_ms`.
   - Persisted atomically in `%LOCALAPPDATA%\tSIP\phonebook.json` (`schema_version: 1`, UTF-8 BOM safe, corrupt-file quarantine/recovery), completely separate from `settings.json` and BLF subscriptions.
   - Supports Add, Edit, Delete (with confirmation), Search (name, company, department, email, raw/normalized numbers), Click-to-call (reusing `m_controller.Dial` and respecting active-call rules), and Copy number.

3. **RFC 4180 CSV Import & Export (`tsip_winui/PhonebookModel.h`, `MainWindow.xaml.cpp`):**
   - Full RFC 4180 quoting/escaping (commas, `""` quotes, embedded newlines) and UTF-8 / UTF-8 BOM handling.
   - Round-trippable multi-number export (`Display Name,Company,Department,Email,Extension,Work,Mobile,Other,Additional Numbers`) and common header alias recognition.
   - Native Windows Open/Save pickers, pre-import preview (valid, duplicate, skipped, invalid counts), and Duplicate Handling (`Skip`, `Update`, `Keep Both`). Excludes all credentials.

4. **Deterministic Call Outcome Model (`tsip_core/include/tsip_core.h`, `tsip_core/src/tsip_core.cpp`):**
   - Bumped `TSIP_CORE_API_VERSION` to `4` (additive fields in `tsip_event_t::data::call`: `direction`, `disposition`, `started_utc_ms`, `connected_utc_ms`, `ended_utc_ms`).
   - Added `tsip_call_direction_t` (`UNKNOWN`, `INBOUND`, `OUTBOUND`) and `tsip_call_disposition_t` (`UNKNOWN`, `ANSWERED`, `MISSED`, `DECLINED`, `CALLER_CANCELED`, `OUTBOUND_CANCELED`, `FAILED`, `ANSWERED_ELSEWHERE`).
   - Exported `tsip_core_classify_call_outcome(...)`: distinguishes local Decline vs remote `CANCEL` (487) vs Missed (408/480/timeout) vs Answered Elsewhere (`Reason: Call completed elsewhere`) vs Failed, preserving `UNKNOWN` when protocol info is insufficient.
   - Preserves first `connected_utc_ms` across hold/resume and keeps duplicate `TSIP_CALL_CLOSED` guards intact.

5. **Persistent Call History & UI (`tsip_winui/CallHistoryModel.h`, `MainWindow.xaml.cpp`):**
   - Persisted atomically on a dedicated background writer thread (`DirectoryWriterLoop`) in `%LOCALAPPDATA%\tSIP\call_history.json` (default cap: `1,000` records, UTC timestamps, UID deduplication, corruption recovery, preserved across settings imports).
   - Displays localized Windows date/time, direction/disposition icons, connected duration, live contact lookup name (retaining raw `peer_uri` / `peer_display`), filters (`All Calls`, `Missed`, `Incoming`, `Outgoing`), search, One-click Redial, Copy, `Open Contact` / `Add Contact`, and Clear History (with confirmation).
   - `MissedCount()` counts strictly `TSIP_CALL_DISP_MISSED` (never canceled, declined, or answered-elsewhere).

6. **Shared Contact Matching & Optional Contact-to-BLF (`tsip_winui/ContactMatching.h`, `MainWindow.xaml.cpp`):**
   - Matches internal extensions exactly, preserves SIP `user@domain` distinctions, normalizes ordinary phone numbers (`>= 7` digits) without stripping PBX prefixes or assuming NANP, and returns `Ambiguous` when multiple contacts match.
   - `Add Ext <ext> to BLF` respects Locked mode, allows choosing an empty slot or confirming overwrite of an occupied slot, preserves stable key IDs, and reconnects only if `SubscriptionSetChanged()` is true.

---

## 2. Verification Matrix

| Feature | Verification Level | Evidence |
|---|---|---|
| **Call Outcome Classification (`tsip_core` ABI v4)** | **Unit-tested** + **Integration-tested** (loopback) | `tsip_core_unit_tests` (`test_m4_call_outcome_classification_and_metadata`) |
| **Phonebook CRUD, Search, Persistence & Corruption Recovery** | **Unit-tested** + **GUI-tested** | `tsip_winui_phonebook_history_tests` + `scripts/test_m4ab_workspace_uia.ps1` |
| **RFC 4180 CSV Import/Export & Duplicate Policies** | **Unit-tested** | `tsip_winui_phonebook_history_tests` |
| **Contact Matching & Ambiguity Detection** | **Unit-tested** | `tsip_winui_phonebook_history_tests` |
| **Call History Persistence, Retention, UID Dedup, Missed Count & Live Lookup** | **Unit-tested** | `tsip_winui_phonebook_history_tests` |
| **Contact-to-BLF Slot Rules** | **Unit-tested** + **Implemented** in WinUI | `tsip_winui_phonebook_history_tests` + `MainWindow::OpenAddToBlfDialog` |
| **Workspace Open/Close, Tab Switching, Persistence & Bounded Sizing** | **GUI-tested** (`Release\|x64`) | `scripts/test_m4ab_workspace_uia.ps1` + `scripts/test_m3a4_responsive_uia.ps1` |
| **Live FreePBX Call Outcomes, Redial & BLF** | **Pending Manual FreePBX Verification** | Checklist below (not claimed from mock events) |

---

## 3. Build, CTest & UIA Results

- **`build_m1\ALL_BUILD.vcxproj` (`Debug|x64` & `Release|x64`):** Succeeded (`0` errors).
- **`tsip_winui\tsip_winui.vcxproj` (`Debug|x64` & `Release|x64`):** Succeeded (`0` errors).
- **CTest (`7/7` Passed in Debug `38.86 s` and Release `38.96 s`):**
  - `tsip_core_smoke`, `tsip_core_unit_tests`, `tsip_winui_audio_tests`, `tsip_winui_blf_tests`, `tsip_winui_sound_tests`, `tsip_winui_phonebook_history_tests`, `tsip_winui_security_tests`.
- **Milestone 3A.4 Responsive UIA (`scripts/test_m3a4_responsive_uia.ps1` on `Release|x64`):** `ALL MILESTONE 3A.4 RESPONSIVE & DENSITY UIA TESTS PASSED`.
- **Milestone 4A+4B Workspace UIA (`scripts/test_m4ab_workspace_uia.ps1` on `Release|x64`):** `ALL MILESTONE 4A+4B WORKSPACE UIA TESTS PASSED`.

### Workspace Layout Overlap Fix (Root Cause & Verification)
- **Root Cause:** In the initial Milestone 4A/4B `UpdateResponsiveLayout()`, when `m_workspace_expanded == true` below `1120 epx`, `WorkspacePanel` was moved to `Grid.Column="1"` while `SidecarPanel` remained `Visibility::Visible` in `Grid.Column="1"`, causing both translucent Fluent cards to render on top of each other. Additionally, `SetWorkspaceExpanded()` passed physical `AppWindow().Size().Width` instead of effective pixels (`RootGrid().ActualWidth()`).
- **Fix Implemented (`MainWindow.xaml`, `MainWindow.xaml.h`, `MainWindow.xaml.cpp`):**
  - **Wide Desktop (`>= 1200 epx`):** Three independent Grid columns (`PhoneColDef` `336 px`, `SidecarColDef` `420..780 px`, `WorkspaceColDef` `340 px`).
  - **Normal / Compact (`740..1199 epx`):** Phone + exclusive center region (`SidecarPanel` is set to `Visibility::Collapsed` whenever `WorkspacePanel` is shown in `Grid.Column="1"`), with an explicit `← BLF` (`WorkspaceBackToBlfBtn`) return button.
  - **Very Narrow (`< 740 epx`):** Single-panel mode (Dialer OR Workspace with `← Dialer` return button).
  - `SetWorkspaceExpanded()` now uses `RootGrid().ActualWidth()` (`m_last_window_width` fallback).
- **Verified Bounding-Rectangle & Screenshot Evidence (`Release|x64`):**
  - `900×650`: `SidecarPanel` hidden, zero overlap (`PhonePanel` vs `WorkspacePanel`), `← BLF` restores `SidecarPanel` ([m4ab_contacts_900x650.png](file:///c:/Dev/tSIP/docs/screenshots/m4ab_contacts_900x650.png), [m4ab_history_900x650.png](file:///c:/Dev/tSIP/docs/screenshots/m4ab_history_900x650.png)).
  - `1100×750`: `SidecarPanel` hidden, zero overlap ([m4ab_contacts_1100x750.png](file:///c:/Dev/tSIP/docs/screenshots/m4ab_contacts_1100x750.png), [m4ab_history_1100x750.png](file:///c:/Dev/tSIP/docs/screenshots/m4ab_history_1100x750.png)).
  - `1920×1080`: All three panels simultaneously visible with zero pairwise overlap (`Phone=336 px`, `Sidecar=780 px`, `Workspace=340 px`) ([m4ab_contacts_1920x1080.png](file:///c:/Dev/tSIP/docs/screenshots/m4ab_contacts_1920x1080.png), [m4ab_history_1920x1080.png](file:///c:/Dev/tSIP/docs/screenshots/m4ab_history_1920x1080.png)).
  - Dynamic resize `1920×1080 <-> 900×650` with Contacts/History open produces zero overlap and zero SIP/BLF log activity.

---

## 4. Manual FreePBX Acceptance Checklist (UDP/RTP)

1. [ ] **Incoming Answered Call:** Answer inbound call, confirm `Answered` + duration in History.
2. [ ] **Outgoing Answered Call:** Dial outbound, confirm `Answered` + duration in History.
3. [ ] **Missed Inbound Call:** Let inbound call ring until timeout, confirm `Missed` + Missed badge increments.
4. [ ] **Local Reject / Decline:** Click Decline on inbound call, confirm `Declined` (NOT counted as Missed).
5. [ ] **Remote Caller Cancels:** Caller hangs up before answer, confirm `Caller Canceled` (NOT counted as Missed).
6. [ ] **Outbound No-Answer / Busy Destination:** Confirm `Canceled` (local cancel) or `Failed` (busy/486).
7. [ ] **Blind Transfer, Attended Transfer & Call Parking:** Confirm transfers work unchanged and log cleanly.
8. [ ] **Contact Click-to-Call & History Redial:** Dial from Contacts and Redial from History.
9. [ ] **History Caller Identification:** Add/rename contact and verify History updates displayed name live while keeping raw caller ID.
10. [ ] **Restart Persistence & CSV Import/Export:** Export contacts to CSV, restart app, verify Contacts, History, and Workspace preference persist.
