#include "WindowsTrayManager.h"

#include <shellapi.h>
#include <cwchar>

namespace tsip_win32 {

namespace {
constexpr UINT kTrayIconId = 1001;
constexpr UINT kMenuIdOpen = 2001;
constexpr UINT kMenuIdVoicemail = 2002;
constexpr UINT kMenuIdSettings = 2003;
constexpr UINT kMenuIdExit = 2004;
constexpr const wchar_t *kTrayWindowClass = L"CWSSoftphoneTrayHelperWindow";
constexpr const wchar_t *kRunRegSubKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr const wchar_t *kRunValueName = L"CWS Softphone";
} // namespace

WindowsTrayManager::~WindowsTrayManager() {
	Shutdown();
}

bool WindowsTrayManager::Initialize(const TrayCallbacks &callbacks, UINT icon_resource_id) {
	if (m_initialized)
		return true;

	m_callbacks = callbacks;
	HINSTANCE hInst = GetModuleHandleW(nullptr);

	WNDCLASSEXW wc{};
	wc.cbSize = sizeof(wc);
	wc.lpfnWndProc = &WindowsTrayManager::WndProcStatic;
	wc.hInstance = hInst;
	wc.lpszClassName = kTrayWindowClass;
	RegisterClassExW(&wc);

	m_hwnd = CreateWindowExW(
	    0,
	    kTrayWindowClass,
	    L"CWS Softphone Tray",
	    WS_OVERLAPPED,
	    0, 0, 0, 0,
	    nullptr,
	    nullptr,
	    hInst,
	    this);
	if (!m_hwnd) {
		return false;
	}

	m_taskbar_created_msg = RegisterWindowMessageW(L"TaskbarCreated");
	m_icon = static_cast<HICON>(LoadImageW(
	    hInst,
	    MAKEINTRESOURCEW(icon_resource_id),
	    IMAGE_ICON,
	    GetSystemMetrics(SM_CXSMICON),
	    GetSystemMetrics(SM_CYSMICON),
	    LR_DEFAULTCOLOR));
	if (!m_icon) {
		m_icon = LoadIconW(nullptr, IDI_APPLICATION);
	}

	AddTrayIcon();
	m_initialized = true;
	return true;
}

void WindowsTrayManager::Shutdown() {
	if (!m_initialized && !m_hwnd)
		return;
	RemoveTrayIcon();
	if (m_icon) {
		DestroyIcon(m_icon);
		m_icon = nullptr;
	}
	if (m_hwnd) {
		DestroyWindow(m_hwnd);
		m_hwnd = nullptr;
	}
	m_initialized = false;
}

void WindowsTrayManager::SetTooltip(const std::wstring &tip) {
	m_tooltip = tip.empty() ? L"CWS Softphone" : tip;
	if (!m_hwnd || !m_icon_added)
		return;
	NOTIFYICONDATAW nid{};
	nid.cbSize = sizeof(nid);
	nid.hWnd = m_hwnd;
	nid.uID = kTrayIconId;
	nid.uFlags = NIF_TIP;
	wcsncpy_s(nid.szTip, m_tooltip.c_str(), _TRUNCATE);
	Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void WindowsTrayManager::AddTrayIcon() {
	if (!m_hwnd)
		return;
	NOTIFYICONDATAW nid{};
	nid.cbSize = sizeof(nid);
	nid.hWnd = m_hwnd;
	nid.uID = kTrayIconId;
	nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
	nid.uCallbackMessage = m_tray_callback_msg;
	nid.hIcon = m_icon;
	wcsncpy_s(nid.szTip, m_tooltip.c_str(), _TRUNCATE);
	if (Shell_NotifyIconW(NIM_ADD, &nid)) {
		m_icon_added = true;
	}
}

void WindowsTrayManager::RemoveTrayIcon() {
	if (!m_hwnd || !m_icon_added)
		return;
	NOTIFYICONDATAW nid{};
	nid.cbSize = sizeof(nid);
	nid.hWnd = m_hwnd;
	nid.uID = kTrayIconId;
	Shell_NotifyIconW(NIM_DELETE, &nid);
	m_icon_added = false;
}

void WindowsTrayManager::ShowContextMenu() {
	if (!m_hwnd)
		return;
	HMENU menu = CreatePopupMenu();
	if (!menu)
		return;

	AppendMenuW(menu, MF_STRING, kMenuIdOpen, L"Open CWS Softphone");
	AppendMenuW(menu, MF_STRING, kMenuIdVoicemail, L"Voicemail");
	AppendMenuW(menu, MF_STRING, kMenuIdSettings, L"Settings");
	AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
	AppendMenuW(menu, MF_STRING, kMenuIdExit, L"Exit");
	SetMenuDefaultItem(menu, kMenuIdOpen, FALSE);

	POINT pt{};
	GetCursorPos(&pt);
	SetForegroundWindow(m_hwnd);
	const UINT cmd = static_cast<UINT>(TrackPopupMenu(
	    menu,
	    TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
	    pt.x, pt.y, 0, m_hwnd, nullptr));
	PostMessageW(m_hwnd, WM_NULL, 0, 0);
	DestroyMenu(menu);

	if (cmd == kMenuIdOpen && m_callbacks.on_open) {
		m_callbacks.on_open();
	} else if (cmd == kMenuIdVoicemail && m_callbacks.on_voicemail) {
		m_callbacks.on_voicemail();
	} else if (cmd == kMenuIdSettings && m_callbacks.on_settings) {
		m_callbacks.on_settings();
	} else if (cmd == kMenuIdExit && m_callbacks.on_exit) {
		m_callbacks.on_exit();
	}
}

LRESULT CALLBACK WindowsTrayManager::WndProcStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
	if (msg == WM_NCCREATE) {
		auto *cs = reinterpret_cast<CREATESTRUCTW *>(lParam);
		auto *self = reinterpret_cast<WindowsTrayManager *>(cs->lpCreateParams);
		SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
		return DefWindowProcW(hwnd, msg, wParam, lParam);
	}
	auto *self = reinterpret_cast<WindowsTrayManager *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
	if (self) {
		return self->HandleMessage(hwnd, msg, wParam, lParam);
	}
	return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT WindowsTrayManager::HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
	if (m_taskbar_created_msg != 0 && msg == m_taskbar_created_msg) {
		m_icon_added = false;
		AddTrayIcon();
		return 0;
	}
	if (msg == m_tray_callback_msg) {
		const UINT ev = LOWORD(lParam);
		if (ev == WM_LBUTTONDBLCLK) {
			if (m_callbacks.on_open)
				m_callbacks.on_open();
			return 0;
		}
		if (ev == WM_RBUTTONUP || ev == WM_CONTEXTMENU) {
			ShowContextMenu();
			return 0;
		}
		return 0;
	}
	if (msg == WM_POWERBROADCAST) {
		if (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND) {
			if (m_callbacks.on_resume)
				m_callbacks.on_resume();
		}
		return TRUE;
	}
	if (msg == WM_QUERYENDSESSION) {
		return TRUE;
	}
	if (msg == WM_ENDSESSION) {
		if (wParam != 0 && m_callbacks.on_system_shutdown) {
			m_callbacks.on_system_shutdown();
		}
		return 0;
	}
	return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool WindowsTrayManager::SetLaunchAtSignIn(bool enable, std::string *err_out) {
	HKEY hKey = nullptr;
	LSTATUS st = RegCreateKeyExW(HKEY_CURRENT_USER, kRunRegSubKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &hKey, nullptr);
	if (st != ERROR_SUCCESS) {
		if (err_out)
			*err_out = "RegCreateKeyExW failed (" + std::to_string(st) + ")";
		return false;
	}
	if (enable) {
		wchar_t exePath[MAX_PATH]{};
		DWORD n = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
		if (n == 0 || n >= MAX_PATH) {
			RegCloseKey(hKey);
			if (err_out)
				*err_out = "GetModuleFileNameW failed";
			return false;
		}
		std::wstring val = std::wstring(L"\"") + exePath + L"\" --minimized";
		st = RegSetValueExW(
		    hKey,
		    kRunValueName,
		    0,
		    REG_SZ,
		    reinterpret_cast<const BYTE *>(val.c_str()),
		    static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t)));
	} else {
		st = RegDeleteValueW(hKey, kRunValueName);
		if (st == ERROR_FILE_NOT_FOUND)
			st = ERROR_SUCCESS;
	}
	RegCloseKey(hKey);
	if (st != ERROR_SUCCESS) {
		if (err_out)
			*err_out = "Registry update failed (" + std::to_string(st) + ")";
		return false;
	}
	return true;
}

bool WindowsTrayManager::IsLaunchAtSignInEnabled() {
	HKEY hKey = nullptr;
	if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunRegSubKey, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS) {
		return false;
	}
	DWORD type = 0;
	DWORD cb = 0;
	LSTATUS st = RegQueryValueExW(hKey, kRunValueName, nullptr, &type, nullptr, &cb);
	RegCloseKey(hKey);
	return (st == ERROR_SUCCESS && type == REG_SZ && cb > sizeof(wchar_t));
}

} // namespace tsip_win32
