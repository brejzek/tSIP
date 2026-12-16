#include "pch.h"
#include "WindowsNotificationManager.h"

#include <winrt/Microsoft.Windows.AppNotifications.h>
#include <winrt/Microsoft.Windows.AppNotifications.Builder.h>

#include <sstream>

namespace winrt::tsip_winui::implementation {

namespace {

winrt::hstring utf8_to_hstring(const std::string &s) {
	if (s.empty())
		return {};
	int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
	if (len <= 0)
		return {};
	std::wstring w(static_cast<size_t>(len), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), len);
	return winrt::hstring(w);
}

std::string hresult_hex(int32_t hr) {
	std::ostringstream oss;
	oss << "0x" << std::hex << static_cast<uint32_t>(hr);
	return oss.str();
}

} // namespace

WindowsNotificationManager::~WindowsNotificationManager() {
	Shutdown();
}

void WindowsNotificationManager::Log(const std::string &msg) {
	if (m_on_log) {
		m_on_log(msg);
	}
}

std::string WindowsNotificationManager::SettingToString(int setting_val) {
	using S = winrt::Microsoft::Windows::AppNotifications::AppNotificationSetting;
	switch (static_cast<S>(setting_val)) {
	case S::Enabled: return "Enabled";
	case S::DisabledForApplication: return "Disabled for application in Windows Settings";
	case S::DisabledForUser: return "Disabled for user / Focus / DND";
	case S::DisabledByGroupPolicy: return "Disabled by Group Policy";
	case S::DisabledByManifest: return "Disabled by manifest";
	default: return "Unknown";
	}
}

void WindowsNotificationManager::Initialize(winrt::Microsoft::UI::Dispatching::DispatcherQueue dq,
                                            std::function<void(const std::string &action)> on_activate,
                                            std::function<void(const std::string &)> on_log) {
	m_dq = std::move(dq);
	m_on_activate = std::move(on_activate);
	m_on_log = std::move(on_log);
	m_alive->store(true, std::memory_order_release);
	m_registered = false;
	m_supported = false;
	m_init_error.clear();

	try {
		using namespace winrt::Microsoft::Windows::AppNotifications;
		m_supported = AppNotificationManager::IsSupported();
		if (!m_supported) {
			m_init_error = "AppNotificationManager::IsSupported() returned false";
			Log("[NOTIF] Native Windows notifications unsupported on this OS/runtime; using in-app banner + taskbar flash fallback.");
			return;
		}

		auto mgr = AppNotificationManager::Default();
		auto alive = m_alive;
		auto weak_dq = m_dq;
		auto cb = m_on_activate;
		m_invoked_token = mgr.NotificationInvoked([alive, weak_dq, cb](auto &&, auto &&args) {
			if (!alive->load(std::memory_order_acquire) || !cb)
				return;
			std::string action = "focus";
			try {
				std::wstring argW = args.Argument().c_str();
				if (argW.find(L"action=voicemail") != std::wstring::npos) {
					action = "voicemail";
				}
			} catch (...) {
			}
			if (weak_dq) {
				weak_dq.TryEnqueue([alive, cb, action]() {
					if (!alive->load(std::memory_order_acquire) || !cb)
						return;
					cb(action);
				});
			}
		});
		m_has_token = true;

		mgr.Register();
		m_registered = true;

		auto setting = mgr.Setting();
		Log("[NOTIF] Windows AppNotificationManager registered (setting=" +
		    SettingToString(static_cast<int>(setting)) + ")");
	} catch (winrt::hresult_error const &e) {
		m_registered = false;
		m_init_error = "Register failed (" + hresult_hex(e.code()) + ")";
		Log("[NOTIF] AppNotificationManager::Register failed: " + m_init_error +
		    "; using in-app banner + taskbar flash fallback.");
	} catch (...) {
		m_registered = false;
		m_init_error = "Register failed (unknown exception)";
		Log("[NOTIF] AppNotificationManager::Register failed; using fallback.");
	}
}

void WindowsNotificationManager::Shutdown() {
	m_alive->store(false, std::memory_order_release);
	DismissAllIncomingCalls();

	try {
		using namespace winrt::Microsoft::Windows::AppNotifications;
		if (m_supported) {
			auto mgr = AppNotificationManager::Default();
			if (m_has_token) {
				mgr.NotificationInvoked(m_invoked_token);
				m_has_token = false;
			}
			if (m_registered) {
				mgr.Unregister();
				m_registered = false;
			}
		}
	} catch (...) {
		m_has_token = false;
		m_registered = false;
	}
	m_on_activate = nullptr;
	m_on_log = nullptr;
}

void WindowsNotificationManager::SetEnabled(bool enabled) {
	m_tracker.SetEnabled(enabled);
	if (!enabled) {
		DismissAllIncomingCalls();
	}
}

bool WindowsNotificationManager::IsNativeAvailable() const {
	return m_supported && m_registered;
}

std::string WindowsNotificationManager::GetStatusSummary() const {
	if (!m_tracker.IsEnabled()) {
		return "Disabled in CWS Softphone settings";
	}
	if (!m_supported) {
		return "Unsupported on this system (using in-app banner + taskbar flash)";
	}
	if (!m_registered) {
		return m_init_error.empty()
		           ? "Unregistered (using fallback)"
		           : (m_init_error + " (using fallback)");
	}
	try {
		using namespace winrt::Microsoft::Windows::AppNotifications;
		auto setting = AppNotificationManager::Default().Setting();
		return "Windows AppNotifications: " + SettingToString(static_cast<int>(setting));
	} catch (...) {
		return "Windows AppNotifications: Status unavailable";
	}
}

bool WindowsNotificationManager::ShowIncomingCall(uint32_t call_uid,
                                                  const std::string &caller_display,
                                                  const std::string &caller_number,
                                                  bool app_is_foreground) {
	std::string tag;
	if (!m_tracker.ShouldPost(call_uid, tag)) {
		return false;
	}
	if (app_is_foreground) {
		// App is already foreground; in-app IncomingCallBanner handles UI without redundant desktop toast.
		return false;
	}
	if (!m_supported || !m_registered) {
		Log("[NOTIF] Native notification unavailable for incoming call uid=" + std::to_string(call_uid) +
		    "; using taskbar flash + banner fallback.");
		return false;
	}

	try {
		using namespace winrt::Microsoft::Windows::AppNotifications;
		using namespace winrt::Microsoft::Windows::AppNotifications::Builder;

		auto mgr = AppNotificationManager::Default();
		auto setting = mgr.Setting();
		if (setting != AppNotificationSetting::Enabled) {
			Log("[NOTIF] Windows notifications blocked (" + SettingToString(static_cast<int>(setting)) +
			    "); using taskbar flash + banner fallback.");
			return false;
		}

		std::string body;
		if (!caller_display.empty() && !caller_number.empty() && caller_display != caller_number) {
			body = caller_display + " (" + caller_number + ")";
		} else if (!caller_display.empty()) {
			body = caller_display;
		} else if (!caller_number.empty()) {
			body = caller_number;
		} else {
			body = "Call #" + std::to_string(call_uid);
		}

		AppNotificationBuilder builder;
		builder.SetScenario(AppNotificationScenario::IncomingCall);
		builder.AddText(L"Incoming Call");
		builder.AddText(utf8_to_hstring(body));
		builder.AddText(L"Click to open CWS Softphone");
		builder.AddArgument(L"action", L"focus");
		builder.SetTag(utf8_to_hstring(tag));
		builder.SetGroup(L"incoming_calls");

		auto notif = builder.BuildNotification();
		mgr.Show(notif);
		Log("[NOTIF] Posted Windows notification tag=" + tag + " caller=" + body);
		return true;
	} catch (winrt::hresult_error const &e) {
		Log("[NOTIF] Failed to show incoming call notification (" + hresult_hex(e.code()) + "); using fallback.");
		return false;
	} catch (...) {
		Log("[NOTIF] Failed to show incoming call notification; using fallback.");
		return false;
	}
}

void WindowsNotificationManager::DismissIncomingCall(uint32_t call_uid) {
	std::string tag;
	if (!m_tracker.ShouldDismiss(call_uid, tag)) {
		return;
	}
	if (!m_supported || !m_registered) {
		return;
	}
	try {
		winrt::Microsoft::Windows::AppNotifications::AppNotificationManager::Default()
		    .RemoveByTagAsync(utf8_to_hstring(tag));
	} catch (...) {
	}
}

void WindowsNotificationManager::DismissAllIncomingCalls() {
	auto tags = m_tracker.DismissAll();
	if (tags.empty() || !m_supported || !m_registered) {
		return;
	}
	try {
		winrt::Microsoft::Windows::AppNotifications::AppNotificationManager::Default()
		    .RemoveByGroupAsync(L"incoming_calls");
	} catch (...) {
	}
}

bool WindowsNotificationManager::ShowVoicemailNotification(int new_count, int old_count, const std::string &mailbox_label) {
	if (!m_tracker.IsEnabled() || !m_supported || !m_registered || new_count <= 0)
		return false;
	try {
		using namespace winrt::Microsoft::Windows::AppNotifications;
		using namespace winrt::Microsoft::Windows::AppNotifications::Builder;

		auto mgr = AppNotificationManager::Default();
		if (mgr.Setting() != AppNotificationSetting::Enabled) {
			return false;
		}

		std::wstring title = L"New Voicemail";
		if (!mailbox_label.empty()) {
			title += L" (" + std::wstring(utf8_to_hstring(mailbox_label).c_str()) + L")";
		}
		std::wstring body = std::to_wstring(new_count) + L" new message" + (new_count == 1 ? L"" : L"s");
		if (old_count > 0) {
			body += L" (" + std::to_wstring(old_count) + L" saved)";
		}

		AppNotificationBuilder builder;
		builder.AddText(title);
		builder.AddText(body);
		builder.AddText(L"Click to open CWS Softphone voicemail");
		builder.AddArgument(L"action", L"voicemail");
		builder.SetTag(L"mwi_voicemail");
		builder.SetGroup(L"voicemail");

		mgr.Show(builder.BuildNotification());
		return true;
	} catch (...) {
		return false;
	}
}

bool WindowsNotificationManager::ShowTestNotification(std::string &out_status) {
	if (!m_tracker.IsEnabled()) {
		out_status = "Desktop notifications are disabled in CWS Softphone settings.";
		return false;
	}
	if (!m_supported || !m_registered) {
		out_status = GetStatusSummary();
		return false;
	}
	try {
		using namespace winrt::Microsoft::Windows::AppNotifications;
		using namespace winrt::Microsoft::Windows::AppNotifications::Builder;

		auto mgr = AppNotificationManager::Default();
		auto setting = mgr.Setting();
		if (setting != AppNotificationSetting::Enabled) {
			out_status = "Blocked by Windows (" + SettingToString(static_cast<int>(setting)) + ").";
			return false;
		}

		AppNotificationBuilder builder;
		builder.AddText(L"CWS Softphone Test Notification");
		builder.AddText(L"Incoming call alerts will appear here when CWS Softphone is minimized or unfocused.");
		builder.AddArgument(L"action", L"focus");
		builder.SetTag(L"test_notif");
		builder.SetGroup(L"test");

		mgr.Show(builder.BuildNotification());
		out_status = "Notification API accepted test toast (verify visibility in Windows Action Center).";
		return true;
	} catch (winrt::hresult_error const &e) {
		out_status = "Show() failed (" + hresult_hex(e.code()) + ").";
		return false;
	} catch (...) {
		out_status = "Show() failed (unknown error).";
		return false;
	}
}

} // namespace winrt::tsip_winui::implementation
