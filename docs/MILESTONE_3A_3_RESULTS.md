# Milestone 3A.3 Results — Neutral BLF Sidecar, Drag-and-Drop Repair, and Configuration Import/Export

## 1. Summary of Changes

### Neutral Two-Column BLF Sidecar & Simplified Data Model
- `tsip_winui/MainWindow.xaml`, `tsip_winui/MainWindow.xaml.h`, `tsip_winui/MainWindow.xaml.cpp`:
  - Removed the visible `PEOPLE` / `PARKING` column headings, the `Columns` rename button, and the group selector from `OpenEditKeyDialog`.
  - Any BLF extension, parking slot, or speed-dial key can occupy either column based strictly on `(row, col)` position.
  - Status presentation is neutral across both columns (`Available`, `Ringing`, `Busy`, `Offline`, `Unknown (awaiting PBX)`), preserving the Milestone 3A.1 `TSIP_BLF_UNKNOWN` behavior when FreePBX has not sent an initial `NOTIFY`.
- `tsip_winui/BlfSidecarModel.h`:
  - Updated to `schema_version = 3` where `(row, col)` is authoritative in `ValidateAndRepairLayout`, while preserving backward compatibility when loading older `schema_version = 2` configs with `group` (`"people"` / `"parking"`) or migrating legacy `blfs` arrays (backed up to `settings.json.pre_sidecar.bak`).
  - `BuildUniqueSubscriptionEntries` & `SubscriptionSetChanged` keep SIP `SUBSCRIBE` identity separate from screen position.

### WinUI 3 Drag-and-Drop Root Cause & Repair
- **Confirmed Root Causes:**
  1. Placing `CanDrag(true)` on a WinUI `Button` caused `ButtonBase::OnPointerPressed` to capture the pointer and suppress drag initiation.
  2. Even on a `Border`, WinUI 3's OLE-backed `CanDrag(true)` / `DragStarting` did not fire in unpackaged `tsip_winui` (`[BLF_DND] DragStart` was never emitted).
  3. Under `PointerPressed`/`CapturePointer` on individual cards, the parent `ScrollViewer` (`DirectManipulation`) stole pointer capture on vertical drags (`PointerCaptureLost`).
- **Fix Implemented:**
  - Replaced draggable `Button`s in Unlocked Mode with `Border` cards (`ManipulationModes::None`, drag grip icon, stable `key_id` tracking) and added a `SidecarDragOverlay` `Canvas` (`SidecarDragGhost`) inside `SidecarScrollViewer`.
  - `card.PointerPressed` disables vertical scrolling on `SidecarScrollViewer` during the gesture; `SidecarGrid` handles `PointerMoved`, `PointerReleased`, and `PointerCanceled` (with `RootGrid().PointerReleased` canceling out-of-grid drops).
  - Highlights valid drop targets, rejects self/out-of-grid drops, suppresses accidental edit/call clicks during/right after drag (`250 ms` guard), and defers `ScheduleSidecarRebuild()` via `DispatcherQueue`.

### BLF Layout & Full Configuration Import/Export
- `tsip_winui/ConfigExportImport.h` (pure C++17, zero Windows/WinRT headers):
  - `ExportBlfLayoutJson` & `ExportFullConfigJson` produce readable, versioned (`schema_version = 3`) JSON files.
  - **Security exclusions:** SIP passwords, tokens, credential secrets, and machine-specific Windows audio endpoint IDs (`mic_id`, `speaker_id`, `ringtone_device_id`) are never exported and are stripped with a warning if present in an untrusted import file.
  - `ParseAndValidateBlfLayoutImport` & `ParseAndValidateFullConfigImport` enforce a `512 KB` file size cap, strict JSON parsing, `config_type` matching, `schema_version` bounds (`1..3`, backward-compatible with v2 `group`), valid extensions, unique key IDs, non-conflicting `(row, col)` positions, and valid account/sound/UI ranges.
  - `BackupSettingsFile` copies existing `settings.json` to `settings.json.pre_import.bak` before applying any confirmed import.
- `tsip_winui/MainWindow.xaml.cpp`:
  - Added **Configuration Import & Export** in Settings using native Windows `IFileSaveDialog` / `IFileOpenDialog`.
  - Added `ShowImportConfirmationDialog` previewing configuration type, schema version, BLF key count, row count, unique subscription count, replaced settings, and security notices.
  - Layout-only imports preserve SIP registration and only reconnect if `SubscriptionSetChanged` is true.
  - Full Configuration imports disconnect if active, preserve the current SIP password and local Windows audio devices, and do **not** auto-connect until the user reviews SIP Account Settings.

---

## 2. Build and Automated Test Results

### Builds
- `build_m1\ALL_BUILD.vcxproj` (`Debug|x64` & `Release|x64`): **Succeeded** (0 errors).
- `tsip_winui\tsip_winui.vcxproj` (`Debug|x64`): **Succeeded** (`tsip_winui\build_winui\Debug\x64\tsip_winui.exe`).
- `tsip_winui\tsip_winui.vcxproj` (`Release|x64`): **Succeeded** (`tsip_winui\build_winui\Release\x64\tsip_winui.exe`).

### CTest (`5/5` Passed in both Debug and Release)
Commands:
```powershell
& "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe" --test-dir build_m1 -C Debug --output-on-failure
& "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe" --test-dir build_m1 -C Release --output-on-failure
```
- **Debug (`36.46 s`):** `tsip_core_smoke` (Passed), `tsip_core_unit_tests` (Passed), `tsip_winui_audio_tests` (Passed), `tsip_winui_blf_tests` (Passed), `tsip_winui_sound_tests` (Passed).
- **Release (`36.40 s`):** `tsip_core_smoke` (Passed), `tsip_core_unit_tests` (Passed), `tsip_winui_audio_tests` (Passed), `tsip_winui_blf_tests` (Passed), `tsip_winui_sound_tests` (Passed).

---

## 3. Verification Breakdown

### Unit-Verified (`tsip_winui_blf_tests` in `tsip_core_test/blf_config_tests.cpp`)
- Legacy migration & fixed-position layout model (move, swap, empty slots without auto-packing, duplicate visual key deduplication, `SubscriptionSetChanged`, validation/repair, 50-cycle edit stress).
- BLF-only export/import round-trip and Full Configuration export/import round-trip.
- Exclusion of SIP passwords, tokens, and Windows audio device IDs from exports, plus stripping/warning on untrusted imports.
- Rejection of malformed JSON, oversized (>512 KB) files, missing fields, unsupported future `schema_version`, wrong `config_type`, duplicate key IDs, and conflicting `(row, col)` positions.
- Backward-compatible v2 import (`group: "parking"` without `col`), `BackupSettingsFile`, and subscription stability on layout-only import.

### Real Windows GUI Pointer-Driven Verified (`scripts/test_blf_drag_drop_uia.ps1`)
Executed via UI Automation + `SendInput` (`MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK`) against **both** `Debug\x64\tsip_winui.exe` and `Release\x64\tsip_winui.exe` (`ALL REAL WINUI DRAG-AND-DROP UIA TESTS PASSED`, `11 s` each):
- **Locked-mode rejection:** Pointer drag from `BlfSlot_r0_c0` to `BlfSlot_r2_c0` while locked leaves both slots unchanged.
- **Occupied → Empty:** Pointer drag moves `Front Desk (101)` from `(0,0)` to `(2,0)` and leaves `(0,0)` empty.
- **Column-to-column move (Left → Right & Right → Left):** Pointer drag moves `Front Desk (101)` across columns (`(2,0) → (2,1)` and `(0,1) → (0,0)`).
- **Occupied → Occupied (Swap):** Pointer drag swaps `Front Desk (101)` and `Park 1 (701)` between `(2,1)` and `(0,1)`.
- **Cancel changes:** Clicking `SidecarCancelBtn` restores the original layout.
- **Save & Restart:** Clicking `SidecarSaveBtn`, closing `tsip_winui.exe`, and relaunching preserves the exact dragged position `(3,1)` and empty `(0,0)`.

### Pending Manual Verification (File Pickers & Live FreePBX)
1. In `tsip_winui\build_winui\Release\x64\tsip_winui.exe`, open Settings → **Configuration Import & Export**:
   - Test **Export BLF Layout** and **Export Full Configuration** via the Windows Save File picker; inspect the saved `.json` files to confirm readability and absence of passwords/audio device IDs.
   - Test **Import BLF Layout** while registered to FreePBX (verify preview dialog, `.pre_import.bak` creation, and no unnecessary SIP reconnect when only positions change).
   - Test **Import Full Configuration** while registered (verify disconnect, password & audio devices preserved, and no auto-connect until you review Settings and connect).
2. Verify live FreePBX BLF state transitions (`Available`, `Ringing`, `Busy`), dialing, Blind/Attended transfers, and incoming call ringtone/notifications remain unaffected after rearranging keys.
