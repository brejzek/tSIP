#pragma once

#include "PhoneSoundLogic.h"

#include <winrt/Microsoft.UI.Dispatching.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace winrt::tsip_winui::implementation {

class WindowsNotificationManager {
public:
	WindowsNotificationManager() = default;
	~WindowsNotificationManager();

	WindowsNotificationManager(const WindowsNotificationManager &) = delete;
	WindowsNotificationManager &operator=(const WindowsNotificationManager &) = delete;

	void Initialize(winrt::Microsoft::UI::Dispatching::DispatcherQueue dq,
	                std::function<void(const std::string &action)> on_activate,
	                std::function<void(const std::string &)> on_log);
	void Shutdown();

	void SetEnabled(bool enabled);
	bool IsNativeAvailable() const;
	std::string GetStatusSummary() const;

	bool ShowIncomingCall(uint32_t call_uid,
	                      const std::string &caller_display,
	                      const std::string &caller_number,
	                      bool app_is_foreground);
	void DismissIncomingCall(uint32_t call_uid);
	void DismissAllIncomingCalls();
	bool ShowVoicemailNotification(int new_count, int old_count, const std::string &mailbox_label);
	bool ShowTestNotification(std::string &out_status);

private:
	void Log(const std::string &msg);
	static std::string SettingToString(int setting_val);

	winrt::Microsoft::UI::Dispatching::DispatcherQueue m_dq{nullptr};
	std::function<void(const std::string &action)> m_on_activate;
	std::function<void(const std::string &)> m_on_log;
	std::shared_ptr<std::atomic<bool>> m_alive{std::make_shared<std::atomic<bool>>(true)};

	winrt::event_token m_invoked_token{};
	bool m_has_token{false};
	bool m_supported{false};
	bool m_registered{false};
	std::string m_init_error;

	tsip_win32::IncomingNotificationTracker m_tracker;
};

} // namespace winrt::tsip_winui::implementation
