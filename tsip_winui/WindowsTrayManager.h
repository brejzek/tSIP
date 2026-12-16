#pragma once

#include <functional>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace tsip_win32 {

enum class TrayCloseDecision {
	ExitApp = 0,
	HideToTray = 1
};

inline TrayCloseDecision DecideWindowCloseAction(bool close_to_tray, bool force_exit, bool system_shutdown) {
	if (system_shutdown || force_exit || !close_to_tray) {
		return TrayCloseDecision::ExitApp;
	}
	return TrayCloseDecision::HideToTray;
}

struct TrayCallbacks {
	std::function<void()> on_open;
	std::function<void()> on_voicemail;
	std::function<void()> on_settings;
	std::function<void()> on_exit;
	std::function<void()> on_resume;
	std::function<void()> on_system_shutdown;
};

#ifdef _WIN32
class WindowsTrayManager {
public:
	WindowsTrayManager() = default;
	~WindowsTrayManager();

	WindowsTrayManager(const WindowsTrayManager &) = delete;
	WindowsTrayManager &operator=(const WindowsTrayManager &) = delete;

	bool Initialize(const TrayCallbacks &callbacks, UINT icon_resource_id);
	void Shutdown();
	void SetTooltip(const std::wstring &tip);
	bool IsInitialized() const { return m_initialized; }

	static bool SetLaunchAtSignIn(bool enable, std::string *err_out = nullptr);
	static bool IsLaunchAtSignInEnabled();

private:
	static LRESULT CALLBACK WndProcStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
	LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
	void AddTrayIcon();
	void RemoveTrayIcon();
	void ShowContextMenu();

	TrayCallbacks m_callbacks;
	HWND m_hwnd{nullptr};
	HICON m_icon{nullptr};
	UINT m_taskbar_created_msg{0};
	UINT m_tray_callback_msg{WM_APP + 101};
	std::wstring m_tooltip{L"CWS Softphone"};
	bool m_initialized{false};
	bool m_icon_added{false};
};
#endif

} // namespace tsip_win32
