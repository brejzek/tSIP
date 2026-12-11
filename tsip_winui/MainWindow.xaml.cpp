#include "pch.h"
#include "MainWindow.xaml.h"
#include "MainWindow.xaml.g.hpp"
#include "BlfConfigHelper.h"
#if __has_include("MainWindow.g.cpp")
#include "MainWindow.g.cpp"
#endif

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

#include <winrt/Microsoft.UI.Interop.h>
#include <winrt/Microsoft.UI.Text.h>
#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Microsoft.UI.Xaml.Shapes.h>
#include <winrt/Windows.ApplicationModel.DataTransfer.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.h>

using namespace winrt;
using namespace Microsoft::UI::Windowing;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Microsoft::UI::Xaml::Input;
using namespace Microsoft::UI::Xaml::Media;
using namespace Microsoft::UI::Xaml::Shapes;

namespace {

std::string to_utf8(hstring const &ws) {
	if (ws.empty())
		return "";
	int len = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
	std::string out(len, '\0');
	WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), static_cast<int>(ws.size()), out.data(), len, nullptr, nullptr);
	return out;
}

hstring to_hstr(const std::string &s) {
	if (s.empty())
		return L"";
	int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
	std::wstring out(len, L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), len);
	return hstring(out);
}

std::string to_lower_ascii(std::string s) {
	for (char &ch : s) {
		ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
	}
	return s;
}

std::string trim_ascii(const std::string &s) {
	size_t a = s.find_first_not_of(" \t\r\n");
	if (a == std::string::npos)
		return "";
	size_t b = s.find_last_not_of(" \t\r\n");
	return s.substr(a, b - a + 1);
}

Windows::UI::Color make_color(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
	return Windows::UI::Color{a, r, g, b};
}

std::filesystem::path get_settings_path() {
	DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", nullptr, 0);
	if (len > 0) {
		std::wstring buf(len, L'\0');
		DWORD written = GetEnvironmentVariableW(L"LOCALAPPDATA", buf.data(), len);
		if (written > 0) {
			buf.resize(written);
			return std::filesystem::path(buf) / L"tSIP" / L"settings.json";
		}
	}
	return std::filesystem::current_path() / L"settings.json";
}

std::string format_duration(long long total_seconds) {
	if (total_seconds < 0)
		total_seconds = 0;
	long long hrs = total_seconds / 3600;
	long long mins = (total_seconds % 3600) / 60;
	long long secs = total_seconds % 60;
	char buf[32];
	if (hrs > 0) {
		std::snprintf(buf, sizeof(buf), "%02lld:%02lld:%02lld", hrs, mins, secs);
	} else {
		std::snprintf(buf, sizeof(buf), "%02lld:%02lld", mins, secs);
	}
	return buf;
}

const tsip_win32::AudioEndpointInfo *find_endpoint(const std::vector<tsip_win32::AudioEndpointInfo> &list,
                                                   const std::string &id) {
	if (id.empty())
		return nullptr;
	for (const auto &ep : list) {
		if (ep.id == id)
			return &ep;
	}
	return nullptr;
}

std::string endpoint_name_by_id(const std::vector<tsip_win32::AudioEndpointInfo> &list, const std::string &id) {
	if (const auto *ep = find_endpoint(list, id))
		return ep->name;
	return "";
}

std::string format_audio_summary(const tsip_win32::AudioInventory &inv) {
	std::ostringstream oss;
	oss << inv.capture_active.size() << " active mic(s)";
	if (inv.capture_disabled > 0 || inv.capture_unplugged > 0) {
		oss << " (" << inv.capture_disabled << " disabled, " << inv.capture_unplugged << " unplugged)";
	}
	oss << " · " << inv.render_active.size() << " active speaker(s)";
	if (inv.render_disabled > 0 || inv.render_unplugged > 0) {
		oss << " (" << inv.render_disabled << " disabled, " << inv.render_unplugged << " unplugged)";
	}
	return oss.str();
}

} // namespace

namespace winrt::tsip_winui::implementation {

MainWindow::MainWindow() {
	InitializeComponent();

	SystemBackdrop(MicaBackdrop());
	ExtendsContentIntoTitleBar(true);
	SetTitleBar(AppTitleBar());

	if (auto appWindow = AppWindow()) {
		appWindow.Resize({1080, 700});
	}

	auto dq = DispatcherQueue();
	m_controller.Initialize(dq, [this](const tsip_event_t &ev) {
		HandleCoreEvent(ev);
	});

	m_call_timer = DispatcherTimer();
	m_call_timer.Interval(std::chrono::seconds(1));
	m_call_timer.Tick([this](auto &&, auto &&) {
		UpdateCallTimerDisplay();
		++m_diag_tick_counter;
		if ((m_diag_tick_counter % 2) == 0 && m_current_call_uid != 0) {
			auto it = m_calls.find(m_current_call_uid);
			if (it != m_calls.end() &&
			    (it->second.state == TSIP_CALL_ESTABLISHED || it->second.state == TSIP_CALL_PROGRESS)) {
				m_controller.RequestCallDiagnostics(m_current_call_uid);
			}
		}
	});

	// Default sample BLF entries (honestly shown as Offline until subscribed and notified)
	m_blfs.push_back({"101", "Front Desk", TSIP_BLF_OFFLINE});
	m_blfs.push_back({"102", "Support", TSIP_BLF_OFFLINE});
	m_blfs.push_back({"103", "Sales", TSIP_BLF_OFFLINE});
	m_blfs.push_back({"104", "Engineering", TSIP_BLF_OFFLINE});
	m_blfs.push_back({"105", "Dispatch", TSIP_BLF_OFFLINE});
	m_blfs.push_back({"106", "Conference", TSIP_BLF_OFFLINE});

	LoadSettings();
	BlfInCallModeBox().SelectedIndex(m_blf_click_mode == 1 ? 1 : 0);
	VerboseSipTraceCheck().IsChecked(m_verbose_sip_trace);
	ApplyThemeMode();
	RebuildBlfGrid();

	RefreshAudioInventory(false, false);

	auto aliveFlag = m_ui_alive;
	auto weak = get_weak();
	m_audio_mgr.StartMonitoring([dq, aliveFlag, weak](const tsip_win32::AudioDeviceChange &chg) {
		if (!aliveFlag->load(std::memory_order_acquire) || !dq)
			return;
		dq.TryEnqueue([aliveFlag, weak, chg]() {
			if (!aliveFlag->load(std::memory_order_acquire))
				return;
			if (auto strong = weak.get()) {
				strong->OnAudioDeviceChanged(chg);
			}
		});
	});

	RootGrid().ActualThemeChanged([this](auto &&, auto &&) {
		UpdateTitleBarColors();
	});

	if (!m_server.empty() && !m_user.empty()) {
		AccountSummaryText().Text(to_hstr(m_user + "@" + m_server + " — Disconnected (open Settings to connect)"));
		RegStatusText().Text(L"Disconnected");
	}

	m_initializing = false;

	Closed([this](auto &&, auto &&) {
		m_ui_alive->store(false, std::memory_order_release);
		m_audio_mgr.StopMonitoring();
		if (m_call_timer) {
			m_call_timer.Stop();
		}
		m_controller.Shutdown();
	});
}

MainWindow::~MainWindow() {
	m_ui_alive->store(false, std::memory_order_release);
	m_audio_mgr.StopMonitoring();
	if (m_call_timer) {
		m_call_timer.Stop();
	}
	m_controller.Shutdown();
}

void MainWindow::ApplyThemeOverride(int mode) {
	if (mode >= 0 && mode <= 2) {
		m_theme_mode = mode;
		ApplyThemeMode();
	}
}

void MainWindow::ApplyThemeMode() {
	if (m_theme_mode == 1) {
		RootGrid().RequestedTheme(ElementTheme::Light);
		ThemeToggleText().Text(L"Theme: Light");
	} else if (m_theme_mode == 2) {
		RootGrid().RequestedTheme(ElementTheme::Dark);
		ThemeToggleText().Text(L"Theme: Dark");
	} else {
		RootGrid().RequestedTheme(ElementTheme::Default);
		ThemeToggleText().Text(L"Theme: Auto");
	}
	UpdateTitleBarColors();
}

void MainWindow::UpdateTitleBarColors() {
	try {
		if (!AppWindowTitleBar::IsCustomizationSupported())
			return;
		auto appWin = AppWindow();
		if (!appWin)
			return;
		auto tb = appWin.TitleBar();
		bool isDark = false;
		if (m_theme_mode == 2) {
			isDark = true;
		} else if (m_theme_mode == 1) {
			isDark = false;
		} else {
			auto actual = RootGrid().ActualTheme();
			if (actual == ElementTheme::Dark)
				isDark = true;
			else if (actual == ElementTheme::Light)
				isDark = false;
			else
				isDark = (Application::Current().RequestedTheme() == ApplicationTheme::Dark);
		}

		auto fg = isDark ? make_color(240, 240, 240) : make_color(24, 24, 24);
		auto inactiveFg = isDark ? make_color(150, 150, 150) : make_color(120, 120, 120);
		auto hoverBg = isDark ? make_color(255, 255, 255, 22) : make_color(0, 0, 0, 16);
		auto pressedBg = isDark ? make_color(255, 255, 255, 36) : make_color(0, 0, 0, 28);
		auto transparent = make_color(0, 0, 0, 0);

		tb.ButtonBackgroundColor(transparent);
		tb.ButtonInactiveBackgroundColor(transparent);
		tb.ButtonForegroundColor(fg);
		tb.ButtonHoverForegroundColor(fg);
		tb.ButtonPressedForegroundColor(fg);
		tb.ButtonInactiveForegroundColor(inactiveFg);
		tb.ButtonHoverBackgroundColor(hoverBg);
		tb.ButtonPressedBackgroundColor(pressedBg);
	} catch (...) {
	}
}

void MainWindow::LoadSettings() {
	try {
		std::filesystem::path p = get_settings_path();
		if (!std::filesystem::exists(p))
			return;
		std::ifstream ifs(p, std::ios::binary);
		if (!ifs)
			return;
		std::ostringstream oss;
		oss << ifs.rdbuf();
		Windows::Data::Json::JsonObject obj;
		if (!Windows::Data::Json::JsonObject::TryParse(to_hstr(oss.str()), obj))
			return;

		if (obj.HasKey(L"server"))
			m_server = to_utf8(obj.GetNamedString(L"server", L""));
		if (obj.HasKey(L"port")) {
			int port = static_cast<int>(obj.GetNamedNumber(L"port", 5060));
			if (port > 0 && port <= 65535)
				m_port = port;
		}
		if (obj.HasKey(L"transport")) {
			std::string tr = to_utf8(obj.GetNamedString(L"transport", L"udp"));
			m_transport = (tr == "tcp") ? TSIP_TRANSPORT_TCP : TSIP_TRANSPORT_UDP;
		}
		if (obj.HasKey(L"proxy"))
			m_proxy = to_utf8(obj.GetNamedString(L"proxy", L""));
		if (obj.HasKey(L"user"))
			m_user = to_utf8(obj.GetNamedString(L"user", L""));
		if (obj.HasKey(L"auth_user"))
			m_auth_user = to_utf8(obj.GetNamedString(L"auth_user", L""));
		if (obj.HasKey(L"display_name"))
			m_display_name = to_utf8(obj.GetNamedString(L"display_name", L""));
		if (obj.HasKey(L"mic_id"))
			m_mic_id = to_utf8(obj.GetNamedString(L"mic_id", L""));
		if (obj.HasKey(L"mic_name"))
			m_mic_name = to_utf8(obj.GetNamedString(L"mic_name", L""));
		if (obj.HasKey(L"speaker_id"))
			m_speaker_id = to_utf8(obj.GetNamedString(L"speaker_id", L""));
		if (obj.HasKey(L"speaker_name"))
			m_speaker_name = to_utf8(obj.GetNamedString(L"speaker_name", L""));
		if (obj.HasKey(L"receive_only_mode"))
			m_receive_only_mode = obj.GetNamedBoolean(L"receive_only_mode", false);
		if (obj.HasKey(L"verbose_sip_trace"))
			m_verbose_sip_trace = obj.GetNamedBoolean(L"verbose_sip_trace", false);
		if (obj.HasKey(L"theme_mode")) {
			int tm = static_cast<int>(obj.GetNamedNumber(L"theme_mode", 0));
			if (tm >= 0 && tm <= 2)
				m_theme_mode = tm;
		}
		if (obj.HasKey(L"blf_click_mode")) {
			int cm = static_cast<int>(obj.GetNamedNumber(L"blf_click_mode", 0));
			if (cm >= 0 && cm <= 1)
				m_blf_click_mode = cm;
		}
		if (obj.HasKey(L"blfs")) {
			auto arr = obj.GetNamedArray(L"blfs");
			m_blfs.clear();
			for (uint32_t i = 0; i < arr.Size(); ++i) {
				auto val = arr.GetAt(i);
				if (val.ValueType() == Windows::Data::Json::JsonValueType::Object) {
					auto bo = val.GetObject();
					std::string ext = trim_ascii(to_utf8(bo.GetNamedString(L"ext", L"")));
					std::string name = trim_ascii(to_utf8(bo.GetNamedString(L"name", L"")));
					if (!ext.empty()) {
						m_blfs.push_back({ext, name.empty() ? ("Ext " + ext) : name, TSIP_BLF_OFFLINE});
					}
				} else if (val.ValueType() == Windows::Data::Json::JsonValueType::String) {
					std::string ext = trim_ascii(to_utf8(val.GetString()));
					if (!ext.empty()) {
						m_blfs.push_back({ext, "Ext " + ext, TSIP_BLF_OFFLINE});
					}
				}
			}
		}
	} catch (...) {
	}
}

void MainWindow::SaveSettings() {
	try {
		std::filesystem::path p = get_settings_path();
		std::error_code ec;
		std::filesystem::create_directories(p.parent_path(), ec);

		Windows::Data::Json::JsonObject obj;
		obj.Insert(L"server", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(m_server)));
		obj.Insert(L"port", Windows::Data::Json::JsonValue::CreateNumberValue(static_cast<double>(m_port)));
		obj.Insert(L"transport", Windows::Data::Json::JsonValue::CreateStringValue(
		                           m_transport == TSIP_TRANSPORT_TCP ? L"tcp" : L"udp"));
		obj.Insert(L"proxy", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(m_proxy)));
		obj.Insert(L"user", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(m_user)));
		obj.Insert(L"auth_user", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(m_auth_user)));
		obj.Insert(L"display_name", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(m_display_name)));
		obj.Insert(L"mic_id", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(m_mic_id)));
		obj.Insert(L"mic_name", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(m_mic_name)));
		obj.Insert(L"speaker_id", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(m_speaker_id)));
		obj.Insert(L"speaker_name", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(m_speaker_name)));
		obj.Insert(L"receive_only_mode", Windows::Data::Json::JsonValue::CreateBooleanValue(m_receive_only_mode));
		obj.Insert(L"verbose_sip_trace", Windows::Data::Json::JsonValue::CreateBooleanValue(m_verbose_sip_trace));
		obj.Insert(L"theme_mode", Windows::Data::Json::JsonValue::CreateNumberValue(static_cast<double>(m_theme_mode)));
		obj.Insert(L"blf_click_mode", Windows::Data::Json::JsonValue::CreateNumberValue(static_cast<double>(m_blf_click_mode)));

		Windows::Data::Json::JsonArray arr;
		for (const auto &b : m_blfs) {
			Windows::Data::Json::JsonObject bo;
			bo.Insert(L"ext", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(b.extension)));
			bo.Insert(L"name", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(b.name)));
			arr.Append(bo);
		}
		obj.Insert(L"blfs", arr);

		std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
		if (ofs) {
			std::string json = to_utf8(obj.Stringify());
			ofs.write(json.data(), static_cast<std::streamsize>(json.size()));
		}
	} catch (...) {
	}
}

void MainWindow::ResolveEffectiveAudioConfig(std::string &src_mod, std::string &src_dev,
                                             std::string &play_mod, std::string &play_dev) const {
	play_mod = "wasapi";
	play_dev = m_speaker_id.empty() ? "default" : tsip_win32::WindowsAudioManager::MakeCoreDeviceSpec(m_speaker_id);
	if (m_receive_only_mode) {
		src_mod = "nullaudio";
		src_dev.clear();
	} else {
		src_mod = "wasapi";
		src_dev = m_mic_id.empty() ? "default" : tsip_win32::WindowsAudioManager::MakeCoreDeviceSpec(m_mic_id);
	}
}

void MainWindow::RefreshAudioInventory(bool applyToActiveCore, bool logChanges) {
	m_audio_inv = tsip_win32::WindowsAudioManager::Enumerate();

	if (!m_mic_id.empty()) {
		std::string foundName = endpoint_name_by_id(m_audio_inv.capture_active, m_mic_id);
		if (!foundName.empty()) {
			m_mic_name = foundName;
			m_runtime_mic_error.clear();
		}
	} else if (!m_audio_inv.capture_active.empty()) {
		m_runtime_mic_error.clear();
	}

	if (!m_speaker_id.empty()) {
		std::string foundName = endpoint_name_by_id(m_audio_inv.render_active, m_speaker_id);
		if (!foundName.empty()) {
			m_speaker_name = foundName;
			m_runtime_speaker_error.clear();
		}
	} else if (!m_audio_inv.render_active.empty()) {
		m_runtime_speaker_error.clear();
	}

	if (logChanges) {
		AppendDiagLog("[AUDIO] Inventory: " + format_audio_summary(m_audio_inv));
	}

	EvaluateAudioHealth();

	if (applyToActiveCore && m_controller.IsConnectedOrStarting()) {
		std::string sm, sd, pm, pd;
		ResolveEffectiveAudioConfig(sm, sd, pm, pd);
		m_controller.SetAudioDevices(sm, sd, pm, pd);
	}
}

void MainWindow::EvaluateAudioHealth() {
	std::vector<std::string> issues;

	if (!m_audio_inv.com_available) {
		issues.push_back("Windows MMDevice audio enumeration failed to initialize.");
	} else {
		if (!m_receive_only_mode) {
			if (m_mic_id.empty()) {
				if (m_audio_inv.capture_active.empty()) {
					std::ostringstream oss;
					oss << "No active Windows microphone detected ("
					    << m_audio_inv.capture_disabled << " disabled, "
					    << m_audio_inv.capture_unplugged << " unplugged). Capture is unavailable unless Receive-Only mode is selected.";
					issues.push_back(oss.str());
				}
			} else if (!find_endpoint(m_audio_inv.capture_active, m_mic_id)) {
				std::string label = m_mic_name.empty() ? m_mic_id : m_mic_name;
				issues.push_back("Selected microphone '" + label + "' is missing, disabled, or unplugged.");
			}
		}

		if (m_speaker_id.empty()) {
			if (m_audio_inv.render_active.empty()) {
				std::ostringstream oss;
				oss << "No active Windows speaker or headset detected ("
				    << m_audio_inv.render_disabled << " disabled, "
				    << m_audio_inv.render_unplugged << " unplugged).";
				issues.push_back(oss.str());
			}
		} else if (!find_endpoint(m_audio_inv.render_active, m_speaker_id)) {
			std::string label = m_speaker_name.empty() ? m_speaker_id : m_speaker_name;
			issues.push_back("Selected speaker '" + label + "' is missing, disabled, or unplugged.");
		}
	}

	if (!m_runtime_mic_error.empty() && !m_receive_only_mode) {
		issues.push_back(m_runtime_mic_error);
	}
	if (!m_runtime_speaker_error.empty()) {
		issues.push_back(m_runtime_speaker_error);
	}

	if (issues.empty()) {
		AudioAlertBanner().Visibility(Visibility::Collapsed);
	} else {
		std::string combined;
		for (size_t i = 0; i < issues.size(); ++i) {
			if (i > 0)
				combined += " ";
			combined += issues[i];
		}
		AudioAlertTitle().Text(m_receive_only_mode ? L"Audio Output / Mode Notice" : L"Microphone / Audio Device Unavailable");
		AudioAlertMessage().Text(to_hstr(combined));
		AudioAlertBanner().Visibility(Visibility::Visible);
	}
}

void MainWindow::OnAudioDeviceChanged(const tsip_win32::AudioDeviceChange &chg) {
	const char *kindStr = "changed";
	switch (chg.kind) {
	case tsip_win32::AudioDeviceChange::DeviceAdded: kindStr = "added"; break;
	case tsip_win32::AudioDeviceChange::DeviceRemoved: kindStr = "removed"; break;
	case tsip_win32::AudioDeviceChange::DefaultChanged: kindStr = "default changed"; break;
	case tsip_win32::AudioDeviceChange::StateChanged:
	default: kindStr = "state changed"; break;
	}
	AppendDiagLog(std::string("[AUDIO] Endpoint ") + kindStr +
	              (chg.device_id.empty() ? "" : (": " + chg.device_id)));

	RefreshAudioInventory(true, true);
}

void MainWindow::OnRetryAudioClick(IInspectable const &, RoutedEventArgs const &) {
	m_runtime_mic_error.clear();
	m_runtime_speaker_error.clear();
	RefreshAudioInventory(true, true);
	FooterLogText().Text(L"Re-checked Windows audio devices and requested audio reinitialization.");
}

void MainWindow::OnReconnectClick(IInspectable const &, RoutedEventArgs const &) {
	if (m_controller.IsConnectedOrStarting()) {
		m_controller.ResetTransport();
		m_controller.Register(0);
		FooterLogText().Text(L"Resetting SIP transport and re-registering...");
	} else if (!m_server.empty() && !m_user.empty()) {
		ConnectWithCurrentConfig(m_session_password);
	}
}

void MainWindow::OnThemeToggleClick(IInspectable const &, RoutedEventArgs const &) {
	m_theme_mode = (m_theme_mode + 1) % 3;
	ApplyThemeMode();
	SaveSettings();
}

void MainWindow::OnSettingsClick(IInspectable const &, RoutedEventArgs const &) {
	auto weak = get_weak();

	struct BlfEditRow {
		Grid rowGrid;
		TextBox extBox;
		TextBox nameBox;
	};
	auto blfRows = std::make_shared<std::vector<BlfEditRow>>();
	StackPanel blfRowsPanel;
	blfRowsPanel.Spacing(6);

	auto addBlfRow = [blfRows, blfRowsPanel, weak](const std::string &ext, const std::string &name) {
		Grid g;
		g.ColumnSpacing(6);
		ColumnDefinition c0;
		c0.Width(GridLength{90, GridUnitType::Pixel});
		ColumnDefinition c1;
		c1.Width(GridLength{1, GridUnitType::Star});
		ColumnDefinition c2;
		c2.Width(GridLength{36, GridUnitType::Pixel});
		g.ColumnDefinitions().Append(c0);
		g.ColumnDefinitions().Append(c1);
		g.ColumnDefinitions().Append(c2);

		TextBox extBox;
		extBox.PlaceholderText(L"Ext");
		extBox.Text(to_hstr(ext));
		extBox.CornerRadius(CornerRadius{6, 6, 6, 6});

		TextBox nameBox;
		nameBox.PlaceholderText(L"Display name");
		nameBox.Text(to_hstr(name));
		nameBox.CornerRadius(CornerRadius{6, 6, 6, 6});

		Button delBtn;
		delBtn.Width(36);
		delBtn.Height(32);
		delBtn.Padding(Thickness{0, 0, 0, 0});
		delBtn.CornerRadius(CornerRadius{6, 6, 6, 6});
		delBtn.Content(SymbolIcon(Symbol::Delete));

		Grid::SetColumn(extBox, 0);
		Grid::SetColumn(nameBox, 1);
		Grid::SetColumn(delBtn, 2);
		g.Children().Append(extBox);
		g.Children().Append(nameBox);
		g.Children().Append(delBtn);

		delBtn.Click([blfRows, blfRowsPanel, g, extBox, weak](IInspectable const &, RoutedEventArgs const &) {
			std::string removedExt = trim_ascii(to_utf8(extBox.Text()));
			uint32_t uiIdx = 0;
			if (blfRowsPanel.Children().IndexOf(g, uiIdx)) {
				blfRowsPanel.Children().RemoveAt(uiIdx);
			}
			blfRows->erase(
			    std::remove_if(blfRows->begin(), blfRows->end(),
			                   [g](const BlfEditRow &r) { return r.rowGrid == g; }),
			    blfRows->end());
			if (auto strong = weak.get()) {
				strong->AppendDiagLog("[BLF] Settings row removed (draft ext='" + removedExt +
				                      "', remaining=" + std::to_string(blfRows->size()) + ")");
			}
		});

		blfRows->push_back(BlfEditRow{g, extBox, nameBox});
		blfRowsPanel.Children().Append(g);
	};

	for (const auto &b : m_blfs) {
		addBlfRow(b.extension, b.name);
	}
	if (blfRows->empty()) {
		addBlfRow("", "");
	}

	StackPanel panel;
	panel.Spacing(10);

	TextBlock acctHeader;
	acctHeader.Text(L"SIP Account");
	acctHeader.FontWeight(winrt::Microsoft::UI::Text::FontWeights::SemiBold());

	Grid serverPortGrid;
	serverPortGrid.ColumnSpacing(8);
	ColumnDefinition sp0;
	sp0.Width(GridLength{1, GridUnitType::Star});
	ColumnDefinition sp1;
	sp1.Width(GridLength{90, GridUnitType::Pixel});
	serverPortGrid.ColumnDefinitions().Append(sp0);
	serverPortGrid.ColumnDefinitions().Append(sp1);

	TextBox serverBox;
	serverBox.Header(box_value(L"SIP Server (IP or Host)"));
	serverBox.PlaceholderText(L"pbx.example.com");
	serverBox.Text(to_hstr(m_server));

	TextBox portBox;
	portBox.Header(box_value(L"Port"));
	portBox.Text(to_hstr(std::to_string(m_port)));

	Grid::SetColumn(serverBox, 0);
	Grid::SetColumn(portBox, 1);
	serverPortGrid.Children().Append(serverBox);
	serverPortGrid.Children().Append(portBox);

	ComboBox transportBox;
	transportBox.Header(box_value(L"Transport (TLS pending OpenSSL 3.x integration)"));
	transportBox.HorizontalAlignment(HorizontalAlignment::Stretch);
	transportBox.Items().Append(box_value(L"UDP"));
	transportBox.Items().Append(box_value(L"TCP"));
	transportBox.SelectedIndex(m_transport == TSIP_TRANSPORT_TCP ? 1 : 0);

	TextBox proxyBox;
	proxyBox.Header(box_value(L"Outbound Proxy (optional)"));
	proxyBox.Text(to_hstr(m_proxy));

	Grid userGrid;
	userGrid.ColumnSpacing(8);
	ColumnDefinition ug0;
	ug0.Width(GridLength{1, GridUnitType::Star});
	ColumnDefinition ug1;
	ug1.Width(GridLength{1, GridUnitType::Star});
	userGrid.ColumnDefinitions().Append(ug0);
	userGrid.ColumnDefinitions().Append(ug1);

	TextBox userBox;
	userBox.Header(box_value(L"Extension / Username"));
	userBox.Text(to_hstr(m_user));

	TextBox authUserBox;
	authUserBox.Header(box_value(L"Auth Username (optional)"));
	authUserBox.Text(to_hstr(m_auth_user));

	Grid::SetColumn(userBox, 0);
	Grid::SetColumn(authUserBox, 1);
	userGrid.Children().Append(userBox);
	userGrid.Children().Append(authUserBox);

	TextBox displayNameBox;
	displayNameBox.Header(box_value(L"Caller Display Name (optional)"));
	displayNameBox.Text(to_hstr(m_display_name));

	PasswordBox passBox;
	passBox.Header(box_value(L"SIP Password (held in memory only, never saved to disk)"));
	if (!m_session_password.empty()) {
		passBox.Password(to_hstr(m_session_password));
	}

	// Audio Devices Section
	TextBlock audioHeader;
	audioHeader.Text(L"Audio Devices");
	audioHeader.FontWeight(winrt::Microsoft::UI::Text::FontWeights::SemiBold());
	audioHeader.Margin(Thickness{0, 6, 0, 0});

	ComboBox micBox;
	micBox.Header(box_value(L"Microphone (Capture Input)"));
	micBox.HorizontalAlignment(HorizontalAlignment::Stretch);

	ComboBox speakerBox;
	speakerBox.Header(box_value(L"Speaker / Headset (Playback Output)"));
	speakerBox.HorizontalAlignment(HorizontalAlignment::Stretch);

	TextBlock audioSummaryText;
	audioSummaryText.FontSize(11);
	audioSummaryText.Opacity(0.75);
	audioSummaryText.TextWrapping(TextWrapping::Wrap);

	auto populateAudioCombos = [micBox, speakerBox, audioSummaryText](
	                               const tsip_win32::AudioInventory &inv,
	                               const std::string &selMicId,
	                               const std::string &selMicName,
	                               bool selReceiveOnly,
	                               const std::string &selSpeakerId,
	                               const std::string &selSpeakerName) {
		micBox.Items().Clear();
		std::string defCapName = endpoint_name_by_id(inv.capture_active, inv.default_capture_id);
		ComboBoxItem defMicItem;
		defMicItem.Tag(box_value(L"__default__"));
		defMicItem.Content(box_value(to_hstr(defCapName.empty()
		                                         ? "Windows Default (No active microphone)"
		                                         : ("Windows Default (" + defCapName + ")"))));
		micBox.Items().Append(defMicItem);

		int micSelectedIdx = 0;
		bool micFound = false;
		for (const auto &ep : inv.capture_active) {
			ComboBoxItem item;
			item.Tag(box_value(to_hstr(ep.id)));
			std::string lbl = ep.name + (ep.is_default_comm ? " [Default]" : "");
			item.Content(box_value(to_hstr(lbl)));
			micBox.Items().Append(item);
			if (!selReceiveOnly && !selMicId.empty() && ep.id == selMicId) {
				micSelectedIdx = static_cast<int>(micBox.Items().Size() - 1);
				micFound = true;
			}
		}
		if (!selReceiveOnly && !selMicId.empty() && !micFound) {
			ComboBoxItem missingItem;
			missingItem.Tag(box_value(to_hstr(selMicId)));
			missingItem.Content(box_value(to_hstr("[Unavailable] " + (selMicName.empty() ? selMicId : selMicName))));
			micBox.Items().Append(missingItem);
			micSelectedIdx = static_cast<int>(micBox.Items().Size() - 1);
		}
		ComboBoxItem rxOnlyItem;
		rxOnlyItem.Tag(box_value(L"__receive_only__"));
		rxOnlyItem.Content(box_value(L"Receive-Only Mode (No Microphone / nullaudio TX)"));
		micBox.Items().Append(rxOnlyItem);
		if (selReceiveOnly) {
			micSelectedIdx = static_cast<int>(micBox.Items().Size() - 1);
		}
		micBox.SelectedIndex(micSelectedIdx);

		speakerBox.Items().Clear();
		std::string defRenName = endpoint_name_by_id(inv.render_active, inv.default_render_id);
		ComboBoxItem defSpkItem;
		defSpkItem.Tag(box_value(L"__default__"));
		defSpkItem.Content(box_value(to_hstr(defRenName.empty()
		                                         ? "Windows Default (No active speaker)"
		                                         : ("Windows Default (" + defRenName + ")"))));
		speakerBox.Items().Append(defSpkItem);

		int spkSelectedIdx = 0;
		bool spkFound = false;
		for (const auto &ep : inv.render_active) {
			ComboBoxItem item;
			item.Tag(box_value(to_hstr(ep.id)));
			std::string lbl = ep.name + (ep.is_default_comm ? " [Default]" : "");
			item.Content(box_value(to_hstr(lbl)));
			speakerBox.Items().Append(item);
			if (!selSpeakerId.empty() && ep.id == selSpeakerId) {
				spkSelectedIdx = static_cast<int>(speakerBox.Items().Size() - 1);
				spkFound = true;
			}
		}
		if (!selSpeakerId.empty() && !spkFound) {
			ComboBoxItem missingItem;
			missingItem.Tag(box_value(to_hstr(selSpeakerId)));
			missingItem.Content(box_value(to_hstr("[Unavailable] " + (selSpeakerName.empty() ? selSpeakerId : selSpeakerName))));
			speakerBox.Items().Append(missingItem);
			spkSelectedIdx = static_cast<int>(speakerBox.Items().Size() - 1);
		}
		speakerBox.SelectedIndex(spkSelectedIdx);
		audioSummaryText.Text(to_hstr(format_audio_summary(inv)));
	};

	RefreshAudioInventory(false, false);
	populateAudioCombos(m_audio_inv, m_mic_id, m_mic_name, m_receive_only_mode, m_speaker_id, m_speaker_name);

	auto readAudioSelection = [weak, micBox, speakerBox]() {
		auto strong = weak.get();
		if (!strong)
			return;
		if (auto item = micBox.SelectedItem().try_as<ComboBoxItem>()) {
			std::string tag = to_utf8(unbox_value<hstring>(item.Tag()));
			if (tag == "__receive_only__") {
				strong->m_receive_only_mode = true;
				strong->m_mic_id.clear();
				strong->m_mic_name.clear();
			} else if (tag == "__default__") {
				strong->m_receive_only_mode = false;
				strong->m_mic_id.clear();
				strong->m_mic_name.clear();
			} else {
				strong->m_receive_only_mode = false;
				strong->m_mic_id = tag;
				std::string foundName = endpoint_name_by_id(strong->m_audio_inv.capture_active, strong->m_mic_id);
				if (!foundName.empty())
					strong->m_mic_name = foundName;
			}
		}
		if (auto item = speakerBox.SelectedItem().try_as<ComboBoxItem>()) {
			std::string tag = to_utf8(unbox_value<hstring>(item.Tag()));
			if (tag == "__default__") {
				strong->m_speaker_id.clear();
				strong->m_speaker_name.clear();
			} else {
				strong->m_speaker_id = tag;
				std::string foundName = endpoint_name_by_id(strong->m_audio_inv.render_active, strong->m_speaker_id);
				if (!foundName.empty())
					strong->m_speaker_name = foundName;
			}
		}
	};

	StackPanel audioBtnRow;
	audioBtnRow.Orientation(Orientation::Horizontal);
	audioBtnRow.Spacing(8);

	Button refreshAudioBtn;
	refreshAudioBtn.CornerRadius(CornerRadius{6, 6, 6, 6});
	StackPanel refBtnContent;
	refBtnContent.Orientation(Orientation::Horizontal);
	refBtnContent.Spacing(6);
	refBtnContent.Children().Append(SymbolIcon(Symbol::Refresh));
	TextBlock refLbl;
	refLbl.Text(L"Refresh Devices");
	refBtnContent.Children().Append(refLbl);
	refreshAudioBtn.Content(refBtnContent);
	refreshAudioBtn.Click([weak, micBox, speakerBox, populateAudioCombos](IInspectable const &, RoutedEventArgs const &) {
		auto strong = weak.get();
		if (!strong)
			return;
		std::string curMicId = strong->m_mic_id;
		std::string curMicName = strong->m_mic_name;
		bool curRxOnly = strong->m_receive_only_mode;
		std::string curSpkId = strong->m_speaker_id;
		std::string curSpkName = strong->m_speaker_name;
		if (auto item = micBox.SelectedItem().try_as<ComboBoxItem>()) {
			std::string tag = to_utf8(unbox_value<hstring>(item.Tag()));
			curRxOnly = (tag == "__receive_only__");
			curMicId = (tag == "__default__" || curRxOnly) ? "" : tag;
		}
		if (auto item = speakerBox.SelectedItem().try_as<ComboBoxItem>()) {
			std::string tag = to_utf8(unbox_value<hstring>(item.Tag()));
			curSpkId = (tag == "__default__") ? "" : tag;
		}
		strong->RefreshAudioInventory(false, true);
		populateAudioCombos(strong->m_audio_inv, curMicId, curMicName, curRxOnly, curSpkId, curSpkName);
	});
	audioBtnRow.Children().Append(refreshAudioBtn);

	const bool wasConnected = m_controller.IsConnectedOrStarting();
	if (wasConnected) {
		Button applyAudioNowBtn;
		applyAudioNowBtn.CornerRadius(CornerRadius{6, 6, 6, 6});
		applyAudioNowBtn.Content(box_value(L"Apply Audio Now"));
		applyAudioNowBtn.Click([weak, readAudioSelection](IInspectable const &, RoutedEventArgs const &) {
			auto strong = weak.get();
			if (!strong)
				return;
			strong->m_runtime_mic_error.clear();
			strong->m_runtime_speaker_error.clear();
			readAudioSelection();
			strong->SaveSettings();
			strong->EvaluateAudioHealth();
			std::string sm, sd, pm, pd;
			strong->ResolveEffectiveAudioConfig(sm, sd, pm, pd);
			strong->m_controller.SetAudioDevices(sm, sd, pm, pd);
			strong->FooterLogText().Text(L"Applied updated audio devices to active SIP session.");
		});
		audioBtnRow.Children().Append(applyAudioNowBtn);
	}

	TextBlock blfHeader;
	blfHeader.Text(L"BLF Extensions");
	blfHeader.FontWeight(winrt::Microsoft::UI::Text::FontWeights::SemiBold());
	blfHeader.Margin(Thickness{0, 6, 0, 0});

	Button addBlfBtn;
	StackPanel addBtnContent;
	addBtnContent.Orientation(Orientation::Horizontal);
	addBtnContent.Spacing(6);
	addBtnContent.Children().Append(SymbolIcon(Symbol::Add));
	TextBlock addLbl;
	addLbl.Text(L"Add Extension");
	addBtnContent.Children().Append(addLbl);
	addBlfBtn.Content(addBtnContent);
	addBlfBtn.CornerRadius(CornerRadius{6, 6, 6, 6});
	addBlfBtn.Click([addBlfRow, blfRows, weak](IInspectable const &, RoutedEventArgs const &) {
		addBlfRow("", "");
		if (auto strong = weak.get()) {
			strong->AppendDiagLog("[BLF] Settings row added (draft count=" + std::to_string(blfRows->size()) + ")");
		}
	});

	TextBlock blfValidationText;
	blfValidationText.Foreground(SolidColorBrush(make_color(218, 54, 51)));
	blfValidationText.TextWrapping(TextWrapping::Wrap);
	blfValidationText.FontSize(12);
	blfValidationText.Visibility(Visibility::Collapsed);

	panel.Children().Append(acctHeader);
	panel.Children().Append(serverPortGrid);
	panel.Children().Append(transportBox);
	panel.Children().Append(proxyBox);
	panel.Children().Append(userGrid);
	panel.Children().Append(displayNameBox);
	panel.Children().Append(passBox);
	panel.Children().Append(audioHeader);
	panel.Children().Append(micBox);
	panel.Children().Append(speakerBox);
	panel.Children().Append(audioSummaryText);
	panel.Children().Append(audioBtnRow);
	panel.Children().Append(blfHeader);
	panel.Children().Append(blfRowsPanel);
	panel.Children().Append(addBlfBtn);
	panel.Children().Append(blfValidationText);

	ScrollViewer scroll;
	scroll.MaxHeight(500);
	scroll.Content(panel);

	auto applyDraftSettings = [weak, serverBox, portBox, transportBox, proxyBox, userBox, authUserBox,
	                           displayNameBox, passBox, readAudioSelection, blfRows, blfValidationText](
	                              ContentDialogButtonClickEventArgs const &args) -> bool {
		auto strong = weak.get();
		if (!strong)
			return false;

		std::vector<tsip_winui_cfg::BlfDraftItem> drafts;
		drafts.reserve(blfRows->size());
		for (const auto &row : *blfRows) {
			drafts.push_back({to_utf8(row.extBox.Text()), to_utf8(row.nameBox.Text())});
		}
		auto blfRes = tsip_winui_cfg::ValidateAndNormalizeBlfList(drafts);
		if (!blfRes.ok) {
			blfValidationText.Text(to_hstr(blfRes.error));
			blfValidationText.Visibility(Visibility::Visible);
			strong->AppendDiagLog("[BLF] Validation rejected: " + blfRes.error);
			args.Cancel(true);
			return false;
		}
		blfValidationText.Visibility(Visibility::Collapsed);
		blfValidationText.Text(L"");

		strong->m_server = trim_ascii(to_utf8(serverBox.Text()));
		int p = std::atoi(to_utf8(portBox.Text()).c_str());
		strong->m_port = (p > 0 && p <= 65535) ? p : 5060;
		strong->m_transport = (transportBox.SelectedIndex() == 1) ? TSIP_TRANSPORT_TCP : TSIP_TRANSPORT_UDP;
		strong->m_proxy = trim_ascii(to_utf8(proxyBox.Text()));
		strong->m_user = trim_ascii(to_utf8(userBox.Text()));
		strong->m_auth_user = trim_ascii(to_utf8(authUserBox.Text()));
		strong->m_display_name = trim_ascii(to_utf8(displayNameBox.Text()));
		strong->m_session_password = to_utf8(passBox.Password());

		strong->m_runtime_mic_error.clear();
		strong->m_runtime_speaker_error.clear();
		readAudioSelection();
		strong->EvaluateAudioHealth();

		const size_t oldCount = strong->m_blfs.size();
		strong->m_blfs.clear();
		for (const auto &item : blfRes.normalized) {
			strong->m_blfs.push_back({item.extension, item.name, TSIP_BLF_OFFLINE});
		}
		strong->AppendDiagLog("[BLF] Updated BLF list: old=" + std::to_string(oldCount) +
		                      " new=" + std::to_string(strong->m_blfs.size()));

		strong->SaveSettings();
		return true;
	};

	ContentDialog dlg;
	dlg.XamlRoot(RootGrid().XamlRoot());
	dlg.Title(box_value(L"Account, Audio & BLF Settings"));
	dlg.Content(scroll);
	dlg.PrimaryButtonText(L"Save & Connect");
	dlg.SecondaryButtonText(wasConnected ? L"Disconnect" : L"Save Only");
	dlg.CloseButtonText(L"Cancel");
	dlg.DefaultButton(ContentDialogButton::Primary);

	dlg.PrimaryButtonClick([weak, applyDraftSettings](ContentDialog const &, ContentDialogButtonClickEventArgs const &args) {
		auto strong = weak.get();
		if (!strong)
			return;
		if (!applyDraftSettings(args))
			return;
		if (strong->m_server.empty() || strong->m_user.empty()) {
			strong->RebuildBlfGrid();
			strong->DisconnectCore();
		} else {
			strong->ConnectWithCurrentConfig(strong->m_session_password);
		}
	});

	dlg.SecondaryButtonClick([weak, wasConnected, readAudioSelection, applyDraftSettings](
	                             ContentDialog const &, ContentDialogButtonClickEventArgs const &args) {
		auto strong = weak.get();
		if (!strong)
			return;
		if (wasConnected) {
			readAudioSelection();
			strong->SaveSettings();
			strong->DisconnectCore();
		} else {
			if (!applyDraftSettings(args))
				return;
			strong->RebuildBlfGrid();
			strong->ResetAllBlfStates(TSIP_BLF_OFFLINE);
			strong->RegStatusText().Text(strong->m_server.empty() || strong->m_user.empty()
			                                 ? L"Not Configured"
			                                 : L"Disconnected");
			strong->AccountSummaryText().Text(strong->m_server.empty() || strong->m_user.empty()
			                                      ? L"No SIP account configured — open Settings to connect"
			                                      : to_hstr(strong->m_user + "@" + strong->m_server + " — Disconnected"));
			strong->ReconnectBtn().IsEnabled(!strong->m_server.empty() && !strong->m_user.empty());
			strong->FooterLogText().Text(L"Saved account, audio, and BLF settings.");
		}
	});

	dlg.ShowAsync();
}

void MainWindow::OnDialBoxKeyDown(IInspectable const &, KeyRoutedEventArgs const &e) {
	if (e.Key() == Windows::System::VirtualKey::Enter) {
		OnCallClick(nullptr, nullptr);
	}
}

void MainWindow::OnBackspaceClick(IInspectable const &, RoutedEventArgs const &) {
	std::wstring t = DialBox().Text().c_str();
	if (!t.empty()) {
		t.pop_back();
		DialBox().Text(hstring(t));
	}
}

void MainWindow::OnClearDialClick(IInspectable const &, RoutedEventArgs const &) {
	DialBox().Text(L"");
}

void MainWindow::OnDigitClick(IInspectable const &sender, RoutedEventArgs const &) {
	auto btn = sender.as<Button>();
	hstring digit = unbox_value<hstring>(btn.Tag());
	DialBox().Text(DialBox().Text() + digit);

	if (m_current_call_uid != 0) {
		auto it = m_calls.find(m_current_call_uid);
		if (it != m_calls.end() &&
		    (it->second.state == TSIP_CALL_ESTABLISHED || it->second.state == TSIP_CALL_PROGRESS)) {
			std::string d = to_utf8(digit);
			if (!d.empty() && m_controller.SendDtmf(m_current_call_uid, d[0]) == 0) {
				FooterLogText().Text(to_hstr("DTMF sent: " + d));
			}
		}
	}
}

void MainWindow::OnCallClick(IInspectable const &, RoutedEventArgs const &) {
	if (!m_controller.IsConnectedOrStarting()) {
		FooterLogText().Text(L"Not connected. Open Settings to configure a SIP account.");
		return;
	}
	std::string target = trim_ascii(to_utf8(DialBox().Text()));
	if (target.empty())
		return;
	uint32_t uid = 0;
	int err = m_controller.Dial(0, target, uid);
	if (err == 0) {
		m_current_call_uid = uid;
		FooterLogText().Text(to_hstr("Dialing " + target + "..."));
	} else {
		FooterLogText().Text(to_hstr("Dial failed (err=" + std::to_string(err) + ")"));
	}
}

void MainWindow::OnHangupClick(IInspectable const &, RoutedEventArgs const &) {
	if (m_current_call_uid != 0) {
		AppendDiagLog("[UI] Hangup requested uid=" + std::to_string(m_current_call_uid));
		int rc = m_controller.Hangup(m_current_call_uid, 0, nullptr);
		if (rc == 0) {
			FooterLogText().Text(L"Ending call...");
		} else {
			AppendDiagLog("[UI] Hangup enqueue failed uid=" + std::to_string(m_current_call_uid) +
			              " err=" + std::to_string(rc));
			FooterLogText().Text(to_hstr("Hangup failed (err=" + std::to_string(rc) + ")"));
		}
	}
}

void MainWindow::OnAnswerClick(IInspectable const &, RoutedEventArgs const &) {
	uint32_t target_uid = m_current_call_uid;
	for (const auto &kv : m_calls) {
		if (kv.second.state == TSIP_CALL_INCOMING) {
			target_uid = kv.first;
			break;
		}
	}
	if (target_uid != 0) {
		m_current_call_uid = target_uid;
		m_controller.Answer(target_uid);
	}
}

void MainWindow::OnDeclineClick(IInspectable const &, RoutedEventArgs const &) {
	uint32_t target_uid = m_current_call_uid;
	for (const auto &kv : m_calls) {
		if (kv.second.state == TSIP_CALL_INCOMING) {
			target_uid = kv.first;
			break;
		}
	}
	if (target_uid != 0) {
		AppendDiagLog("[UI] Decline requested uid=" + std::to_string(target_uid));
		int rc = m_controller.Hangup(target_uid, 486, "Busy Here");
		if (rc == 0) {
			FooterLogText().Text(L"Declining call...");
		} else {
			AppendDiagLog("[UI] Decline enqueue failed uid=" + std::to_string(target_uid) +
			              " err=" + std::to_string(rc));
			FooterLogText().Text(to_hstr("Decline failed (err=" + std::to_string(rc) + ")"));
		}
	}
}

void MainWindow::OnMuteClick(IInspectable const &, RoutedEventArgs const &) {
	auto it = m_calls.find(m_current_call_uid);
	if (it == m_calls.end())
		return;
	it->second.muted = !it->second.muted;
	m_controller.SetMute(m_current_call_uid, it->second.muted);
	UpdateCallControls();
}

void MainWindow::OnHoldClick(IInspectable const &, RoutedEventArgs const &) {
	auto it = m_calls.find(m_current_call_uid);
	if (it == m_calls.end())
		return;
	it->second.held = !it->second.held;
	m_controller.SetHold(m_current_call_uid, it->second.held);
	UpdateCallControls();
}

void MainWindow::OnTransferClick(IInspectable const &, RoutedEventArgs const &) {
	if (m_current_call_uid == 0 || m_calls.find(m_current_call_uid) == m_calls.end())
		return;

	StackPanel panel;
	panel.Spacing(10);

	TextBox targetBox;
	targetBox.Header(box_value(L"Transfer Target (Extension or SIP URI)"));
	targetBox.PlaceholderText(L"e.g. 102");
	targetBox.Text(DialBox().Text());

	TextBlock hint;
	hint.Text(L"Choose Blind Transfer to hand off immediately, or Attended Consult to hold this call and speak with the target first.");
	hint.TextWrapping(TextWrapping::Wrap);
	hint.Opacity(0.75);
	hint.FontSize(12);

	panel.Children().Append(targetBox);
	panel.Children().Append(hint);

	uint32_t source_uid = m_current_call_uid;
	auto weak = get_weak();

	ContentDialog dlg;
	dlg.XamlRoot(RootGrid().XamlRoot());
	dlg.Title(box_value(L"Transfer Call"));
	dlg.Content(panel);
	dlg.PrimaryButtonText(L"Blind Transfer");
	dlg.SecondaryButtonText(L"Attended Consult");
	dlg.CloseButtonText(L"Cancel");
	dlg.DefaultButton(ContentDialogButton::Primary);

	dlg.PrimaryButtonClick([weak, source_uid, targetBox](ContentDialog const &, ContentDialogButtonClickEventArgs const &) {
		auto strong = weak.get();
		if (!strong)
			return;
		std::string target = trim_ascii(to_utf8(targetBox.Text()));
		if (!target.empty()) {
			strong->m_controller.TransferBlind(source_uid, target);
			strong->FooterLogText().Text(to_hstr("Sending blind transfer REFER to " + target + "..."));
		}
	});

	dlg.SecondaryButtonClick([weak, source_uid, targetBox](ContentDialog const &, ContentDialogButtonClickEventArgs const &) {
		auto strong = weak.get();
		if (!strong)
			return;
		std::string target = trim_ascii(to_utf8(targetBox.Text()));
		if (!target.empty()) {
			auto it = strong->m_calls.find(source_uid);
			if (it != strong->m_calls.end()) {
				it->second.held = true;
			}
			strong->m_controller.SetHold(source_uid, true);
			uint32_t consult_uid = 0;
			if (strong->m_controller.Dial(0, target, consult_uid) == 0 && consult_uid != 0) {
				strong->m_current_call_uid = consult_uid;
			}
			strong->FooterLogText().Text(to_hstr("Consulting " + target + " for attended transfer..."));
			strong->UpdateCallControls();
		}
	});

	dlg.ShowAsync();
}

void MainWindow::OnSwitchCallClick(IInspectable const &, RoutedEventArgs const &) {
	if (m_calls.size() < 2)
		return;
	auto it = m_calls.find(m_current_call_uid);
	if (it != m_calls.end()) {
		++it;
	}
	if (it == m_calls.end()) {
		it = m_calls.begin();
	}
	m_current_call_uid = it->first;
	UpdateCallControls();
}

void MainWindow::OnCompleteTransferClick(IInspectable const &, RoutedEventArgs const &) {
	if (m_calls.size() < 2 || m_current_call_uid == 0)
		return;

	uint32_t held_uid = 0;
	uint32_t active_uid = 0;
	for (const auto &kv : m_calls) {
		if (kv.second.state != TSIP_CALL_ESTABLISHED)
			continue;
		if (kv.second.held && held_uid == 0) {
			held_uid = kv.first;
		} else if (!kv.second.held && active_uid == 0) {
			active_uid = kv.first;
		}
	}

	uint32_t refer_call_uid = held_uid;
	uint32_t replace_call_uid = active_uid;
	if (refer_call_uid == 0 || replace_call_uid == 0 || refer_call_uid == replace_call_uid) {
		for (const auto &kv : m_calls) {
			if (kv.first != m_current_call_uid && kv.second.state == TSIP_CALL_ESTABLISHED) {
				refer_call_uid = kv.first;
				replace_call_uid = m_current_call_uid;
				break;
			}
		}
	}

	if (refer_call_uid != 0 && replace_call_uid != 0 && refer_call_uid != replace_call_uid) {
		m_controller.TransferAttended(refer_call_uid, replace_call_uid);
		FooterLogText().Text(L"Sending attended transfer REFER (Replaces)...");
	}
}

void MainWindow::OnBlfFilterChanged(IInspectable const &, TextChangedEventArgs const &) {
	RebuildBlfGrid();
}

void MainWindow::OnBlfClickModeChanged(IInspectable const &, SelectionChangedEventArgs const &) {
	if (m_initializing)
		return;
	m_blf_click_mode = (BlfInCallModeBox().SelectedIndex() == 1) ? 1 : 0;
	SaveSettings();
}

void MainWindow::OnCopyLogClick(IInspectable const &, RoutedEventArgs const &) {
	Windows::ApplicationModel::DataTransfer::DataPackage pkg;
	pkg.SetText(DiagLogBox().Text());
	Windows::ApplicationModel::DataTransfer::Clipboard::SetContent(pkg);
	FooterLogText().Text(L"Diagnostics log copied to clipboard.");
}

void MainWindow::OnClearLogClick(IInspectable const &, RoutedEventArgs const &) {
	DiagLogBox().Text(L"");
	FooterLogText().Text(L"Diagnostics log cleared.");
}

void MainWindow::OnVerboseSipTraceClick(IInspectable const &, RoutedEventArgs const &) {
	auto checked = VerboseSipTraceCheck().IsChecked();
	m_verbose_sip_trace = (checked && checked.Value());
	SaveSettings();
	if (m_controller.IsConnectedOrStarting()) {
		m_controller.SetSipTrace(m_verbose_sip_trace);
	}
	AppendDiagLog(std::string("[DIAG] Verbose SIP tracing ") + (m_verbose_sip_trace ? "enabled" : "disabled"));
}

void MainWindow::RebuildBlfGrid() {
	BlfWrapGrid().Children().Clear();
	const std::string filter = to_lower_ascii(trim_ascii(to_utf8(BlfFilterBox().Text())));
	size_t visibleCount = 0;

	for (size_t i = 0; i < m_blfs.size(); ++i) {
		auto &b = m_blfs[i];
		b.button = nullptr;
		b.accent_bar = nullptr;
		b.dot = nullptr;
		b.sub_text = nullptr;

		if (!filter.empty()) {
			std::string hay = to_lower_ascii(b.name + " " + b.extension);
			if (hay.find(filter) == std::string::npos)
				continue;
		}
		++visibleCount;

		Grid rootCardGrid;
		rootCardGrid.ColumnSpacing(10);
		ColumnDefinition cAccent;
		cAccent.Width(GridLength{4, GridUnitType::Pixel});
		ColumnDefinition cDot;
		cDot.Width(GridLength{14, GridUnitType::Pixel});
		ColumnDefinition cText;
		cText.Width(GridLength{1, GridUnitType::Star});
		rootCardGrid.ColumnDefinitions().Append(cAccent);
		rootCardGrid.ColumnDefinitions().Append(cDot);
		rootCardGrid.ColumnDefinitions().Append(cText);

		Border accentBar;
		accentBar.Width(4);
		accentBar.CornerRadius(CornerRadius{2, 2, 2, 2});
		accentBar.VerticalAlignment(VerticalAlignment::Stretch);
		accentBar.Margin(Thickness{0, 4, 0, 4});

		Shapes::Ellipse dot;
		dot.Width(10);
		dot.Height(10);
		dot.VerticalAlignment(VerticalAlignment::Center);

		StackPanel textPanel;
		textPanel.VerticalAlignment(VerticalAlignment::Center);
		textPanel.Spacing(2);

		TextBlock title;
		title.Text(to_hstr(b.name));
		title.FontSize(13);
		title.FontWeight(winrt::Microsoft::UI::Text::FontWeights::SemiBold());
		title.TextTrimming(TextTrimming::CharacterEllipsis);

		TextBlock extLine;
		extLine.Text(to_hstr("Ext " + b.extension));
		extLine.FontSize(11);
		extLine.Opacity(0.68);
		extLine.TextTrimming(TextTrimming::CharacterEllipsis);

		TextBlock sub;
		sub.FontSize(11);
		sub.Opacity(0.85);
		sub.TextTrimming(TextTrimming::CharacterEllipsis);

		textPanel.Children().Append(title);
		textPanel.Children().Append(extLine);
		textPanel.Children().Append(sub);

		Grid::SetColumn(accentBar, 0);
		Grid::SetColumn(dot, 1);
		Grid::SetColumn(textPanel, 2);
		rootCardGrid.Children().Append(accentBar);
		rootCardGrid.Children().Append(dot);
		rootCardGrid.Children().Append(textPanel);

		Button btn;
		btn.Margin(Thickness{4, 4, 4, 4});
		btn.Padding(Thickness{8, 6, 10, 6});
		btn.CornerRadius(CornerRadius{6, 6, 6, 6});
		btn.HorizontalAlignment(HorizontalAlignment::Stretch);
		btn.VerticalAlignment(VerticalAlignment::Stretch);
		btn.HorizontalContentAlignment(HorizontalAlignment::Stretch);
		btn.Content(rootCardGrid);
		ToolTipService::SetToolTip(btn, box_value(to_hstr("Click to call " + b.name + " (" + b.extension + "), or transfer while in a call")));

		std::string blfExt = b.extension;
		auto weak = get_weak();
		btn.Click([weak, blfExt](IInspectable const &, RoutedEventArgs const &) {
			auto strong = weak.get();
			if (!strong)
				return;
			if (!strong->m_controller.IsConnectedOrStarting() || blfExt.empty()) {
				strong->FooterLogText().Text(L"Not connected. Open Settings to configure a SIP account.");
				return;
			}
			auto it = strong->m_calls.find(strong->m_current_call_uid);
			if (it != strong->m_calls.end() && it->second.state == TSIP_CALL_ESTABLISHED) {
				if (strong->BlfInCallModeBox().SelectedIndex() == 0) {
					strong->m_controller.TransferBlind(strong->m_current_call_uid, blfExt);
					strong->FooterLogText().Text(to_hstr("Sending blind transfer REFER to " + blfExt + "..."));
				} else {
					it->second.held = true;
					strong->m_controller.SetHold(strong->m_current_call_uid, true);
					uint32_t consult_uid = 0;
					if (strong->m_controller.Dial(0, blfExt, consult_uid) == 0 && consult_uid != 0) {
						strong->m_current_call_uid = consult_uid;
					}
					strong->FooterLogText().Text(to_hstr("Consulting " + blfExt + " for attended transfer..."));
					strong->UpdateCallControls();
				}
			} else {
				uint32_t uid = 0;
				if (strong->m_controller.Dial(0, blfExt, uid) == 0 && uid != 0) {
					strong->m_current_call_uid = uid;
				}
				strong->FooterLogText().Text(to_hstr("Calling " + blfExt + "..."));
			}
		});

		b.button = btn;
		b.accent_bar = accentBar;
		b.dot = dot;
		b.sub_text = sub;
		BlfWrapGrid().Children().Append(btn);
		UpdateBlfVisual(i);
	}

	BlfCountText().Text(to_hstr(std::to_string(m_blfs.size())));
	BlfEmptyText().Visibility(visibleCount == 0 ? Visibility::Visible : Visibility::Collapsed);
}

void MainWindow::UpdateBlfVisual(size_t index) {
	if (index >= m_blfs.size())
		return;
	auto &b = m_blfs[index];
	if (!b.dot || !b.sub_text || !b.accent_bar)
		return;

	switch (b.state) {
	case TSIP_BLF_TERMINATED: {
		auto brush = SolidColorBrush(make_color(46, 160, 67)); // Available
		b.dot.Fill(brush);
		b.dot.Stroke(nullptr);
		b.dot.StrokeThickness(0);
		b.accent_bar.Background(brush);
		b.sub_text.Text(b.remote_text.empty() ? L"Available" : to_hstr("Available · " + b.remote_text));
		break;
	}
	case TSIP_BLF_EARLY: {
		auto brush = SolidColorBrush(make_color(210, 153, 34)); // Ringing
		b.dot.Fill(brush);
		b.dot.Stroke(nullptr);
		b.dot.StrokeThickness(0);
		b.accent_bar.Background(brush);
		b.sub_text.Text(b.remote_text.empty() ? L"Ringing" : to_hstr("Ringing: " + b.remote_text));
		break;
	}
	case TSIP_BLF_CONFIRMED: {
		auto brush = SolidColorBrush(make_color(218, 54, 51)); // Busy
		b.dot.Fill(brush);
		b.dot.Stroke(nullptr);
		b.dot.StrokeThickness(0);
		b.accent_bar.Background(brush);
		b.sub_text.Text(b.remote_text.empty() ? L"Busy" : to_hstr("Busy: " + b.remote_text));
		break;
	}
	case TSIP_BLF_OFFLINE: {
		auto brush = SolidColorBrush(make_color(110, 118, 129)); // Offline
		b.dot.Fill(brush);
		b.dot.Stroke(nullptr);
		b.dot.StrokeThickness(0);
		b.accent_bar.Background(brush);
		std::string label = b.remote_text.empty() ? "Offline" : ("Offline · " + b.remote_text);
		b.sub_text.Text(to_hstr(label));
		break;
	}
	case TSIP_BLF_UNKNOWN:
	default: {
		auto ring = SolidColorBrush(make_color(139, 148, 158)); // Unknown (hollow ring)
		b.dot.Fill(SolidColorBrush(make_color(0, 0, 0, 0)));
		b.dot.Stroke(ring);
		b.dot.StrokeThickness(1.5);
		b.accent_bar.Background(SolidColorBrush(make_color(139, 148, 158, 120)));
		b.sub_text.Text(m_controller.IsConnectedOrStarting() ? L"Unknown (awaiting PBX)" : L"Unknown");
		break;
	}
	}
}

void MainWindow::ResetAllBlfStates(tsip_blf_state_t state) {
	for (size_t i = 0; i < m_blfs.size(); ++i) {
		m_blfs[i].state = state;
		m_blfs[i].remote_text.clear();
		UpdateBlfVisual(i);
	}
}

void MainWindow::UpdateCallTimerDisplay() {
	auto it = m_calls.find(m_current_call_uid);
	if (it != m_calls.end() && it->second.has_connected) {
		auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
		                   std::chrono::steady_clock::now() - it->second.established_at)
		                   .count();
		CallTimerText().Text(to_hstr(format_duration(elapsed)));
	} else {
		CallTimerText().Text(L"");
	}
}

void MainWindow::UpdateCallControls() {
	const ActiveCallInfo *incomingCall = nullptr;
	bool anyConnected = false;
	for (const auto &kv : m_calls) {
		if (kv.second.state == TSIP_CALL_INCOMING && !incomingCall) {
			incomingCall = &kv.second;
		}
		if (kv.second.has_connected) {
			anyConnected = true;
		}
	}

	if (incomingCall) {
		std::string label = !incomingCall->peer_display.empty()
		                        ? (incomingCall->peer_display + " (" + incomingCall->peer + ")")
		                        : (!incomingCall->peer.empty() ? incomingCall->peer : ("Call #" + std::to_string(incomingCall->uid)));
		IncomingCallerText().Text(to_hstr(label));
		IncomingCallBanner().Visibility(Visibility::Visible);
	} else {
		IncomingCallBanner().Visibility(Visibility::Collapsed);
	}

	if (anyConnected) {
		if (!m_call_timer.IsEnabled()) {
			m_diag_tick_counter = 0;
			m_call_timer.Start();
		}
	} else {
		if (m_call_timer.IsEnabled()) {
			m_call_timer.Stop();
		}
		RtpDiagText().Text(L"RTP: No active media");
	}

	auto it = m_calls.find(m_current_call_uid);
	if (it == m_calls.end()) {
		CallStateText().Text(L"Idle - Ready");
		CallPeerText().Text(L"No active call");
		CallTimerText().Text(L"");
		MultiCallRow().Visibility(Visibility::Collapsed);
		AnswerBtn().IsEnabled(incomingCall != nullptr);
		MuteBtn().IsEnabled(false);
		MuteBtnIcon().Symbol(Symbol::Microphone);
		MuteBtnText().Text(L"Mute");
		HoldBtn().IsEnabled(false);
		HoldBtnIcon().Symbol(Symbol::Pause);
		HoldBtnText().Text(L"Hold");
		TransferBtn().IsEnabled(false);
		HangupBtn().IsEnabled(false);
		HangupBtn().ClearValue(Control::BackgroundProperty());
		HangupBtn().ClearValue(Control::ForegroundProperty());
		return;
	}

	const auto &c = it->second;
	std::string peerText = !c.peer_display.empty()
	                           ? (c.peer_display + " (" + c.peer + ")")
	                           : (!c.peer.empty() ? c.peer : ("Call #" + std::to_string(c.uid)));
	CallPeerText().Text(to_hstr(peerText));

	HangupBtn().IsEnabled(true);
	HangupBtn().Background(SolidColorBrush(make_color(196, 43, 28)));
	HangupBtn().Foreground(SolidColorBrush(make_color(255, 255, 255)));

	const bool established = (c.state == TSIP_CALL_ESTABLISHED);
	AnswerBtn().IsEnabled(c.state == TSIP_CALL_INCOMING || incomingCall != nullptr);
	MuteBtn().IsEnabled(established);
	MuteBtnIcon().Symbol(c.muted ? Symbol::Mute : Symbol::Microphone);
	MuteBtnText().Text(c.muted ? L"Unmute" : L"Mute");

	HoldBtn().IsEnabled(established);
	HoldBtnIcon().Symbol(c.held ? Symbol::Play : Symbol::Pause);
	HoldBtnText().Text(c.held ? L"Resume" : L"Hold");

	TransferBtn().IsEnabled(established);

	if (m_calls.size() >= 2) {
		MultiCallRow().Visibility(Visibility::Visible);
		MultiCallInfoText().Text(to_hstr(std::to_string(m_calls.size()) + " calls active"));
		bool hasSecondEstablished = false;
		for (const auto &kv : m_calls) {
			if (kv.first != m_current_call_uid && kv.second.state == TSIP_CALL_ESTABLISHED) {
				hasSecondEstablished = true;
				break;
			}
		}
		CompleteTransferBtn().IsEnabled(established && hasSecondEstablished);
	} else {
		MultiCallRow().Visibility(Visibility::Collapsed);
	}

	switch (c.state) {
	case TSIP_CALL_INCOMING: CallStateText().Text(L"Incoming Call"); break;
	case TSIP_CALL_OUTGOING: CallStateText().Text(L"Dialing..."); break;
	case TSIP_CALL_TRYING: CallStateText().Text(L"Trying..."); break;
	case TSIP_CALL_RINGING: CallStateText().Text(L"Ringing..."); break;
	case TSIP_CALL_PROGRESS: CallStateText().Text(L"In Progress..."); break;
	case TSIP_CALL_ESTABLISHED:
		if (c.held && c.muted)
			CallStateText().Text(L"On Hold · Muted");
		else if (c.held)
			CallStateText().Text(L"On Hold");
		else if (c.muted)
			CallStateText().Text(L"Connected · Muted");
		else
			CallStateText().Text(L"Connected");
		break;
	case TSIP_CALL_TRANSFER: CallStateText().Text(L"Transferring..."); break;
	case TSIP_CALL_TRANSFER_OOD: CallStateText().Text(L"Transferring..."); break;
	default: CallStateText().Text(L"Call Active"); break;
	}

	UpdateCallTimerDisplay();
}

void MainWindow::AppendDiagLog(const std::string &line) {
	m_controller.LogFileAsync(line);
	std::wstring cur = DiagLogBox().Text().c_str();
	if (cur.size() > 16000) {
		cur = cur.substr(cur.size() - 8000);
	}
	std::wstring add = to_hstr(line).c_str();
	if (!add.empty() && add.back() != L'\n')
		add += L"\r\n";
	hstring updated(cur + add);
	DiagLogBox().Text(updated);
	DiagLogBox().Select(static_cast<int32_t>(updated.size()), 0);
}

void MainWindow::ConnectWithCurrentConfig(const std::string &password) {
	m_is_registered = false;
	m_calls.clear();
	m_current_call_uid = 0;
	UpdateCallControls();

	SipAccountConfig acc{};
	acc.server = m_server;
	acc.port = m_port;
	acc.transport = m_transport;
	acc.proxy = m_proxy;
	acc.user = m_user;
	acc.auth_user = m_auth_user;
	acc.display_name = m_display_name;
	ResolveEffectiveAudioConfig(acc.audio_src_mod, acc.audio_src_dev, acc.audio_play_mod, acc.audio_play_dev);
	acc.log_sip = m_verbose_sip_trace;
	acc.reg_expires = 60;

	std::vector<BlfTargetConfig> blfs;
	blfs.reserve(m_blfs.size());
	for (const auto &b : m_blfs) {
		blfs.push_back({b.extension, b.name, 60});
	}

	RebuildBlfGrid();
	ResetAllBlfStates(TSIP_BLF_UNKNOWN);

	AccountSummaryText().Text(to_hstr(m_user + "@" + m_server));
	RegStatusDot().Fill(SolidColorBrush(make_color(210, 153, 34)));
	RegStatusText().Text(L"Connecting...");
	ReconnectBtn().IsEnabled(true);
	FooterLogText().Text(to_hstr("Starting SIP core for " + m_user + "@" + m_server + "..."));

	m_controller.ConnectAsync(acc, blfs, password);
}

void MainWindow::DisconnectCore() {
	m_is_registered = false;
	m_controller.DisconnectAsync();
	m_calls.clear();
	m_current_call_uid = 0;
	UpdateCallControls();
	ResetAllBlfStates(TSIP_BLF_OFFLINE);
	RegStatusDot().Fill(SolidColorBrush(make_color(110, 118, 129)));
	RegStatusText().Text(m_server.empty() || m_user.empty() ? L"Not Configured" : L"Disconnected");
	AccountSummaryText().Text(m_server.empty() || m_user.empty()
	                              ? L"No SIP account configured — open Settings to connect"
	                              : to_hstr(m_user + "@" + m_server + " — Disconnected"));
	ReconnectBtn().IsEnabled(!m_server.empty() && !m_user.empty());
	FooterLogText().Text(L"Disconnected from SIP server.");
}

void MainWindow::FlashWindowIfInactive() {
	try {
		HWND hwnd = winrt::Microsoft::UI::GetWindowFromWindowId(AppWindow().Id());
		if (hwnd && GetForegroundWindow() != hwnd) {
			FLASHWINFO fi{};
			fi.cbSize = sizeof(fi);
			fi.hwnd = hwnd;
			fi.dwFlags = FLASHW_TRAY | FLASHW_TIMERNOFG;
			fi.uCount = 5;
			fi.dwTimeout = 0;
			FlashWindowEx(&fi);
		}
	} catch (...) {
	}
}

void MainWindow::HandleCoreEvent(const tsip_event_t &ev) {
	switch (ev.type) {
	case TSIP_EVENT_APP_STATE:
		AppendDiagLog("[APP] state=" + std::to_string(static_cast<int>(ev.data.app.state)) +
		              " err=" + std::to_string(ev.data.app.err_code));
		if (ev.data.app.state == TSIP_APP_INIT_FAILED || ev.data.app.state == TSIP_APP_START_FAILED) {
			m_is_registered = false;
			RegStatusDot().Fill(SolidColorBrush(make_color(218, 54, 51)));
			RegStatusText().Text(to_hstr("Start Failed (err=" + std::to_string(ev.data.app.err_code) + ")"));
			ResetAllBlfStates(TSIP_BLF_OFFLINE);
		} else if (ev.data.app.state == TSIP_APP_STOPPED) {
			m_is_registered = false;
			if (!m_controller.IsConnectedOrStarting()) {
				RegStatusDot().Fill(SolidColorBrush(make_color(110, 118, 129)));
				RegStatusText().Text(m_server.empty() || m_user.empty() ? L"Not Configured" : L"Disconnected");
				ResetAllBlfStates(TSIP_BLF_OFFLINE);
			}
		}
		break;

	case TSIP_EVENT_REG_STATE:
		AppendDiagLog("[REG] acc=" + std::to_string(ev.data.reg.account_id) +
		              " state=" + std::to_string(static_cast<int>(ev.data.reg.state)) +
		              " code=" + std::to_string(ev.data.reg.sip_code) +
		              " reason=" + ev.data.reg.reason);
		switch (ev.data.reg.state) {
		case TSIP_REG_REGISTER_OK:
			m_is_registered = true;
			RegStatusDot().Fill(SolidColorBrush(make_color(46, 160, 67)));
			RegStatusText().Text(L"Registered");
			break;
		case TSIP_REG_REGISTERING:
			RegStatusDot().Fill(SolidColorBrush(make_color(210, 153, 34)));
			RegStatusText().Text(L"Registering...");
			break;
		case TSIP_REG_REGISTER_FAIL:
			m_is_registered = false;
			RegStatusDot().Fill(SolidColorBrush(make_color(218, 54, 51)));
			RegStatusText().Text(to_hstr(ev.data.reg.reason[0]
			                                 ? (std::string("Reg Failed: ") + ev.data.reg.reason)
			                                 : ("Reg Failed (" + std::to_string(ev.data.reg.sip_code) + ")")));
			ResetAllBlfStates(TSIP_BLF_OFFLINE);
			break;
		case TSIP_REG_UNREGISTERING:
			m_is_registered = false;
			RegStatusDot().Fill(SolidColorBrush(make_color(210, 153, 34)));
			RegStatusText().Text(L"Disconnecting...");
			break;
		case TSIP_REG_UNREGISTER_FAIL:
			m_is_registered = false;
			RegStatusDot().Fill(SolidColorBrush(make_color(218, 54, 51)));
			RegStatusText().Text(L"Unregister Failed");
			ResetAllBlfStates(TSIP_BLF_OFFLINE);
			break;
		default:
			m_is_registered = false;
			RegStatusDot().Fill(SolidColorBrush(make_color(110, 118, 129)));
			RegStatusText().Text(L"Unregistered");
			ResetAllBlfStates(TSIP_BLF_OFFLINE);
			break;
		}
		break;

	case TSIP_EVENT_BLF_STATE:
		if (ev.data.blf.contact_id >= 0 && static_cast<size_t>(ev.data.blf.contact_id) < m_blfs.size()) {
			auto &b = m_blfs[ev.data.blf.contact_id];
			if (ev.data.blf.extension[0] && b.extension != ev.data.blf.extension) {
				AppendDiagLog("[UI] BLF event id=" + std::to_string(ev.data.blf.contact_id) +
				              " ext=" + ev.data.blf.extension + " applied=0 (ext mismatch: ui=" + b.extension + ")");
				break;
			}
			AppendDiagLog("[UI] BLF event id=" + std::to_string(ev.data.blf.contact_id) +
			              " ext=" + ev.data.blf.extension +
			              " state=" + std::to_string(static_cast<int>(ev.data.blf.state)) + " applied=1");
			b.state = ev.data.blf.state;
			std::string rem = ev.data.blf.remote_display[0] ? ev.data.blf.remote_display : ev.data.blf.remote_identity;
			if (!rem.empty()) {
				if (ev.data.blf.direction == TSIP_BLF_DIR_INITIATOR)
					rem = "-> " + rem;
				else if (ev.data.blf.direction == TSIP_BLF_DIR_RECIPIENT)
					rem = "<- " + rem;
			}
			b.remote_text = rem;
			UpdateBlfVisual(static_cast<size_t>(ev.data.blf.contact_id));
		}
		break;

	case TSIP_EVENT_CALL_STATE: {
		AppendDiagLog("[CALL] uid=" + std::to_string(ev.data.call.call_uid) +
		              " state=" + std::to_string(static_cast<int>(ev.data.call.state)) +
		              " code=" + std::to_string(ev.data.call.sip_code) +
		              " peer=" + ev.data.call.peer +
		              " reason=" + ev.data.call.reason);
		if (ev.data.call.state == TSIP_CALL_CLOSED) {
			if (ev.data.call.reason[0] || ev.data.call.sip_code > 0) {
				std::string msg = "Call ended";
				if (ev.data.call.sip_code > 0)
					msg += " (" + std::to_string(ev.data.call.sip_code) + ")";
				if (ev.data.call.reason[0])
					msg += ": " + std::string(ev.data.call.reason);
				FooterLogText().Text(to_hstr(msg));
			} else {
				FooterLogText().Text(L"Call ended.");
			}
			m_calls.erase(ev.data.call.call_uid);
			if (m_current_call_uid == ev.data.call.call_uid) {
				m_current_call_uid = m_calls.empty() ? 0 : m_calls.begin()->first;
			}
			AppendDiagLog("[UI] Active call removed uid=" + std::to_string(ev.data.call.call_uid) +
			              " remaining=" + std::to_string(m_calls.size()));
			if (m_calls.empty()) {
				m_runtime_mic_error.clear();
				m_runtime_speaker_error.clear();
				EvaluateAudioHealth();
			}
		} else {
			auto &c = m_calls[ev.data.call.call_uid];
			c.uid = ev.data.call.call_uid;
			c.state = ev.data.call.state;
			if (ev.data.call.peer[0])
				c.peer = ev.data.call.peer;
			if (ev.data.call.peer_display[0])
				c.peer_display = ev.data.call.peer_display;
			if (ev.data.call.state == TSIP_CALL_ESTABLISHED && !c.has_connected) {
				c.has_connected = true;
				c.established_at = std::chrono::steady_clock::now();
				m_controller.RequestCallDiagnostics(ev.data.call.call_uid);
			}
			if (ev.data.call.state == TSIP_CALL_INCOMING) {
				m_current_call_uid = ev.data.call.call_uid;
				FlashWindowIfInactive();
			} else if (m_current_call_uid == 0) {
				m_current_call_uid = ev.data.call.call_uid;
			}
			AppendDiagLog("[UI] Active call updated uid=" + std::to_string(ev.data.call.call_uid) +
			              " state=" + std::to_string(static_cast<int>(ev.data.call.state)) +
			              " count=" + std::to_string(m_calls.size()));
		}
		UpdateCallControls();
		break;
	}

	case TSIP_EVENT_AUDIO_ERROR: {
		std::string msg = ev.data.audio_err.message[0] ? ev.data.audio_err.message : "Audio device error";
		AppendDiagLog("[AUDIO_ERR] uid=" + std::to_string(ev.data.audio_err.call_uid) +
		              " cap=" + std::to_string(ev.data.audio_err.is_capture) +
		              " err=" + std::to_string(ev.data.audio_err.err_code) +
		              " msg=" + msg);
		if (ev.data.audio_err.err_code == 0) {
			if (ev.data.audio_err.is_capture)
				m_runtime_mic_error.clear();
			else
				m_runtime_speaker_error.clear();
			FooterLogText().Text(to_hstr(msg));
		} else {
			if (ev.data.audio_err.is_capture)
				m_runtime_mic_error = msg + " (err=" + std::to_string(ev.data.audio_err.err_code) + ")";
			else
				m_runtime_speaker_error = msg + " (err=" + std::to_string(ev.data.audio_err.err_code) + ")";
			FooterLogText().Text(to_hstr("Audio error: " + msg));
		}
		EvaluateAudioHealth();
		break;
	}

	case TSIP_EVENT_TRANSFER_STATE: {
		std::string reason = ev.data.transfer.reason;
		AppendDiagLog("[XFER] uid=" + std::to_string(ev.data.transfer.call_uid) +
		              " state=" + std::to_string(static_cast<int>(ev.data.transfer.state)) +
		              " code=" + std::to_string(ev.data.transfer.sip_code) +
		              " reason=" + reason);
		if (ev.data.transfer.state == TSIP_TRANSFER_IN_PROGRESS) {
			FooterLogText().Text(L"Transfer in progress (awaiting SIP NOTIFY)...");
		} else if (ev.data.transfer.state == TSIP_TRANSFER_SUCCEEDED) {
			FooterLogText().Text(L"Transfer succeeded (200 OK NOTIFY).");
		} else {
			std::string errMsg = "Transfer failed";
			if (ev.data.transfer.sip_code > 0)
				errMsg += " (" + std::to_string(ev.data.transfer.sip_code) + ")";
			if (!reason.empty())
				errMsg += ": " + reason;
			FooterLogText().Text(to_hstr(errMsg));
		}
		break;
	}

	case TSIP_EVENT_CALL_DIAGNOSTICS: {
		if (ev.data.diag.call_uid != m_current_call_uid)
			break;
		std::ostringstream oss;
		oss << "RTP: "
		    << (ev.data.diag.tx_codec[0] ? ev.data.diag.tx_codec : "-") << "/"
		    << (ev.data.diag.rx_codec[0] ? ev.data.diag.rx_codec : "-")
		    << " | " << (ev.data.diag.local_rtp[0] ? ev.data.diag.local_rtp : "?")
		    << " -> " << (ev.data.diag.remote_rtp[0] ? ev.data.diag.remote_rtp : "?")
		    << " | TX=" << ev.data.diag.tx_packets << " RX=" << ev.data.diag.rx_packets
		    << " | JBufLost=" << ev.data.diag.jbuf_lost;
		if (ev.data.diag.rtcp_valid) {
			oss << " | Jitter=" << (ev.data.diag.rx_jitter_us / 1000) << "ms";
		}
		oss << " | Mic=" << (ev.data.diag.tx_audio_active ? "OK" : "DOWN")
		    << " Spk=" << (ev.data.diag.rx_audio_active ? "OK" : "DOWN");
		RtpDiagText().Text(to_hstr(oss.str()));
		break;
	}

	case TSIP_EVENT_LOG: {
		std::string msg = trim_ascii(ev.data.log.message);
		if (!msg.empty() && msg.rfind("[BLF]", 0) != 0 && msg.rfind("[CALL]", 0) != 0) {
			FooterLogText().Text(to_hstr(msg));
		}
		AppendDiagLog(std::string("[RE] ") + ev.data.log.message);
		break;
	}

	default:
		break;
	}
}

} // namespace winrt::tsip_winui::implementation
