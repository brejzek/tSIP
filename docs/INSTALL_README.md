# CWS Softphone v0.5.1 (Windows 11 x64)

CWS Softphone is a modern Windows WinUI 3 SIP softphone (based on the tSIP project) with a portable C/C++ SIP core (`baresip`/`re`/`rem` + OpenSSL 3.x).

## System Requirements & Prerequisites

- **Operating System**: Windows 11 x64 (or Windows 10 x64 1809+)
- **Required Runtime**: **Microsoft Visual C++ 2015–2022 Redistributable (x64)**
  - Download from Microsoft (`vc_redist.x64.exe`) if not already installed.
- **Bundled App-Local Runtimes**: Windows App SDK 1.6 and OpenSSL 3.x (`libssl-4-x64.dll`, `libcrypto-4-x64.dll`) are included alongside `tsip_winui.exe` — Visual Studio is **not** required.
- **Code Signing Notice**: Release binaries and the installer are **unsigned**; Windows SmartScreen may prompt on first launch.

## Installation

### Option 1: Per-User Windows Installer (`CWS-Softphone-0.5.1-win64-setup.exe`)
1. Run `CWS-Softphone-0.5.1-win64-setup.exe` (no administrator privileges required).
2. Upgrading from **tSIP v0.4.0 / CWS Softphone v0.5.0** installs in place and preserves all existing SIP accounts, Windows Credential Manager passwords, Sidecar layouts, personal contacts, and call history in `%LOCALAPPDATA%\tSIP\`.

### Option 2: Portable ZIP (`CWS-Softphone-0.5.1-win64-portable.zip`)
1. Extract the entire ZIP archive to a folder (keeping all DLLs, `resources.pri`, `Assets\`, and locale folders together).
2. Run `tsip_winui.exe`.

## Key Features in v0.5.x

- **Voicemail & MWI**: One-click Voicemail button (`*97` default, customizable per account in Settings), SIP `message-summary` SUBSCRIBE/unsolicited NOTIFY unread badge, and optional desktop notifications.
- **Independent Volumes & Notification Output**: Separate **Call Speaker Volume** (0–100%, never alters global Windows master volume) and **Ringtone Volume**, plus independent device selection for **Microphone / Input**, **Call Speaker / Output**, and **Ringtone & Notification Output**.
- **Sidecar (BLF + Speed Dial)**: Two-column drag-and-drop Sidecar supporting both monitored **BLF** keys and subscription-free **Speed Dial** keys.
- **Shared Company Directory (Read-Only CSV)**:
  - Configure a local or UNC path (e.g. `\\server\share\CWS\phonebook.csv`) in **Settings → Shared Company Directory**.
  - Uses your existing Windows/AD share permissions (no SMB credentials stored).
  - Caches last-known-good contacts locally in `%LOCALAPPDATA%\tSIP\company_contacts_cache.json` with mtime/size and SHA-256 change detection, 5-minute background refresh, network/resume refresh, and protection against partial/malformed CSVs.
  - **Admin Note**: When updating a production shared CSV file, write to a temporary file and atomically rename/replace the target CSV rather than editing in place.
- **System Tray Support**: Closing the main window minimizes to the Windows notification area by default while keeping SIP registration, BLF, ringing, and notifications active. Configure Close Behavior, Start Minimized, and Launch at Windows Sign-in under **Settings → General & System Tray**.
- **Diagnostics in Settings**: Verbose SIP trace toggle (15-minute auto-off), live registration/MWI/RTP/network summary, Copy Sanitized Diagnostics, Export Diagnostic Bundle, and Open Log Folder.

## User Data Location

- Settings, Sidecar layout, Personal Contacts, Company Cache, Call History, and Logs: `%LOCALAPPDATA%\tSIP\`
- SIP Passwords: Windows Credential Manager (`tSIP:...`)
- Uninstalling **CWS Softphone** removes program files only and preserves your configuration, contacts, history, and credentials.
