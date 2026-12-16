#include "pch.h"
#include "MainWindow.xaml.h"
#include "MainWindow.xaml.g.hpp"
#include "BlfConfigHelper.h"
#include "LogRedactor.h"
#if __has_include("MainWindow.g.cpp")
#include "MainWindow.g.cpp"
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

#include <winrt/Microsoft.UI.Input.h>
#include <winrt/Microsoft.UI.Interop.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <winrt/Microsoft.UI.Text.h>
#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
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

std::filesystem::path get_phonebook_path() {
	return get_settings_path().parent_path() / L"phonebook.json";
}

std::filesystem::path get_history_path() {
	return get_settings_path().parent_path() / L"call_history.json";
}

std::filesystem::path get_company_cache_path() {
	return get_settings_path().parent_path() / L"company_contacts_cache.json";
}

std::filesystem::path get_log_dir_path() {
	return get_settings_path().parent_path();
}

std::filesystem::path get_executable_dir() {
	wchar_t buf[MAX_PATH]{};
	DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
	if (n == 0 || n >= MAX_PATH)
		return std::filesystem::current_path();
	return std::filesystem::path(buf).parent_path();
}

std::string format_local_timestamp(uint64_t utc_ms) {
	if (utc_ms == 0)
		return "";
	// Windows FILETIME epoch is 1601-01-01; Unix epoch is 11644473600 seconds later.
	const uint64_t ft_ticks = (utc_ms + 11644473600000ULL) * 10000ULL;
	FILETIME utc_ft{};
	utc_ft.dwLowDateTime = static_cast<DWORD>(ft_ticks & 0xFFFFFFFFULL);
	utc_ft.dwHighDateTime = static_cast<DWORD>((ft_ticks >> 32) & 0xFFFFFFFFULL);
	FILETIME local_ft{};
	SYSTEMTIME st{};
	if (!FileTimeToLocalFileTime(&utc_ft, &local_ft) || !FileTimeToSystemTime(&local_ft, &st))
		return "";

	wchar_t dateBuf[64]{};
	wchar_t timeBuf[64]{};
	GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &st, nullptr, dateBuf, 64, nullptr);
	GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &st, nullptr, timeBuf, 64);

	std::wstring combined = std::wstring(dateBuf) + L" " + std::wstring(timeBuf);
	int len = WideCharToMultiByte(CP_UTF8, 0, combined.c_str(), -1, nullptr, 0, nullptr, nullptr);
	if (len <= 1)
		return "";
	std::string out(static_cast<size_t>(len - 1), '\0');
	WideCharToMultiByte(CP_UTF8, 0, combined.c_str(), -1, out.data(), len, nullptr, nullptr);
	return out;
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
		std::filesystem::path icoPath = get_executable_dir() / L"Assets" / L"cws_logo.ico";
		if (std::filesystem::exists(icoPath)) {
			appWindow.SetIcon(winrt::hstring(icoPath.wstring()));
		}
		if (HWND hwnd = winrt::Microsoft::UI::GetWindowFromWindowId(appWindow.Id())) {
			HINSTANCE hInst = GetModuleHandleW(nullptr);
			HICON hBig = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(IDI_CWS_APPICON), IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR));
			HICON hSmall = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(IDI_CWS_APPICON), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));
			if (hBig) SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hBig));
			if (hSmall) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hSmall));
		}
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

	m_sidecar = tsip_winui_cfg::CreateDefaultSidecarLayout();
	m_session_epoch = static_cast<uint64_t>(
	    std::chrono::duration_cast<std::chrono::milliseconds>(
	        std::chrono::system_clock::now().time_since_epoch())
	        .count());

	LoadSettings();
	{
		std::string pbWarn, histWarn;
		if (!m_phonebook.Load(get_phonebook_path(), &pbWarn) && !pbWarn.empty()) {
			m_startup_sec_warnings.push_back(pbWarn);
		}
		if (!m_history.Load(get_history_path(), &histWarn) && !histWarn.empty()) {
			m_startup_sec_warnings.push_back(histWarn);
		}
	}
	StartDirectoryWriter();
	BlfInCallModeBox().SelectedIndex(m_blf_click_mode == 1 ? 1 : 0);
	BlfDensityBox().SelectedIndex(static_cast<int>(m_sidecar.density));
	CallVolumeSlider().Value(static_cast<double>(m_call_volume));
	CallVolumeText().Text(to_hstr(std::to_string(m_call_volume) + "%"));
	m_controller.SetSpeakerVolume(m_call_volume);
	{
		std::string cacheErr;
		m_company_dir.LoadCache(get_company_cache_path(), cacheErr);
	}
	ApplyThemeMode();
	UpdateSidecarChrome();
	RebuildSidecarGrid();
	UpdateWorkspaceTabChrome();
	RebuildContactsList();
	RebuildHistoryList();
	UpdateMissedBadge();
	UpdateVoicemailUi();
	UpdateResponsiveLayout(1080.0);
	if (!m_company_csv_path.empty()) {
		RefreshCompanyDirectoryAsync(false);
	}
	m_company_refresh_timer = DispatcherTimer();
	m_company_refresh_timer.Interval(std::chrono::minutes((std::max)(1, m_company_refresh_min)));
	m_company_refresh_timer.Tick([this](auto &&, auto &&) {
		if (!m_company_csv_path.empty()) {
			RefreshCompanyDirectoryAsync(false);
		}
	});
	m_company_refresh_timer.Start();

	RefreshAudioInventory(false, false);

	m_sound_logic.UpdateSettings({m_ringtone_enabled, m_ringtone_volume, m_keypad_sounds_enabled, m_ringback_enabled});
	m_sound_mgr.SetDevices(m_ringtone_device_id, m_speaker_id);

	auto aliveFlag = m_ui_alive;
	auto weak = get_weak();
	m_sound_mgr.Start([dq, aliveFlag, weak](const std::string &msg) {
		if (!aliveFlag->load(std::memory_order_acquire) || !dq)
			return;
		dq.TryEnqueue([aliveFlag, weak, msg]() {
			if (!aliveFlag->load(std::memory_order_acquire))
				return;
			if (auto strong = weak.get()) {
				strong->AppendDiagLog(msg);
			}
		});
	});

	m_notif_mgr.SetEnabled(m_desktop_notifications_enabled);
	m_notif_mgr.Initialize(
	    dq,
	    [weak](const std::string &action) {
		    if (auto strong = weak.get()) {
			    strong->RestoreFromTray();
			    if (action == "voicemail") {
				    strong->VoicemailBtn().Focus(FocusState::Programmatic);
				    strong->FooterLogText().Text(L"New voicemail available — click Voicemail to listen.");
			    }
		    }
	    },
	    [weak](const std::string &msg) {
		    if (auto strong = weak.get()) {
			    strong->AppendDiagLog(msg);
		    }
	    });

	{
		tsip_win32::TrayCallbacks trayCb{};
		trayCb.on_open = [dq, aliveFlag, weak]() {
			if (!aliveFlag->load(std::memory_order_acquire) || !dq) return;
			dq.TryEnqueue([aliveFlag, weak]() {
				if (aliveFlag->load(std::memory_order_acquire))
					if (auto strong = weak.get()) strong->RestoreFromTray();
			});
		};
		trayCb.on_voicemail = [dq, aliveFlag, weak]() {
			if (!aliveFlag->load(std::memory_order_acquire) || !dq) return;
			dq.TryEnqueue([aliveFlag, weak]() {
				if (aliveFlag->load(std::memory_order_acquire))
					if (auto strong = weak.get()) {
						strong->RestoreFromTray();
						strong->OnVoicemailClick(nullptr, RoutedEventArgs{});
					}
			});
		};
		trayCb.on_settings = [dq, aliveFlag, weak]() {
			if (!aliveFlag->load(std::memory_order_acquire) || !dq) return;
			dq.TryEnqueue([aliveFlag, weak]() {
				if (aliveFlag->load(std::memory_order_acquire))
					if (auto strong = weak.get()) {
						strong->RestoreFromTray();
						strong->OnSettingsClick(nullptr, RoutedEventArgs{});
					}
			});
		};
		trayCb.on_exit = [dq, aliveFlag, weak]() {
			if (!aliveFlag->load(std::memory_order_acquire) || !dq) return;
			dq.TryEnqueue([aliveFlag, weak]() {
				if (aliveFlag->load(std::memory_order_acquire))
					if (auto strong = weak.get()) strong->RequestFullExit();
			});
		};
		trayCb.on_resume = [dq, aliveFlag, weak]() {
			if (!aliveFlag->load(std::memory_order_acquire) || !dq) return;
			dq.TryEnqueue([aliveFlag, weak]() {
				if (aliveFlag->load(std::memory_order_acquire))
					if (auto strong = weak.get()) strong->OnSystemResume();
			});
		};
		trayCb.on_system_shutdown = [dq, aliveFlag, weak]() {
			if (!aliveFlag->load(std::memory_order_acquire) || !dq) return;
			dq.TryEnqueue([aliveFlag, weak]() {
				if (aliveFlag->load(std::memory_order_acquire))
					if (auto strong = weak.get()) strong->RequestFullExit();
			});
		};
		m_tray_mgr.Initialize(trayCb, IDI_CWS_APPICON);
	}

	if (auto appWindow = AppWindow()) {
		appWindow.Closing([this](winrt::Microsoft::UI::Windowing::AppWindow const &, winrt::Microsoft::UI::Windowing::AppWindowClosingEventArgs const &args) {
			if (tsip_win32::DecideWindowCloseAction(m_close_to_tray, m_force_exit, false) ==
			    tsip_win32::TrayCloseDecision::HideToTray) {
				args.Cancel(true);
				HideToTray();
			}
		});
	}

	m_early_media_timer = DispatcherTimer();
	m_early_media_timer.Interval(std::chrono::milliseconds(250));
	m_early_media_timer.Tick([weak](auto &&, auto &&) {
		auto strong = weak.get();
		if (!strong)
			return;
		strong->m_sound_logic.OnTick(NowMs());
		for (const auto &kv : strong->m_calls) {
			if (kv.second.state == TSIP_CALL_PROGRESS || kv.second.state == TSIP_CALL_RINGING) {
				strong->m_controller.RequestCallDiagnostics(kv.first);
			}
		}
		strong->SyncSoundState();
	});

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

	SizeChanged([weak](auto &&, WindowSizeChangedEventArgs const &args) {
		if (auto strong = weak.get()) {
			strong->UpdateResponsiveLayout(args.Size().Width);
		}
	});

	SidecarGrid().Background(SolidColorBrush(make_color(0, 0, 0, 0)));
	SidecarGrid().PointerMoved([weak](IInspectable const &, PointerRoutedEventArgs const &e) {
		auto strong = weak.get();
		if (!strong || !strong->m_sidecar_editing || !strong->m_drag_pointer_down || strong->m_drag_key_id.empty())
			return;
		auto pt = e.GetCurrentPoint(strong->SidecarGrid()).Position();
		if (!strong->m_drag_active) {
			const float dx = pt.X - strong->m_drag_start_pt.X;
			const float dy = pt.Y - strong->m_drag_start_pt.Y;
			if (std::hypot(dx, dy) < 6.0f)
				return;
			strong->m_drag_active = true;
			for (const auto &slot : strong->m_sidecar_edit_slots) {
				if (slot.row == strong->m_drag_src_row && slot.col == strong->m_drag_src_col && slot.border) {
					slot.border.Opacity(0.35);
					break;
				}
			}
			if (const auto *k = tsip_winui_cfg::FindKeyById(strong->m_sidecar_draft, strong->m_drag_key_id)) {
				strong->SidecarDragGhostText().Text(to_hstr(k->display_name + " (" + k->extension + ")"));
			}
			strong->SidecarDragGhost().Visibility(Visibility::Visible);
			strong->AppendDiagLog("[BLF_DND] DragStart key=" + strong->m_drag_key_id +
			                      " from=(" + std::to_string(strong->m_drag_src_row) + "," +
			                      std::to_string(strong->m_drag_src_col) + ")");
		}
		Canvas::SetLeft(strong->SidecarDragGhost(), static_cast<double>(pt.X) + 12.0);
		Canvas::SetTop(strong->SidecarDragGhost(), static_cast<double>(pt.Y) - 16.0);

		int hr = -1, hc = -1;
		if (strong->HitTestSidecarSlot(pt, hr, hc) &&
		    !(hr == strong->m_drag_src_row && hc == strong->m_drag_src_col)) {
			strong->m_drag_hover_row = hr;
			strong->m_drag_hover_col = hc;
		} else {
			strong->m_drag_hover_row = -1;
			strong->m_drag_hover_col = -1;
		}
		strong->UpdateDragHoverHighlight(strong->m_drag_hover_row, strong->m_drag_hover_col);
		e.Handled(true);
	});

	SidecarGrid().PointerReleased([weak](IInspectable const &, PointerRoutedEventArgs const &e) {
		auto strong = weak.get();
		if (!strong || !strong->m_sidecar_editing || !strong->m_drag_pointer_down || strong->m_drag_key_id.empty())
			return;
		const bool wasDragging = strong->m_drag_active;
		const std::string dragId = strong->m_drag_key_id;
		const int srcR = strong->m_drag_src_row;
		const int srcC = strong->m_drag_src_col;
		auto pt = e.GetCurrentPoint(strong->SidecarGrid()).Position();
		strong->ResetPointerDragVisuals();
		strong->m_last_drag_end = std::chrono::steady_clock::now();
		e.Handled(true);

		if (wasDragging) {
			int dstR = -1, dstC = -1;
			if (strong->HitTestSidecarSlot(pt, dstR, dstC) && !(dstR == srcR && dstC == srcC)) {
				const auto *src = tsip_winui_cfg::FindKeyById(strong->m_sidecar_draft, dragId);
				if (src && tsip_winui_cfg::MoveOrSwapKey(strong->m_sidecar_draft, src->row, src->col, dstR, dstC)) {
					strong->AppendDiagLog("[BLF_DND] Drop key=" + dragId +
					                      " -> (" + std::to_string(dstR) + "," + std::to_string(dstC) + ")");
					strong->ScheduleSidecarRebuild();
				}
			} else {
				strong->AppendDiagLog("[BLF_DND] Drop ignored key=" + dragId + " (outside valid target)");
			}
		} else {
			strong->OpenEditKeyDialog(srcR, srcC);
		}
	});

	SidecarGrid().PointerCanceled([weak](IInspectable const &, PointerRoutedEventArgs const &) {
		auto strong = weak.get();
		if (strong && strong->m_drag_pointer_down) {
			strong->AppendDiagLog("[BLF_DND] PointerCanceled key=" + strong->m_drag_key_id);
			strong->ResetPointerDragVisuals();
		}
	});

	RootGrid().PointerReleased([weak](IInspectable const &, PointerRoutedEventArgs const &) {
		auto strong = weak.get();
		if (strong && strong->m_drag_pointer_down) {
			strong->AppendDiagLog("[BLF_DND] Out-of-grid PointerReleased key=" + strong->m_drag_key_id);
			strong->ResetPointerDragVisuals();
			strong->m_last_drag_end = std::chrono::steady_clock::now();
		}
	});

	if (!m_server.empty() && !m_user.empty()) {
		if (!m_session_password.empty()) {
			AccountSummaryText().Text(to_hstr(m_user + "@" + m_server + " — Connecting..."));
			RegStatusText().Text(L"Connecting...");
		} else {
			AccountSummaryText().Text(to_hstr(m_user + "@" + m_server + " — Disconnected (open Settings to enter password)"));
			RegStatusText().Text(L"Disconnected");
		}
	}

	for (const auto &w : m_startup_sec_warnings) {
		AppendDiagLog("[SEC] " + w);
	}

	m_reconnect_timer = DispatcherTimer();
	m_reconnect_timer.Tick([weak](auto &&, auto &&) {
		auto strong = weak.get();
		if (!strong)
			return;
		strong->m_reconnect_timer.Stop();
		strong->m_reconnect_policy.OnReconnectDispatched();
		if (strong->m_reconnect_policy.IsAuthHalted() || strong->m_is_registered)
			return;
		if (strong->m_controller.IsConnectedOrStarting()) {
			strong->AppendDiagLog("[NET] Executing scheduled backoff reconnect (ResetTransport + Register)");
			strong->m_controller.ResetTransport();
			strong->m_controller.Register(0);
		} else if (!strong->m_server.empty() && !strong->m_user.empty()) {
			strong->AppendDiagLog("[NET] Executing scheduled backoff reconnect (ConnectWithCurrentConfig)");
			strong->ConnectWithCurrentConfig(strong->m_session_password);
		}
	});

	m_audio_debounce_timer = DispatcherTimer();
	m_audio_debounce_timer.Interval(std::chrono::milliseconds(250));
	m_audio_debounce_timer.Tick([weak, dq, aliveFlag](auto &&, auto &&) {
		auto strong = weak.get();
		if (!strong)
			return;
		strong->m_audio_debounce_timer.Stop();
		std::thread([dq, aliveFlag, weak]() {
			auto inv = tsip_win32::WindowsAudioManager::Enumerate();
			if (!aliveFlag->load(std::memory_order_acquire) || !dq)
				return;
			dq.TryEnqueue([aliveFlag, weak, inv = std::move(inv)]() mutable {
				if (!aliveFlag->load(std::memory_order_acquire))
					return;
				if (auto s2 = weak.get()) {
					s2->m_audio_inv = std::move(inv);
					s2->RefreshAudioInventory(true, true);
					s2->m_sound_mgr.SetDevices(s2->m_ringtone_device_id, s2->m_speaker_id);
					s2->m_sound_mgr.NotifyAudioDeviceChanged();
				}
			});
		}).detach();
	});

	m_net_debounce_timer = DispatcherTimer();
	m_net_debounce_timer.Interval(std::chrono::milliseconds(1500));
	m_net_debounce_timer.Tick([weak](auto &&, auto &&) {
		auto strong = weak.get();
		if (!strong)
			return;
		strong->m_net_debounce_timer.Stop();
		if (strong->m_reconnect_policy.IsAuthHalted()) {
			strong->AppendDiagLog("[NET] Network change ignored while auth-halted; fix credentials or click Reconnect.");
			return;
		}
		if (strong->m_controller.IsConnectedOrStarting()) {
			strong->AppendDiagLog("[NET] Network interface changed — resetting SIP transport and re-registering.");
			strong->m_controller.ResetTransport();
			strong->m_controller.Register(0);
		} else if (!strong->m_server.empty() && !strong->m_user.empty() && !strong->m_session_password.empty()) {
			strong->AppendDiagLog("[NET] Network interface changed while disconnected — reconnecting.");
			strong->ConnectWithCurrentConfig(strong->m_session_password);
		}
	});

	m_net_monitor.Start([dq, aliveFlag, weak]() {
		if (!aliveFlag->load(std::memory_order_acquire) || !dq)
			return;
		dq.TryEnqueue([aliveFlag, weak]() {
			if (!aliveFlag->load(std::memory_order_acquire))
				return;
			if (auto strong = weak.get()) {
				strong->OnNetworkChanged();
			}
		});
	});

	m_initializing = false;

	if (!m_server.empty() && !m_user.empty() && !m_session_password.empty()) {
		ConnectWithCurrentConfig(m_session_password);
	}

	Closed([this](auto &&, auto &&) {
		m_ui_alive->store(false, std::memory_order_release);
		m_tray_mgr.Shutdown();
		m_net_monitor.Stop();
		m_audio_mgr.StopMonitoring();
		if (m_call_timer) {
			m_call_timer.Stop();
		}
		if (m_early_media_timer) {
			m_early_media_timer.Stop();
		}
		if (m_reconnect_timer) {
			m_reconnect_timer.Stop();
		}
		if (m_audio_debounce_timer) {
			m_audio_debounce_timer.Stop();
		}
		if (m_net_debounce_timer) {
			m_net_debounce_timer.Stop();
		}
		m_sound_logic.SetTestRingtone(false);
		m_sound_logic.ResetAllCalls();
		m_sound_mgr.Shutdown();
		m_notif_mgr.Shutdown();
		m_controller.Shutdown();
		StopDirectoryWriter();
		tsip_win32::WindowsCredentialStore::SecureClear(m_session_password);
	});
}

MainWindow::~MainWindow() {
	m_ui_alive->store(false, std::memory_order_release);
	m_tray_mgr.Shutdown();
	m_net_monitor.Stop();
	m_audio_mgr.StopMonitoring();
	if (m_call_timer) {
		m_call_timer.Stop();
	}
	if (m_early_media_timer) {
		m_early_media_timer.Stop();
	}
	if (m_reconnect_timer) {
		m_reconnect_timer.Stop();
	}
	if (m_audio_debounce_timer) {
		m_audio_debounce_timer.Stop();
	}
	if (m_net_debounce_timer) {
		m_net_debounce_timer.Stop();
	}
	if (m_diag_auto_off_timer) {
		m_diag_auto_off_timer.Stop();
	}
	if (m_company_refresh_timer) {
		m_company_refresh_timer.Stop();
	}
	m_sound_logic.SetTestRingtone(false);
	m_sound_logic.ResetAllCalls();
	m_sound_mgr.Shutdown();
	m_notif_mgr.Shutdown();
	m_controller.Shutdown();
	StopDirectoryWriter();
	tsip_win32::WindowsCredentialStore::SecureClear(m_session_password);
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
		std::string rawJson = oss.str();
		if (rawJson.size() >= 3 &&
		    static_cast<unsigned char>(rawJson[0]) == 0xEF &&
		    static_cast<unsigned char>(rawJson[1]) == 0xBB &&
		    static_cast<unsigned char>(rawJson[2]) == 0xBF) {
			rawJson.erase(0, 3);
		}
		Windows::Data::Json::JsonObject obj;
		if (!Windows::Data::Json::JsonObject::TryParse(to_hstr(rawJson), obj))
			return;

		if (obj.HasKey(L"server"))
			m_server = to_utf8(obj.GetNamedString(L"server", L""));
		if (obj.HasKey(L"port")) {
			int port = static_cast<int>(obj.GetNamedNumber(L"port", 5060));
			if (port > 0 && port <= 65535)
				m_port = port;
		}
		if (obj.HasKey(L"transport")) {
			std::string tr = to_lower_ascii(trim_ascii(to_utf8(obj.GetNamedString(L"transport", L"udp"))));
			if (tr == "tls")
				m_transport = TSIP_TRANSPORT_TLS;
			else if (tr == "tcp")
				m_transport = TSIP_TRANSPORT_TCP;
			else
				m_transport = TSIP_TRANSPORT_UDP;
		}
		if (obj.HasKey(L"media_enc")) {
			std::string me = to_lower_ascii(trim_ascii(to_utf8(obj.GetNamedString(L"media_enc", L"none"))));
			if (me == "srtp-mand")
				m_media_enc = TSIP_MEDIA_ENC_SRTP_MANDATORY;
			else if (me == "srtp")
				m_media_enc = TSIP_MEDIA_ENC_SRTP_OPTIONAL;
			else
				m_media_enc = TSIP_MEDIA_ENC_NONE;
		}
		if (obj.HasKey(L"tls_ca_file"))
			m_tls_ca_file = trim_ascii(to_utf8(obj.GetNamedString(L"tls_ca_file", L"")));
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
		if (obj.HasKey(L"audio_fallback_to_default"))
			m_audio_fallback_to_default = obj.GetNamedBoolean(L"audio_fallback_to_default", true);
		if (obj.HasKey(L"verbose_sip_trace"))
			m_verbose_sip_trace = obj.GetNamedBoolean(L"verbose_sip_trace", false);
		if (obj.HasKey(L"ringtone_enabled"))
			m_ringtone_enabled = obj.GetNamedBoolean(L"ringtone_enabled", true);
		if (obj.HasKey(L"ringtone_volume"))
			m_ringtone_volume = tsip_win32::ClampVolumePercent(static_cast<int>(obj.GetNamedNumber(L"ringtone_volume", 80)));
		if (obj.HasKey(L"call_volume"))
			m_call_volume = tsip_win32::ClampVolumePercent(static_cast<int>(obj.GetNamedNumber(L"call_volume", 100)));
		if (obj.HasKey(L"ringtone_device_id"))
			m_ringtone_device_id = to_utf8(obj.GetNamedString(L"ringtone_device_id", L""));
		if (obj.HasKey(L"ringtone_device_name"))
			m_ringtone_device_name = to_utf8(obj.GetNamedString(L"ringtone_device_name", L""));
		if (obj.HasKey(L"keypad_sounds_enabled"))
			m_keypad_sounds_enabled = obj.GetNamedBoolean(L"keypad_sounds_enabled", true);
		if (obj.HasKey(L"ringback_enabled"))
			m_ringback_enabled = obj.GetNamedBoolean(L"ringback_enabled", true);
		if (obj.HasKey(L"desktop_notifications_enabled"))
			m_desktop_notifications_enabled = obj.GetNamedBoolean(L"desktop_notifications_enabled", true);
		if (obj.HasKey(L"voicemail_dial")) {
			m_voicemail_dial = trim_ascii(to_utf8(obj.GetNamedString(L"voicemail_dial", L"*97")));
			if (m_voicemail_dial.empty())
				m_voicemail_dial = "*97";
		}
		if (obj.HasKey(L"mwi_enabled"))
			m_mwi_enabled = obj.GetNamedBoolean(L"mwi_enabled", true);
		if (obj.HasKey(L"mwi_mailbox"))
			m_mwi_mailbox = trim_ascii(to_utf8(obj.GetNamedString(L"mwi_mailbox", L"")));
		if (obj.HasKey(L"mwi_notify_enabled"))
			m_mwi_notify_enabled = obj.GetNamedBoolean(L"mwi_notify_enabled", true);
		if (obj.HasKey(L"company_contacts_csv_path"))
			m_company_csv_path = trim_ascii(to_utf8(obj.GetNamedString(L"company_contacts_csv_path", L"")));
		if (obj.HasKey(L"company_contacts_refresh_min")) {
			int rm = static_cast<int>(obj.GetNamedNumber(L"company_contacts_refresh_min", 5));
			m_company_refresh_min = (std::max)(1, (std::min)(1440, rm));
		}
		if (obj.HasKey(L"close_to_tray"))
			m_close_to_tray = obj.GetNamedBoolean(L"close_to_tray", true);
		if (obj.HasKey(L"start_minimized_to_tray"))
			m_start_minimized_to_tray = obj.GetNamedBoolean(L"start_minimized_to_tray", false);
		if (obj.HasKey(L"launch_at_signin"))
			m_launch_at_signin = obj.GetNamedBoolean(L"launch_at_signin", false);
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
		if (obj.HasKey(L"workspace_expanded"))
			m_workspace_expanded = obj.GetNamedBoolean(L"workspace_expanded", false);
		if (obj.HasKey(L"workspace_tab")) {
			int wt = static_cast<int>(obj.GetNamedNumber(L"workspace_tab", 0));
			if (wt >= 0 && wt <= 1)
				m_workspace_tab = wt;
		}
		bool migratedLegacy = false;
		if (obj.HasKey(L"blf_sidecar") &&
		    obj.GetNamedValue(L"blf_sidecar").ValueType() == Windows::Data::Json::JsonValueType::Object) {
			auto sc = obj.GetNamedObject(L"blf_sidecar");
			tsip_winui_cfg::BlfSidecarLayout loaded;
			loaded.schema_version = static_cast<int>(sc.GetNamedNumber(L"schema_version", 2));
			loaded.row_count = static_cast<int>(sc.GetNamedNumber(L"row_count", tsip_winui_cfg::BlfSidecarLayout::kDefaultRows));
			if (sc.HasKey(L"density")) {
				auto dval = sc.GetNamedValue(L"density");
				if (dval.ValueType() == Windows::Data::Json::JsonValueType::String) {
					tsip_winui_cfg::ParseDensityString(to_utf8(dval.GetString()), loaded.density);
				} else if (dval.ValueType() == Windows::Data::Json::JsonValueType::Number) {
					int di = static_cast<int>(dval.GetNumber());
					if (di >= 0 && di <= 2) {
						loaded.density = static_cast<tsip_winui_cfg::BlfDensity>(di);
					}
				}
			}
			loaded.locked = sc.GetNamedBoolean(L"locked", true);
			loaded.next_id_seq = static_cast<uint64_t>((std::max)(1.0, sc.GetNamedNumber(L"next_id_seq", 1.0)));

			if (sc.HasKey(L"keys") &&
			    sc.GetNamedValue(L"keys").ValueType() == Windows::Data::Json::JsonValueType::Array) {
				auto karr = sc.GetNamedArray(L"keys");
				for (uint32_t i = 0; i < karr.Size(); ++i) {
					auto kv = karr.GetAt(i);
					if (kv.ValueType() != Windows::Data::Json::JsonValueType::Object)
						continue;
					auto ko = kv.GetObject();
					tsip_winui_cfg::BlfSidecarKey k;
					k.id = trim_ascii(to_utf8(ko.GetNamedString(L"id", L"")));
					if (ko.HasKey(L"key_type")) {
						tsip_winui_cfg::ParseSidecarKeyType(to_utf8(ko.GetNamedString(L"key_type", L"blf")), k.key_type);
					}
					k.extension = trim_ascii(to_utf8(ko.GetNamedString(L"ext", L"")));
					k.display_name = trim_ascii(to_utf8(ko.GetNamedString(L"name", L"")));
					if (ko.HasKey(L"description")) {
						k.description = trim_ascii(to_utf8(ko.GetNamedString(L"description", L"")));
					}
					k.row = static_cast<int>(ko.GetNamedNumber(L"row", 0));
					if (ko.HasKey(L"col")) {
						k.col = static_cast<int>(ko.GetNamedNumber(L"col", 0));
					} else {
						std::string grp = to_lower_ascii(trim_ascii(to_utf8(ko.GetNamedString(L"group", L"people"))));
						k.col = (grp == "parking") ? 1 : 0;
					}
					k.group = tsip_winui_cfg::ColToGroup(k.col);
					int act = static_cast<int>(ko.GetNamedNumber(L"click_action", 0));
					if (act >= 0 && act <= 3) {
						k.click_action = static_cast<tsip_winui_cfg::BlfClickAction>(act);
					}
					loaded.keys.push_back(std::move(k));
				}
			}
			tsip_winui_cfg::ValidateAndRepairLayout(loaded);
			m_sidecar = std::move(loaded);
		} else if (obj.HasKey(L"blfs") &&
		           obj.GetNamedValue(L"blfs").ValueType() == Windows::Data::Json::JsonValueType::Array) {
			auto arr = obj.GetNamedArray(L"blfs");
			std::vector<tsip_winui_cfg::BlfDraftItem> legacy;
			for (uint32_t i = 0; i < arr.Size(); ++i) {
				auto val = arr.GetAt(i);
				if (val.ValueType() == Windows::Data::Json::JsonValueType::Object) {
					auto bo = val.GetObject();
					std::string ext = trim_ascii(to_utf8(bo.GetNamedString(L"ext", L"")));
					std::string name = trim_ascii(to_utf8(bo.GetNamedString(L"name", L"")));
					if (!ext.empty()) {
						legacy.push_back({ext, name});
					}
				} else if (val.ValueType() == Windows::Data::Json::JsonValueType::String) {
					std::string ext = trim_ascii(to_utf8(val.GetString()));
					if (!ext.empty()) {
						legacy.push_back({ext, ""});
					}
				}
			}
			std::filesystem::path bak = p;
			bak += ".pre_sidecar.bak";
			std::error_code ec;
			if (!std::filesystem::exists(bak, ec)) {
				std::filesystem::copy_file(p, bak, std::filesystem::copy_options::skip_existing, ec);
			}
			m_sidecar = tsip_winui_cfg::MigrateLegacyBlfs(legacy);
			tsip_winui_cfg::ValidateAndRepairLayout(m_sidecar);
			migratedLegacy = true;
		}
		if (migratedLegacy) {
			SaveSettings();
		}

		// Migrate any plaintext password/secret from legacy settings.json into Windows Credential Manager.
		std::string migratedPwd;
		tsip_win32::WindowsCredentialStore::MigrateLegacySettingsSecret(
		    p, m_server, m_port, m_user, migratedPwd, m_startup_sec_warnings);
		if (!migratedPwd.empty()) {
			m_session_password = std::move(migratedPwd);
			m_startup_sec_warnings.push_back("Migrated legacy plaintext SIP password to Windows Credential Manager.");
		} else {
			LoadSavedPasswordForCurrentAccount();
		}
	} catch (...) {
	}
}

void MainWindow::LoadSavedPasswordForCurrentAccount() {
	tsip_win32::WindowsCredentialStore::SecureClear(m_session_password);
	if (m_server.empty() || m_user.empty())
		return;
	const std::string target = tsip_win32::WindowsCredentialStore::BuildTargetName(m_server, m_port, m_user);
	std::string loaded;
	bool notFound = false;
	if (tsip_win32::WindowsCredentialStore::LoadPassword(target, loaded, &notFound)) {
		m_session_password = std::move(loaded);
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
		                           m_transport == TSIP_TRANSPORT_TLS
		                               ? L"tls"
		                               : (m_transport == TSIP_TRANSPORT_TCP ? L"tcp" : L"udp")));
		obj.Insert(L"media_enc", Windows::Data::Json::JsonValue::CreateStringValue(
		                           m_media_enc == TSIP_MEDIA_ENC_SRTP_MANDATORY
		                               ? L"srtp-mand"
		                               : (m_media_enc == TSIP_MEDIA_ENC_SRTP_OPTIONAL ? L"srtp" : L"none")));
		obj.Insert(L"tls_ca_file", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(m_tls_ca_file)));
		obj.Insert(L"proxy", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(m_proxy)));
		obj.Insert(L"user", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(m_user)));
		obj.Insert(L"auth_user", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(m_auth_user)));
		obj.Insert(L"display_name", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(m_display_name)));
		obj.Insert(L"mic_id", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(m_mic_id)));
		obj.Insert(L"mic_name", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(m_mic_name)));
		obj.Insert(L"speaker_id", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(m_speaker_id)));
		obj.Insert(L"speaker_name", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(m_speaker_name)));
		obj.Insert(L"receive_only_mode", Windows::Data::Json::JsonValue::CreateBooleanValue(m_receive_only_mode));
		obj.Insert(L"audio_fallback_to_default", Windows::Data::Json::JsonValue::CreateBooleanValue(m_audio_fallback_to_default));
		obj.Insert(L"verbose_sip_trace", Windows::Data::Json::JsonValue::CreateBooleanValue(m_verbose_sip_trace));
		obj.Insert(L"ringtone_enabled", Windows::Data::Json::JsonValue::CreateBooleanValue(m_ringtone_enabled));
		obj.Insert(L"ringtone_volume", Windows::Data::Json::JsonValue::CreateNumberValue(static_cast<double>(m_ringtone_volume)));
		obj.Insert(L"call_volume", Windows::Data::Json::JsonValue::CreateNumberValue(static_cast<double>(m_call_volume)));
		obj.Insert(L"ringtone_device_id", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(m_ringtone_device_id)));
		obj.Insert(L"ringtone_device_name", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(m_ringtone_device_name)));
		obj.Insert(L"keypad_sounds_enabled", Windows::Data::Json::JsonValue::CreateBooleanValue(m_keypad_sounds_enabled));
		obj.Insert(L"ringback_enabled", Windows::Data::Json::JsonValue::CreateBooleanValue(m_ringback_enabled));
		obj.Insert(L"desktop_notifications_enabled", Windows::Data::Json::JsonValue::CreateBooleanValue(m_desktop_notifications_enabled));
		obj.Insert(L"voicemail_dial", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(m_voicemail_dial.empty() ? "*97" : m_voicemail_dial)));
		obj.Insert(L"mwi_enabled", Windows::Data::Json::JsonValue::CreateBooleanValue(m_mwi_enabled));
		obj.Insert(L"mwi_mailbox", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(m_mwi_mailbox)));
		obj.Insert(L"mwi_notify_enabled", Windows::Data::Json::JsonValue::CreateBooleanValue(m_mwi_notify_enabled));
		obj.Insert(L"company_contacts_csv_path", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(m_company_csv_path)));
		obj.Insert(L"company_contacts_refresh_min", Windows::Data::Json::JsonValue::CreateNumberValue(static_cast<double>(m_company_refresh_min)));
		obj.Insert(L"close_to_tray", Windows::Data::Json::JsonValue::CreateBooleanValue(m_close_to_tray));
		obj.Insert(L"start_minimized_to_tray", Windows::Data::Json::JsonValue::CreateBooleanValue(m_start_minimized_to_tray));
		obj.Insert(L"launch_at_signin", Windows::Data::Json::JsonValue::CreateBooleanValue(m_launch_at_signin));
		obj.Insert(L"theme_mode", Windows::Data::Json::JsonValue::CreateNumberValue(static_cast<double>(m_theme_mode)));
		obj.Insert(L"blf_click_mode", Windows::Data::Json::JsonValue::CreateNumberValue(static_cast<double>(m_blf_click_mode)));
		obj.Insert(L"workspace_expanded", Windows::Data::Json::JsonValue::CreateBooleanValue(m_workspace_expanded));
		obj.Insert(L"workspace_tab", Windows::Data::Json::JsonValue::CreateNumberValue(static_cast<double>(m_workspace_tab)));

		Windows::Data::Json::JsonObject scObj;
		scObj.Insert(L"schema_version", Windows::Data::Json::JsonValue::CreateNumberValue(static_cast<double>(tsip_winui_cfg::kConfigSchemaVersion)));
		scObj.Insert(L"row_count", Windows::Data::Json::JsonValue::CreateNumberValue(static_cast<double>(m_sidecar.row_count)));
		scObj.Insert(L"density", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(tsip_winui_cfg::DensityToString(m_sidecar.density))));
		scObj.Insert(L"locked", Windows::Data::Json::JsonValue::CreateBooleanValue(m_sidecar.locked));
		scObj.Insert(L"next_id_seq", Windows::Data::Json::JsonValue::CreateNumberValue(static_cast<double>(m_sidecar.next_id_seq)));

		Windows::Data::Json::JsonArray kArr;
		for (const auto &k : m_sidecar.keys) {
			Windows::Data::Json::JsonObject ko;
			ko.Insert(L"id", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(k.id)));
			ko.Insert(L"key_type", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(tsip_winui_cfg::SidecarKeyTypeToString(k.key_type))));
			ko.Insert(L"ext", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(k.extension)));
			ko.Insert(L"name", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(k.display_name)));
			if (!k.description.empty()) {
				ko.Insert(L"description", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(k.description)));
			}
			ko.Insert(L"row", Windows::Data::Json::JsonValue::CreateNumberValue(static_cast<double>(k.row)));
			ko.Insert(L"col", Windows::Data::Json::JsonValue::CreateNumberValue(static_cast<double>(k.col)));
			ko.Insert(L"click_action", Windows::Data::Json::JsonValue::CreateNumberValue(static_cast<double>(static_cast<int>(k.click_action))));
			kArr.Append(ko);
		}
		scObj.Insert(L"keys", kArr);
		obj.Insert(L"blf_sidecar", scObj);

		Windows::Data::Json::JsonArray arr;
		for (const auto &entry : tsip_winui_cfg::BuildUniqueSubscriptionEntries(m_sidecar)) {
			Windows::Data::Json::JsonObject bo;
			bo.Insert(L"ext", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(entry.first)));
			bo.Insert(L"name", Windows::Data::Json::JsonValue::CreateStringValue(to_hstr(entry.second)));
			arr.Append(bo);
		}
		obj.Insert(L"blfs", arr);

		std::string json = to_utf8(obj.Stringify());
		std::string writeErr;
		tsip_win32::WindowsCredentialStore::WriteFileAtomic(p, json, &writeErr);
	} catch (...) {
	}
}

void MainWindow::ResolveEffectiveAudioConfig(std::string &src_mod, std::string &src_dev,
                                             std::string &play_mod, std::string &play_dev) const {
	auto plan = tsip_win32::AudioRecoveryHelper::Evaluate(
	    m_audio_inv,
	    m_mic_id,
	    m_mic_name,
	    m_speaker_id,
	    m_speaker_name,
	    m_receive_only_mode,
	    m_audio_fallback_to_default,
	    m_runtime_mic_error,
	    m_runtime_speaker_error);
	src_mod = plan.src_mod;
	src_dev = plan.src_dev;
	play_mod = plan.play_mod;
	play_dev = plan.play_dev;
}

void MainWindow::RefreshAudioInventory(bool applyToActiveCore, bool logChanges) {
	if (!applyToActiveCore) {
		m_audio_inv = tsip_win32::WindowsAudioManager::Enumerate();
	}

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
	auto plan = tsip_win32::AudioRecoveryHelper::Evaluate(
	    m_audio_inv,
	    m_mic_id,
	    m_mic_name,
	    m_speaker_id,
	    m_speaker_name,
	    m_receive_only_mode,
	    m_audio_fallback_to_default,
	    m_runtime_mic_error,
	    m_runtime_speaker_error);

	if (plan.alert_message.empty()) {
		m_last_audio_alert_key.clear();
		AudioAlertBanner().Visibility(Visibility::Collapsed);
	} else {
		if (plan.alert_key != m_last_audio_alert_key) {
			m_last_audio_alert_key = plan.alert_key;
			AppendDiagLog("[AUDIO_ALERT] " + plan.alert_title + ": " + plan.alert_message);
		}
		AudioAlertTitle().Text(to_hstr(plan.alert_title));
		AudioAlertMessage().Text(to_hstr(plan.alert_message));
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

	if (m_audio_debounce_timer) {
		m_audio_debounce_timer.Stop();
		m_audio_debounce_timer.Start();
	}
}

void MainWindow::OnNetworkChanged() {
	if (m_net_debounce_timer) {
		m_net_debounce_timer.Stop();
		m_net_debounce_timer.Start();
	}
	if (!m_company_csv_path.empty()) {
		RefreshCompanyDirectoryAsync(false);
	}
}

void MainWindow::OnSystemResume() {
	AppendDiagLog("[SYS] Windows resume detected; refreshing network/directory state.");
	OnNetworkChanged();
}

void MainWindow::ScheduleReconnectIfNeeded(int sip_code) {
	const uint32_t seed = static_cast<uint32_t>(NowMs() & 0xFFFFu);
	auto decision = m_reconnect_policy.OnRegistrationFailed(sip_code, seed);
	AppendDiagLog("[NET] " + decision.reason);
	if (decision.should_schedule && m_reconnect_timer) {
		m_reconnect_timer.Interval(std::chrono::milliseconds(decision.delay_ms));
		m_reconnect_timer.Start();
	} else if (decision.auth_halted) {
		if (m_reconnect_timer)
			m_reconnect_timer.Stop();
		FooterLogText().Text(to_hstr(decision.reason));
	}
}

void MainWindow::OnRetryAudioClick(IInspectable const &, RoutedEventArgs const &) {
	m_runtime_mic_error.clear();
	m_runtime_speaker_error.clear();
	m_last_audio_alert_key.clear();
	m_audio_inv = tsip_win32::WindowsAudioManager::Enumerate();
	RefreshAudioInventory(true, true);
	FooterLogText().Text(L"Re-checked Windows audio devices and requested audio reinitialization.");
}

void MainWindow::OnReconnectClick(IInspectable const &, RoutedEventArgs const &) {
	m_reconnect_policy.OnManualReconnect();
	if (m_reconnect_timer)
		m_reconnect_timer.Stop();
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

	const bool hasTlsSrtp = (tsip_core_has_tls_srtp() != 0);
	ComboBox transportBox;
	transportBox.Header(box_value(hasTlsSrtp
	                                  ? L"SIP Transport"
	                                  : L"SIP Transport (TLS unavailable: OpenSSL 3.x+ missing)"));
	transportBox.HorizontalAlignment(HorizontalAlignment::Stretch);
	transportBox.Items().Append(box_value(L"UDP"));
	transportBox.Items().Append(box_value(L"TCP"));
	transportBox.Items().Append(box_value(hasTlsSrtp ? L"TLS (SIP over TLS 1.2+)" : L"TLS (Unavailable)"));
	transportBox.SelectedIndex(m_transport == TSIP_TRANSPORT_TLS ? 2 : (m_transport == TSIP_TRANSPORT_TCP ? 1 : 0));
	transportBox.SelectionChanged([transportBox, portBox](IInspectable const &, SelectionChangedEventArgs const &) {
		std::string curPort = trim_ascii(to_utf8(portBox.Text()));
		int idx = transportBox.SelectedIndex();
		if (idx == 2 && (curPort.empty() || curPort == "5060")) {
			portBox.Text(L"5061");
		} else if ((idx == 0 || idx == 1) && curPort == "5061") {
			portBox.Text(L"5060");
		}
	});

	ComboBox mediaEncBox;
	mediaEncBox.Header(box_value(hasTlsSrtp
	                                 ? L"Media Encryption (SRTP)"
	                                 : L"Media Encryption (SRTP unavailable)"));
	mediaEncBox.HorizontalAlignment(HorizontalAlignment::Stretch);
	mediaEncBox.Items().Append(box_value(L"None (Unencrypted RTP)"));
	mediaEncBox.Items().Append(box_value(L"SRTP Optional (SDES)"));
	mediaEncBox.Items().Append(box_value(L"SRTP Required (SDES, reject plaintext)"));
	mediaEncBox.SelectedIndex(m_media_enc == TSIP_MEDIA_ENC_SRTP_MANDATORY
	                              ? 2
	                              : (m_media_enc == TSIP_MEDIA_ENC_SRTP_OPTIONAL ? 1 : 0));

	TextBox tlsCaFileBox;
	tlsCaFileBox.Header(box_value(L"Custom TLS CA File (PEM, optional for private FreePBX CA)"));
	tlsCaFileBox.PlaceholderText(L"C:\\ProgramData\\tSIP\\freepbx-ca.pem (Windows Root CA store also checked)");
	tlsCaFileBox.Text(to_hstr(m_tls_ca_file));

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
	passBox.Header(box_value(L"SIP Password (stored securely in Windows Credential Manager)"));
	if (!m_session_password.empty()) {
		passBox.Password(to_hstr(m_session_password));
	}

	StackPanel credRow;
	credRow.Orientation(Orientation::Horizontal);
	credRow.Spacing(8);

	Button clearPassBtn;
	clearPassBtn.CornerRadius(CornerRadius{6, 6, 6, 6});
	clearPassBtn.Content(box_value(L"Clear Saved Password"));

	TextBlock credStatusText;
	credStatusText.VerticalAlignment(VerticalAlignment::Center);
	credStatusText.FontSize(11);
	credStatusText.Opacity(0.8);
	credStatusText.Text(m_session_password.empty()
	                        ? L"No password saved for this account."
	                        : L"Credential loaded from Windows Credential Manager.");

	credRow.Children().Append(clearPassBtn);
	credRow.Children().Append(credStatusText);

	clearPassBtn.Click([weak, serverBox, portBox, userBox, passBox, credStatusText](
	                       IInspectable const &, RoutedEventArgs const &) {
		auto strong = weak.get();
		if (!strong)
			return;
		std::string srv = trim_ascii(to_utf8(serverBox.Text()));
		int p = std::atoi(to_utf8(portBox.Text()).c_str());
		if (p <= 0 || p > 65535)
			p = 5060;
		std::string usr = trim_ascii(to_utf8(userBox.Text()));
		if (!srv.empty() && !usr.empty()) {
			std::string target = tsip_win32::WindowsCredentialStore::BuildTargetName(srv, p, usr);
			tsip_win32::WindowsCredentialStore::DeletePassword(target);
		}
		tsip_win32::WindowsCredentialStore::SecureClear(strong->m_session_password);
		passBox.Password(L"");
		credStatusText.Text(L"Saved credential removed from Windows Credential Manager.");
		strong->AppendDiagLog("[SEC] Deleted saved SIP credential from Windows Credential Manager.");
	});

	// Audio Devices Section
	TextBlock audioHeader;
	audioHeader.Text(L"Audio Devices");
	audioHeader.FontWeight(winrt::Microsoft::UI::Text::FontWeights::SemiBold());
	audioHeader.Margin(Thickness{0, 6, 0, 0});

	ComboBox micBox;
	micBox.Header(box_value(L"Microphone / Input Device"));
	micBox.HorizontalAlignment(HorizontalAlignment::Stretch);

	ComboBox speakerBox;
	speakerBox.Header(box_value(L"Call Speaker / Output Device"));
	speakerBox.HorizontalAlignment(HorizontalAlignment::Stretch);

	ComboBox ringtoneDevBox;
	ringtoneDevBox.Header(box_value(L"Ringtone & Notification Output Device"));
	ringtoneDevBox.HorizontalAlignment(HorizontalAlignment::Stretch);

	TextBlock audioSummaryText;
	audioSummaryText.FontSize(11);
	audioSummaryText.Opacity(0.75);
	audioSummaryText.TextWrapping(TextWrapping::Wrap);

	auto populateRenderCombo = [](ComboBox const &box,
	                              const tsip_win32::AudioInventory &inv,
	                              const std::string &selId,
	                              const std::string &selName,
	                              const std::string &defaultLabelPrefix) {
		box.Items().Clear();
		std::string defRenName = endpoint_name_by_id(inv.render_active, inv.default_render_id);
		ComboBoxItem defItem;
		defItem.Tag(box_value(L"__default__"));
		defItem.Content(box_value(to_hstr(defRenName.empty()
		                                      ? (defaultLabelPrefix + " (No active speaker)")
		                                      : (defaultLabelPrefix + " (" + defRenName + ")"))));
		box.Items().Append(defItem);

		int selectedIdx = 0;
		bool found = false;
		for (const auto &ep : inv.render_active) {
			ComboBoxItem item;
			item.Tag(box_value(to_hstr(ep.id)));
			std::string lbl = ep.name + (ep.is_default_comm ? " [Default]" : "");
			item.Content(box_value(to_hstr(lbl)));
			box.Items().Append(item);
			if (!selId.empty() && ep.id == selId) {
				selectedIdx = static_cast<int>(box.Items().Size() - 1);
				found = true;
			}
		}
		if (!selId.empty() && !found) {
			ComboBoxItem missingItem;
			missingItem.Tag(box_value(to_hstr(selId)));
			missingItem.Content(box_value(to_hstr("[Unavailable] " + (selName.empty() ? selId : selName))));
			box.Items().Append(missingItem);
			selectedIdx = static_cast<int>(box.Items().Size() - 1);
		}
		box.SelectedIndex(selectedIdx);
	};

	auto populateAudioCombos = [micBox, speakerBox, ringtoneDevBox, audioSummaryText, populateRenderCombo](
	                               const tsip_win32::AudioInventory &inv,
	                               const std::string &selMicId,
	                               const std::string &selMicName,
	                               bool selReceiveOnly,
	                               const std::string &selSpeakerId,
	                               const std::string &selSpeakerName,
	                               const std::string &selRingtoneId,
	                               const std::string &selRingtoneName) {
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

		populateRenderCombo(speakerBox, inv, selSpeakerId, selSpeakerName, "Windows Default");
		populateRenderCombo(ringtoneDevBox, inv, selRingtoneId, selRingtoneName, "Windows Default");
		audioSummaryText.Text(to_hstr(format_audio_summary(inv)));
	};

	RefreshAudioInventory(false, false);
	populateAudioCombos(m_audio_inv, m_mic_id, m_mic_name, m_receive_only_mode,
	                    m_speaker_id, m_speaker_name, m_ringtone_device_id, m_ringtone_device_name);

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
	refreshAudioBtn.Click([weak, micBox, speakerBox, ringtoneDevBox, populateAudioCombos](IInspectable const &, RoutedEventArgs const &) {
		auto strong = weak.get();
		if (!strong)
			return;
		std::string curMicId = strong->m_mic_id;
		std::string curMicName = strong->m_mic_name;
		bool curRxOnly = strong->m_receive_only_mode;
		std::string curSpkId = strong->m_speaker_id;
		std::string curSpkName = strong->m_speaker_name;
		std::string curRingId = strong->m_ringtone_device_id;
		std::string curRingName = strong->m_ringtone_device_name;
		if (auto item = micBox.SelectedItem().try_as<ComboBoxItem>()) {
			std::string tag = to_utf8(unbox_value<hstring>(item.Tag()));
			curRxOnly = (tag == "__receive_only__");
			curMicId = (tag == "__default__" || curRxOnly) ? "" : tag;
		}
		if (auto item = speakerBox.SelectedItem().try_as<ComboBoxItem>()) {
			std::string tag = to_utf8(unbox_value<hstring>(item.Tag()));
			curSpkId = (tag == "__default__") ? "" : tag;
		}
		if (auto item = ringtoneDevBox.SelectedItem().try_as<ComboBoxItem>()) {
			std::string tag = to_utf8(unbox_value<hstring>(item.Tag()));
			curRingId = (tag == "__default__") ? "" : tag;
		}
		strong->RefreshAudioInventory(false, true);
		populateAudioCombos(strong->m_audio_inv, curMicId, curMicName, curRxOnly,
		                    curSpkId, curSpkName, curRingId, curRingName);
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

	// Sounds & Notifications Section
	TextBlock soundHeader;
	soundHeader.Text(L"Sounds & Notifications");
	soundHeader.FontWeight(winrt::Microsoft::UI::Text::FontWeights::SemiBold());
	soundHeader.Margin(Thickness{0, 6, 0, 0});

	CheckBox ringtoneCheck;
	ringtoneCheck.Content(box_value(L"Play incoming call ringtone"));
	ringtoneCheck.IsChecked(m_ringtone_enabled);

	TextBlock ringtoneVolLabel;
	ringtoneVolLabel.Text(to_hstr("Ringtone volume: " + std::to_string(m_ringtone_volume) + "%"));
	ringtoneVolLabel.FontSize(12);

	Slider ringtoneVolSlider;
	ringtoneVolSlider.Minimum(0);
	ringtoneVolSlider.Maximum(100);
	ringtoneVolSlider.StepFrequency(5);
	ringtoneVolSlider.Value(static_cast<double>(m_ringtone_volume));
	ringtoneVolSlider.ValueChanged([weak, ringtoneVolLabel, ringtoneVolSlider](auto &&, auto &&) {
		int vol = tsip_win32::ClampVolumePercent(static_cast<int>(ringtoneVolSlider.Value()));
		ringtoneVolLabel.Text(to_hstr("Ringtone volume: " + std::to_string(vol) + "%"));
		if (auto strong = weak.get()) {
			if (strong->m_sound_logic.IsTestRingtoneActive()) {
				auto s = strong->m_sound_logic.GetSettings();
				s.ringtone_volume = vol;
				strong->m_sound_logic.UpdateSettings(s);
				strong->SyncSoundState();
			}
		}
	});

	Button testRingtoneBtn;
	testRingtoneBtn.CornerRadius(CornerRadius{6, 6, 6, 6});
	testRingtoneBtn.Content(box_value(m_sound_logic.IsTestRingtoneActive() ? L"Stop Test" : L"Test Ringtone"));
	testRingtoneBtn.Click([weak, testRingtoneBtn, ringtoneDevBox, ringtoneVolSlider, speakerBox](IInspectable const &, RoutedEventArgs const &) {
		auto strong = weak.get();
		if (!strong)
			return;
		bool nextActive = !strong->m_sound_logic.IsTestRingtoneActive();
		if (nextActive) {
			std::string previewRingId;
			if (auto item = ringtoneDevBox.SelectedItem().try_as<ComboBoxItem>()) {
				std::string tag = to_utf8(unbox_value<hstring>(item.Tag()));
				if (tag != "__default__")
					previewRingId = tag;
			}
			std::string previewSpkId = strong->m_speaker_id;
			if (auto item = speakerBox.SelectedItem().try_as<ComboBoxItem>()) {
				std::string tag = to_utf8(unbox_value<hstring>(item.Tag()));
				previewSpkId = (tag == "__default__") ? "" : tag;
			}
			strong->m_sound_mgr.SetDevices(previewRingId, previewSpkId);
			auto s = strong->m_sound_logic.GetSettings();
			s.ringtone_volume = tsip_win32::ClampVolumePercent(static_cast<int>(ringtoneVolSlider.Value()));
			strong->m_sound_logic.UpdateSettings(s);
		} else {
			strong->m_sound_mgr.SetDevices(strong->m_ringtone_device_id, strong->m_speaker_id);
		}
		strong->m_sound_logic.SetTestRingtone(nextActive);
		strong->SyncSoundState();
		testRingtoneBtn.Content(box_value(nextActive ? L"Stop Test" : L"Test Ringtone"));
	});

	CheckBox keypadCheck;
	keypadCheck.Content(box_value(L"Play dialpad keypad tones"));
	keypadCheck.IsChecked(m_keypad_sounds_enabled);

	CheckBox ringbackCheck;
	ringbackCheck.Content(box_value(L"Play outgoing ringback when no early media"));
	ringbackCheck.IsChecked(m_ringback_enabled);

	CheckBox desktopNotifCheck;
	desktopNotifCheck.Content(box_value(L"Show Windows desktop notifications for incoming calls"));
	desktopNotifCheck.IsChecked(m_desktop_notifications_enabled);

	TextBlock notifStatusText;
	notifStatusText.FontSize(11);
	notifStatusText.Opacity(0.75);
	notifStatusText.TextWrapping(TextWrapping::Wrap);
	notifStatusText.Text(to_hstr(m_notif_mgr.GetStatusSummary()));

	Button testNotifBtn;
	testNotifBtn.CornerRadius(CornerRadius{6, 6, 6, 6});
	testNotifBtn.Content(box_value(L"Test Notification"));
	testNotifBtn.Click([weak, desktopNotifCheck, notifStatusText](IInspectable const &, RoutedEventArgs const &) {
		auto strong = weak.get();
		if (!strong)
			return;
		bool en = desktopNotifCheck.IsChecked() ? desktopNotifCheck.IsChecked().Value() : false;
		strong->m_notif_mgr.SetEnabled(en);
		std::string status;
		strong->m_notif_mgr.ShowTestNotification(status);
		strong->m_notif_mgr.SetEnabled(strong->m_desktop_notifications_enabled);
		notifStatusText.Text(to_hstr(status));
	});

	StackPanel soundTestRow;
	soundTestRow.Orientation(Orientation::Horizontal);
	soundTestRow.Spacing(8);
	soundTestRow.Children().Append(testRingtoneBtn);
	soundTestRow.Children().Append(testNotifBtn);

	TextBlock callVolLabel;
	callVolLabel.FontSize(12);
	callVolLabel.Text(to_hstr("Call speaker volume: " + std::to_string(m_call_volume) + "%"));

	Slider callVolSlider;
	callVolSlider.Minimum(0);
	callVolSlider.Maximum(100);
	callVolSlider.StepFrequency(5);
	callVolSlider.Value(static_cast<double>(m_call_volume));
	callVolSlider.ValueChanged([weak, callVolLabel, callVolSlider](auto &&, auto &&) {
		int vol = tsip_win32::ClampVolumePercent(static_cast<int>(callVolSlider.Value()));
		callVolLabel.Text(to_hstr("Call speaker volume: " + std::to_string(vol) + "%"));
		if (auto strong = weak.get()) {
			strong->m_call_volume = vol;
			strong->CallVolumeSlider().Value(static_cast<double>(vol));
			strong->CallVolumeText().Text(to_hstr(std::to_string(vol) + "%"));
			strong->m_controller.SetSpeakerVolume(vol);
		}
	});

	TextBlock blfHeader;
	blfHeader.Text(L"Sidecar");
	blfHeader.FontWeight(winrt::Microsoft::UI::Text::FontWeights::SemiBold());
	blfHeader.Margin(Thickness{0, 6, 0, 0});

	TextBlock blfNoteText;
	blfNoteText.FontSize(12);
	blfNoteText.Opacity(0.78);
	blfNoteText.TextWrapping(TextWrapping::Wrap);
	blfNoteText.Text(L"Configure BLF and Speed Dial keys directly on the two-column Sidecar using the Locked / Unlocked toggle.");

	// Voicemail & MWI Section
	TextBlock vmHeader;
	vmHeader.Text(L"Voicemail & Message Waiting (MWI)");
	vmHeader.FontWeight(winrt::Microsoft::UI::Text::FontWeights::SemiBold());
	vmHeader.Margin(Thickness{0, 6, 0, 0});

	TextBox vmDialBox;
	vmDialBox.Header(box_value(L"Voicemail Access Code / Dial String"));
	vmDialBox.PlaceholderText(L"*97");
	vmDialBox.Text(to_hstr(m_voicemail_dial.empty() ? "*97" : m_voicemail_dial));

	CheckBox mwiEnabledCheck;
	mwiEnabledCheck.Content(box_value(L"Subscribe to SIP Message Waiting Indication (message-summary)"));
	mwiEnabledCheck.IsChecked(m_mwi_enabled);

	TextBox mwiMailboxBox;
	mwiMailboxBox.Header(box_value(L"Optional Monitored Mailbox URI / Extension (blank = account AOR)"));
	mwiMailboxBox.PlaceholderText(L"Leave blank for this account's mailbox");
	mwiMailboxBox.Text(to_hstr(m_mwi_mailbox));

	CheckBox mwiNotifyCheck;
	mwiNotifyCheck.Content(box_value(L"Show desktop notification when new voicemails arrive"));
	mwiNotifyCheck.IsChecked(m_mwi_notify_enabled);

	TextBlock mwiStatusSettingsText;
	mwiStatusSettingsText.FontSize(11);
	mwiStatusSettingsText.Opacity(0.78);
	mwiStatusSettingsText.TextWrapping(TextWrapping::Wrap);
	mwiStatusSettingsText.Text(to_hstr("MWI Status: " + m_mwi_status_text));

	// Shared Company Directory Section
	TextBlock coDirHeader;
	coDirHeader.Text(L"Shared Company Directory (Read-Only CSV)");
	coDirHeader.FontWeight(winrt::Microsoft::UI::Text::FontWeights::SemiBold());
	coDirHeader.Margin(Thickness{0, 6, 0, 0});

	TextBox companyCsvBox;
	companyCsvBox.Header(box_value(L"Local or UNC CSV Path (e.g. \\\\server\\share\\CWS\\phonebook.csv)"));
	companyCsvBox.PlaceholderText(L"Leave blank to use Personal Contacts only");
	companyCsvBox.Text(to_hstr(m_company_csv_path));

	Button browseCompanyCsvBtn;
	browseCompanyCsvBtn.CornerRadius(CornerRadius{6, 6, 6, 6});
	browseCompanyCsvBtn.Content(box_value(L"Browse CSV..."));
	browseCompanyCsvBtn.Click([weak, companyCsvBox](IInspectable const &, RoutedEventArgs const &) {
		auto strong = weak.get();
		if (!strong)
			return;
		std::wstring p;
		if (strong->ShowOpenFileDialog(L"CSV Files (*.csv)", L"*.csv", p)) {
			companyCsvBox.Text(hstring(p));
		}
	});

	TextBlock cfgHeader;
	cfgHeader.Text(L"Configuration Import & Export");
	cfgHeader.FontWeight(winrt::Microsoft::UI::Text::FontWeights::SemiBold());
	cfgHeader.Margin(Thickness{0, 6, 0, 0});

	TextBlock cfgNoteText;
	cfgNoteText.FontSize(11);
	cfgNoteText.Opacity(0.75);
	cfgNoteText.TextWrapping(TextWrapping::Wrap);
	cfgNoteText.Text(L"Full Configuration export includes SIP server address and username for workstation deployment. SIP passwords and local audio device IDs are always excluded.");

	Button exportBlfBtn;
	exportBlfBtn.CornerRadius(CornerRadius{6, 6, 6, 6});
	exportBlfBtn.Content(box_value(L"Export Sidecar Layout"));

	Button importBlfBtn;
	importBlfBtn.CornerRadius(CornerRadius{6, 6, 6, 6});
	importBlfBtn.Content(box_value(L"Import Sidecar Layout"));

	StackPanel cfgRow1;
	cfgRow1.Orientation(Orientation::Horizontal);
	cfgRow1.Spacing(8);
	cfgRow1.Children().Append(exportBlfBtn);
	cfgRow1.Children().Append(importBlfBtn);

	Button exportFullBtn;
	exportFullBtn.CornerRadius(CornerRadius{6, 6, 6, 6});
	exportFullBtn.Content(box_value(L"Export Full Configuration"));

	Button importFullBtn;
	importFullBtn.CornerRadius(CornerRadius{6, 6, 6, 6});
	importFullBtn.Content(box_value(L"Import Full Configuration"));

	StackPanel cfgRow2;
	cfgRow2.Orientation(Orientation::Horizontal);
	cfgRow2.Spacing(8);
	cfgRow2.Children().Append(exportFullBtn);
	cfgRow2.Children().Append(importFullBtn);

	TextBlock cfgStatusText;
	cfgStatusText.FontSize(11);
	cfgStatusText.Opacity(0.82);
	cfgStatusText.TextWrapping(TextWrapping::Wrap);

	CheckBox audioFallbackCheck;
	audioFallbackCheck.Content(box_value(L"Fallback to Windows default audio device if preferred device disconnects"));
	audioFallbackCheck.IsChecked(m_audio_fallback_to_default);

	// Diagnostics Section (Relocated from Footer)
	TextBlock diagHeader;
	diagHeader.Text(L"Diagnostics");
	diagHeader.FontWeight(winrt::Microsoft::UI::Text::FontWeights::SemiBold());
	diagHeader.Margin(Thickness{0, 6, 0, 0});

	CheckBox verboseTraceCheck;
	verboseTraceCheck.Content(box_value(L"Enable verbose SIP diagnostics (auto-off after 15 min)"));
	verboseTraceCheck.IsChecked(m_verbose_sip_trace);
	verboseTraceCheck.Click([weak, verboseTraceCheck](IInspectable const &, RoutedEventArgs const &) {
		if (auto strong = weak.get()) {
			bool en = verboseTraceCheck.IsChecked() ? verboseTraceCheck.IsChecked().Value() : false;
			strong->SetVerboseSipTrace(en);
		}
	});

	TextBlock diagSummaryText;
	diagSummaryText.FontFamily(FontFamily(L"Consolas"));
	diagSummaryText.FontSize(11);
	diagSummaryText.Opacity(0.84);
	diagSummaryText.TextWrapping(TextWrapping::Wrap);
	{
		std::ostringstream doss;
		doss << "Registration: " << m_last_reg_summary << "\n"
		     << "MWI: " << m_mwi_status_text << "\n"
		     << "RTP: " << m_last_rtp_summary << "\n"
		     << "Network: " << (m_is_registered ? "Registered / Online" : (m_controller.IsConnectedOrStarting() ? "Connecting / Active" : "Idle / Disconnected"));
		diagSummaryText.Text(to_hstr(doss.str()));
	}

	Button copyDiagBtn;
	copyDiagBtn.CornerRadius(CornerRadius{6, 6, 6, 6});
	copyDiagBtn.Content(box_value(L"Copy Sanitized Diagnostics"));

	Button exportDiagBtn;
	exportDiagBtn.CornerRadius(CornerRadius{6, 6, 6, 6});
	exportDiagBtn.Content(box_value(L"Export Diagnostic Bundle"));

	Button openLogDirBtn;
	openLogDirBtn.CornerRadius(CornerRadius{6, 6, 6, 6});
	openLogDirBtn.Content(box_value(L"Open Log Folder"));

	TextBlock diagActionStatus;
	diagActionStatus.FontSize(11);
	diagActionStatus.Opacity(0.8);

	copyDiagBtn.Click([weak, diagActionStatus](IInspectable const &, RoutedEventArgs const &) {
		if (auto strong = weak.get()) {
			strong->CopyTextToClipboard(strong->BuildSanitizedDiagnosticsText(), "Sanitized diagnostics copied to clipboard.");
			diagActionStatus.Text(L"Sanitized diagnostics copied to clipboard.");
		}
	});
	exportDiagBtn.Click([weak](IInspectable const &, RoutedEventArgs const &) {
		if (auto strong = weak.get()) {
			strong->OpenDiagnosticExportDialog();
		}
	});
	openLogDirBtn.Click([weak](IInspectable const &, RoutedEventArgs const &) {
		if (auto strong = weak.get()) {
			strong->OpenLogFolder();
		}
	});

	StackPanel diagBtnRow;
	diagBtnRow.Orientation(Orientation::Horizontal);
	diagBtnRow.Spacing(8);
	diagBtnRow.Children().Append(copyDiagBtn);
	diagBtnRow.Children().Append(exportDiagBtn);
	diagBtnRow.Children().Append(openLogDirBtn);

	// General & System Tray Section
	TextBlock generalHeader;
	generalHeader.Text(L"General & System Tray");
	generalHeader.FontWeight(winrt::Microsoft::UI::Text::FontWeights::SemiBold());
	generalHeader.Margin(Thickness{0, 6, 0, 0});

	ComboBox closeBehaviorBox;
	closeBehaviorBox.Header(box_value(L"Close Behavior"));
	closeBehaviorBox.HorizontalAlignment(HorizontalAlignment::Stretch);
	closeBehaviorBox.Items().Append(box_value(L"Minimize to system tray"));
	closeBehaviorBox.Items().Append(box_value(L"Exit application"));
	closeBehaviorBox.SelectedIndex(m_close_to_tray ? 0 : 1);

	CheckBox startMinCheck;
	startMinCheck.Content(box_value(L"Start minimized to tray"));
	startMinCheck.IsChecked(m_start_minimized_to_tray);

	CheckBox launchSignInCheck;
	launchSignInCheck.Content(box_value(L"Launch at Windows sign-in"));
	launchSignInCheck.IsChecked(m_launch_at_signin || tsip_win32::WindowsTrayManager::IsLaunchAtSignInEnabled());

	// About Section
	TextBlock aboutHeader;
	aboutHeader.Text(L"About CWS Softphone");
	aboutHeader.FontWeight(winrt::Microsoft::UI::Text::FontWeights::SemiBold());
	aboutHeader.Margin(Thickness{0, 6, 0, 0});

	TextBlock aboutText;
	aboutText.FontSize(11);
	aboutText.Opacity(0.78);
	aboutText.TextWrapping(TextWrapping::Wrap);
	aboutText.Text(L"CWS Softphone v0.5.1 (x64)\nBased on the tSIP project with baresip/re/rem and OpenSSL.\nSee LICENSE.txt and THIRD_PARTY_NOTICES.txt for attribution and third-party licenses.");

	panel.Children().Append(acctHeader);
	panel.Children().Append(serverPortGrid);
	panel.Children().Append(transportBox);
	panel.Children().Append(mediaEncBox);
	panel.Children().Append(tlsCaFileBox);
	panel.Children().Append(proxyBox);
	panel.Children().Append(userGrid);
	panel.Children().Append(displayNameBox);
	panel.Children().Append(passBox);
	panel.Children().Append(credRow);
	panel.Children().Append(vmHeader);
	panel.Children().Append(vmDialBox);
	panel.Children().Append(mwiEnabledCheck);
	panel.Children().Append(mwiMailboxBox);
	panel.Children().Append(mwiNotifyCheck);
	panel.Children().Append(mwiStatusSettingsText);
	panel.Children().Append(audioHeader);
	panel.Children().Append(micBox);
	panel.Children().Append(speakerBox);
	panel.Children().Append(ringtoneDevBox);
	panel.Children().Append(audioFallbackCheck);
	panel.Children().Append(audioSummaryText);
	panel.Children().Append(audioBtnRow);
	panel.Children().Append(soundHeader);
	panel.Children().Append(callVolLabel);
	panel.Children().Append(callVolSlider);
	panel.Children().Append(ringtoneCheck);
	panel.Children().Append(ringtoneVolLabel);
	panel.Children().Append(ringtoneVolSlider);
	panel.Children().Append(keypadCheck);
	panel.Children().Append(ringbackCheck);
	panel.Children().Append(desktopNotifCheck);
	panel.Children().Append(soundTestRow);
	panel.Children().Append(notifStatusText);
	panel.Children().Append(coDirHeader);
	panel.Children().Append(companyCsvBox);
	panel.Children().Append(browseCompanyCsvBtn);
	panel.Children().Append(blfHeader);
	panel.Children().Append(blfNoteText);
	panel.Children().Append(cfgHeader);
	panel.Children().Append(cfgNoteText);
	panel.Children().Append(cfgRow1);
	panel.Children().Append(cfgRow2);
	panel.Children().Append(cfgStatusText);
	panel.Children().Append(diagHeader);
	panel.Children().Append(verboseTraceCheck);
	panel.Children().Append(diagSummaryText);
	panel.Children().Append(diagBtnRow);
	panel.Children().Append(diagActionStatus);
	panel.Children().Append(generalHeader);
	panel.Children().Append(closeBehaviorBox);
	panel.Children().Append(startMinCheck);
	panel.Children().Append(launchSignInCheck);
	panel.Children().Append(aboutHeader);
	panel.Children().Append(aboutText);

	ScrollViewer scroll;
	scroll.MaxHeight(500);
	scroll.Content(panel);

	auto applyDraftSettings = [weak, serverBox, portBox, transportBox, mediaEncBox, tlsCaFileBox,
	                           proxyBox, userBox, authUserBox, displayNameBox, passBox,
	                           vmDialBox, mwiEnabledCheck, mwiMailboxBox, mwiNotifyCheck,
	                           companyCsvBox, readAudioSelection, audioFallbackCheck, ringtoneDevBox,
	                           callVolSlider, ringtoneCheck, ringtoneVolSlider, keypadCheck, ringbackCheck,
	                           desktopNotifCheck, closeBehaviorBox, startMinCheck, launchSignInCheck](
	                              ContentDialogButtonClickEventArgs const &) -> bool {
		auto strong = weak.get();
		if (!strong)
			return false;

		strong->m_server = trim_ascii(to_utf8(serverBox.Text()));
		int trIdx = transportBox.SelectedIndex();
		strong->m_transport = (trIdx == 2) ? TSIP_TRANSPORT_TLS : ((trIdx == 1) ? TSIP_TRANSPORT_TCP : TSIP_TRANSPORT_UDP);
		int p = std::atoi(to_utf8(portBox.Text()).c_str());
		strong->m_port = (p > 0 && p <= 65535) ? p : (strong->m_transport == TSIP_TRANSPORT_TLS ? 5061 : 5060);
		int meIdx = mediaEncBox.SelectedIndex();
		strong->m_media_enc = (meIdx == 2)
		                          ? TSIP_MEDIA_ENC_SRTP_MANDATORY
		                          : ((meIdx == 1) ? TSIP_MEDIA_ENC_SRTP_OPTIONAL : TSIP_MEDIA_ENC_NONE);
		strong->m_tls_ca_file = trim_ascii(to_utf8(tlsCaFileBox.Text()));
		strong->m_proxy = trim_ascii(to_utf8(proxyBox.Text()));
		strong->m_user = trim_ascii(to_utf8(userBox.Text()));
		strong->m_auth_user = trim_ascii(to_utf8(authUserBox.Text()));
		strong->m_display_name = trim_ascii(to_utf8(displayNameBox.Text()));

		std::string newPwd = to_utf8(passBox.Password());
		tsip_win32::WindowsCredentialStore::SecureClear(strong->m_session_password);
		strong->m_session_password = newPwd;
		tsip_win32::WindowsCredentialStore::SecureClear(newPwd);
		if (!strong->m_server.empty() && !strong->m_user.empty() && !strong->m_session_password.empty()) {
			const std::string target = tsip_win32::WindowsCredentialStore::BuildTargetName(
			    strong->m_server, strong->m_port, strong->m_user);
			std::string credErr;
			if (!tsip_win32::WindowsCredentialStore::SavePassword(target, strong->m_session_password, &credErr)) {
				strong->AppendDiagLog("[SEC] Failed saving password to Credential Manager: " + credErr);
			}
		}

		strong->m_audio_fallback_to_default = audioFallbackCheck.IsChecked() ? audioFallbackCheck.IsChecked().Value() : true;
		strong->m_reconnect_policy.OnCredentialsOrConfigChanged();

		strong->m_runtime_mic_error.clear();
		strong->m_runtime_speaker_error.clear();
		readAudioSelection();
		strong->EvaluateAudioHealth();

		strong->m_ringtone_enabled = ringtoneCheck.IsChecked() ? ringtoneCheck.IsChecked().Value() : true;
		strong->m_ringtone_volume = tsip_win32::ClampVolumePercent(static_cast<int>(ringtoneVolSlider.Value()));
		strong->m_call_volume = tsip_win32::ClampVolumePercent(static_cast<int>(callVolSlider.Value()));
		strong->m_controller.SetSpeakerVolume(strong->m_call_volume);
		strong->CallVolumeSlider().Value(static_cast<double>(strong->m_call_volume));
		strong->CallVolumeText().Text(to_hstr(std::to_string(strong->m_call_volume) + "%"));
		strong->m_keypad_sounds_enabled = keypadCheck.IsChecked() ? keypadCheck.IsChecked().Value() : true;
		strong->m_ringback_enabled = ringbackCheck.IsChecked() ? ringbackCheck.IsChecked().Value() : true;
		strong->m_desktop_notifications_enabled = desktopNotifCheck.IsChecked() ? desktopNotifCheck.IsChecked().Value() : true;

		std::string newVm = trim_ascii(to_utf8(vmDialBox.Text()));
		strong->m_voicemail_dial = newVm.empty() ? "*97" : newVm;
		strong->m_mwi_enabled = mwiEnabledCheck.IsChecked() ? mwiEnabledCheck.IsChecked().Value() : true;
		strong->m_mwi_mailbox = trim_ascii(to_utf8(mwiMailboxBox.Text()));
		strong->m_mwi_notify_enabled = mwiNotifyCheck.IsChecked() ? mwiNotifyCheck.IsChecked().Value() : true;
		strong->UpdateVoicemailUi();
		if (strong->m_controller.IsConnectedOrStarting()) {
			strong->m_controller.SetMwiConfig(0, strong->m_mwi_enabled, strong->m_mwi_mailbox);
		}

		const std::string newCoCsv = trim_ascii(to_utf8(companyCsvBox.Text()));
		const bool coCsvChanged = (newCoCsv != strong->m_company_csv_path);
		strong->m_company_csv_path = newCoCsv;

		strong->m_close_to_tray = (closeBehaviorBox.SelectedIndex() == 0);
		strong->m_start_minimized_to_tray = startMinCheck.IsChecked() ? startMinCheck.IsChecked().Value() : false;
		strong->m_launch_at_signin = launchSignInCheck.IsChecked() ? launchSignInCheck.IsChecked().Value() : false;
		std::string regErr;
		if (!tsip_win32::WindowsTrayManager::SetLaunchAtSignIn(strong->m_launch_at_signin, &regErr)) {
			strong->AppendDiagLog("[SYS] Failed updating Windows sign-in startup key: " + regErr);
		}

		if (auto item = ringtoneDevBox.SelectedItem().try_as<ComboBoxItem>()) {
			std::string tag = to_utf8(unbox_value<hstring>(item.Tag()));
			if (tag == "__default__") {
				strong->m_ringtone_device_id.clear();
				strong->m_ringtone_device_name.clear();
			} else {
				strong->m_ringtone_device_id = tag;
				std::string foundName = endpoint_name_by_id(strong->m_audio_inv.render_active, strong->m_ringtone_device_id);
				if (!foundName.empty())
					strong->m_ringtone_device_name = foundName;
			}
		}

		strong->m_sound_logic.SetTestRingtone(false);
		strong->m_sound_logic.UpdateSettings({
		    strong->m_ringtone_enabled,
		    strong->m_ringtone_volume,
		    strong->m_keypad_sounds_enabled,
		    strong->m_ringback_enabled});
		strong->m_sound_mgr.SetDevices(strong->m_ringtone_device_id, strong->m_speaker_id);
		strong->m_notif_mgr.SetEnabled(strong->m_desktop_notifications_enabled);
		strong->SyncSoundState();

		strong->SaveSettings();
		if (coCsvChanged) {
			strong->RefreshCompanyDirectoryAsync(true);
		}
		return true;
	};

	ContentDialog dlg;
	dlg.XamlRoot(RootGrid().XamlRoot());
	dlg.Title(box_value(L"Account, Audio & Sound Settings"));
	dlg.Content(scroll);
	dlg.PrimaryButtonText(L"Save & Connect");
	dlg.SecondaryButtonText(wasConnected ? L"Disconnect" : L"Save Only");
	dlg.CloseButtonText(L"Cancel");
	dlg.DefaultButton(ContentDialogButton::Primary);

	exportBlfBtn.Click([weak, cfgStatusText](IInspectable const &, RoutedEventArgs const &) {
		auto strong = weak.get();
		if (!strong)
			return;
		std::wstring outPath;
		if (!strong->ShowSaveJsonFileDialog(L"cws_sidecar_layout.json", outPath))
			return;
		std::string json = tsip_winui_cfg::ExportBlfLayoutJson(strong->m_sidecar, strong->m_blf_click_mode);
		std::ofstream ofs(std::filesystem::path(outPath), std::ios::binary | std::ios::trunc);
		if (!ofs) {
			cfgStatusText.Text(L"Failed to write BLF layout export file.");
			return;
		}
		ofs.write(json.data(), static_cast<std::streamsize>(json.size()));
		std::string utf8Path = to_utf8(hstring(outPath));
		strong->AppendDiagLog("[CFG] Exported BLF layout to " + utf8Path);
		cfgStatusText.Text(to_hstr("Exported BLF layout to " + utf8Path));
	});

	exportFullBtn.Click([weak, serverBox, portBox, transportBox, mediaEncBox, proxyBox, userBox, authUserBox,
	                     displayNameBox, vmDialBox, mwiEnabledCheck, mwiMailboxBox, mwiNotifyCheck,
	                     callVolSlider, ringtoneCheck, ringtoneVolSlider, keypadCheck,
	                     ringbackCheck, desktopNotifCheck, cfgStatusText](
	                        IInspectable const &, RoutedEventArgs const &) {
		auto strong = weak.get();
		if (!strong)
			return;
		std::wstring outPath;
		if (!strong->ShowSaveJsonFileDialog(L"cws_full_config.json", outPath))
			return;
		tsip_winui_cfg::FullExportConfig cfg;
		cfg.account.server = trim_ascii(to_utf8(serverBox.Text()));
		int trIdx = transportBox.SelectedIndex();
		cfg.account.transport = (trIdx == 2) ? "tls" : ((trIdx == 1) ? "tcp" : "udp");
		int p = std::atoi(to_utf8(portBox.Text()).c_str());
		cfg.account.port = (p > 0 && p <= 65535) ? p : (trIdx == 2 ? 5061 : 5060);
		int meIdx = mediaEncBox.SelectedIndex();
		cfg.account.media_enc = (meIdx == 2) ? "srtp-mand" : ((meIdx == 1) ? "srtp" : "none");
		cfg.account.proxy = trim_ascii(to_utf8(proxyBox.Text()));
		cfg.account.user = trim_ascii(to_utf8(userBox.Text()));
		cfg.account.auth_user = trim_ascii(to_utf8(authUserBox.Text()));
		cfg.account.display_name = trim_ascii(to_utf8(displayNameBox.Text()));
		cfg.account.voicemail_dial = trim_ascii(to_utf8(vmDialBox.Text()));
		if (cfg.account.voicemail_dial.empty()) cfg.account.voicemail_dial = "*97";
		cfg.account.mwi_enabled = mwiEnabledCheck.IsChecked() ? mwiEnabledCheck.IsChecked().Value() : true;
		cfg.account.mwi_mailbox = trim_ascii(to_utf8(mwiMailboxBox.Text()));
		cfg.account.mwi_notify_enabled = mwiNotifyCheck.IsChecked() ? mwiNotifyCheck.IsChecked().Value() : true;
		cfg.ui.theme_mode = strong->m_theme_mode;
		cfg.ui.blf_click_mode = strong->m_blf_click_mode;
		cfg.sounds.ringtone_enabled = ringtoneCheck.IsChecked() ? ringtoneCheck.IsChecked().Value() : true;
		cfg.sounds.ringtone_volume = tsip_win32::ClampVolumePercent(static_cast<int>(ringtoneVolSlider.Value()));
		cfg.sounds.call_volume = tsip_win32::ClampVolumePercent(static_cast<int>(callVolSlider.Value()));
		cfg.sounds.keypad_sounds_enabled = keypadCheck.IsChecked() ? keypadCheck.IsChecked().Value() : true;
		cfg.sounds.ringback_enabled = ringbackCheck.IsChecked() ? ringbackCheck.IsChecked().Value() : true;
		cfg.sounds.desktop_notifications_enabled = desktopNotifCheck.IsChecked() ? desktopNotifCheck.IsChecked().Value() : true;
		cfg.sidecar = strong->m_sidecar;

		std::string json = tsip_winui_cfg::ExportFullConfigJson(cfg);
		std::ofstream ofs(std::filesystem::path(outPath), std::ios::binary | std::ios::trunc);
		if (!ofs) {
			cfgStatusText.Text(L"Failed to write full configuration export file.");
			return;
		}
		ofs.write(json.data(), static_cast<std::streamsize>(json.size()));
		std::string utf8Path = to_utf8(hstring(outPath));
		strong->AppendDiagLog("[CFG] Exported full configuration (passwords/devices excluded) to " + utf8Path);
		cfgStatusText.Text(to_hstr("Exported full configuration to " + utf8Path));
	});

	auto handleImportClick = [weak, dlg, cfgStatusText](bool isFull) {
		auto strong = weak.get();
		if (!strong)
			return;
		std::wstring inPath;
		if (!strong->ShowOpenJsonFileDialog(inPath))
			return;
		std::filesystem::path fp(inPath);
		std::error_code ec;
		auto fsize = std::filesystem::file_size(fp, ec);
		if (ec || fsize > tsip_winui_cfg::kMaxConfigImportBytes) {
			cfgStatusText.Text(L"Import rejected: file unreadable or exceeds 512 KB limit.");
			return;
		}
		std::ifstream ifs(fp, std::ios::binary);
		if (!ifs) {
			cfgStatusText.Text(L"Failed to open selected configuration file.");
			return;
		}
		std::ostringstream oss;
		oss << ifs.rdbuf();
		tsip_winui_cfg::ConfigImportResult res = isFull
		                                             ? tsip_winui_cfg::ParseAndValidateFullConfigImport(oss.str())
		                                             : tsip_winui_cfg::ParseAndValidateBlfLayoutImport(oss.str());
		if (!res.ok) {
			strong->AppendDiagLog("[CFG] Import validation failed: " + res.error);
			cfgStatusText.Text(to_hstr("Import error: " + res.error));
			return;
		}

		std::string utf8Path = to_utf8(hstring(inPath));
		auto dq = strong->DispatcherQueue();
		auto alive = strong->m_ui_alive;
		dlg.Hide();
		if (dq) {
			dq.TryEnqueue([alive, weak, res, isFull, utf8Path]() {
				if (!alive->load(std::memory_order_acquire))
					return;
				if (auto s2 = weak.get()) {
					s2->ShowImportConfirmationDialog(res, isFull, utf8Path);
				}
			});
		}
	};

	importBlfBtn.Click([handleImportClick](IInspectable const &, RoutedEventArgs const &) {
		handleImportClick(false);
	});
	importFullBtn.Click([handleImportClick](IInspectable const &, RoutedEventArgs const &) {
		handleImportClick(true);
	});

	dlg.PrimaryButtonClick([weak, applyDraftSettings](ContentDialog const &, ContentDialogButtonClickEventArgs const &args) {
		auto strong = weak.get();
		if (!strong)
			return;
		if (!applyDraftSettings(args))
			return;
		if (strong->m_server.empty() || strong->m_user.empty()) {
			strong->RebuildSidecarGrid();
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
			strong->RebuildSidecarGrid();
			strong->ResetAllBlfStates(TSIP_BLF_OFFLINE);
			strong->RegStatusText().Text(strong->m_server.empty() || strong->m_user.empty()
			                                 ? L"Not Configured"
			                                 : L"Disconnected");
			strong->AccountSummaryText().Text(strong->m_server.empty() || strong->m_user.empty()
			                                      ? L"No SIP account configured — open Settings to connect"
			                                      : to_hstr(strong->m_user + "@" + strong->m_server + " — Disconnected"));
			strong->ReconnectBtn().IsEnabled(!strong->m_server.empty() && !strong->m_user.empty());
			strong->FooterLogText().Text(L"Saved account, audio, and sound settings.");
		}
	});

	dlg.Closed([weak](ContentDialog const &, ContentDialogClosedEventArgs const &) {
		if (auto strong = weak.get()) {
			strong->m_sound_logic.SetTestRingtone(false);
			strong->m_sound_logic.UpdateSettings({
			    strong->m_ringtone_enabled,
			    strong->m_ringtone_volume,
			    strong->m_keypad_sounds_enabled,
			    strong->m_ringback_enabled});
			strong->m_sound_mgr.SetDevices(strong->m_ringtone_device_id, strong->m_speaker_id);
			strong->SyncSoundState();
		}
	});

	dlg.ShowAsync();
}

bool MainWindow::HasEstablishedActiveCall() const {
	if (m_current_call_uid == 0)
		return false;
	auto it = m_calls.find(m_current_call_uid);
	return (it != m_calls.end() && it->second.state == TSIP_CALL_ESTABLISHED);
}

bool MainWindow::SendInCallDtmf(char digit) {
	if (!HasEstablishedActiveCall())
		return false;
	if (m_sound_logic.ShouldPlayKeypadTone(digit)) {
		m_sound_mgr.PlayKeypadTone(digit);
	}
	if (m_controller.SendDtmf(m_current_call_uid, digit) == 0) {
		// Never display, log, or persist DTMF / PIN digits.
		FooterLogText().Text(L"DTMF tone sent.");
		return true;
	}
	return false;
}

void MainWindow::OnRootPreviewKeyDown(IInspectable const &, KeyRoutedEventArgs const &e) {
	if (!HasEstablishedActiveCall())
		return;

	const bool isRepeat = e.KeyStatus().WasKeyDown;
	bool modalOpen = false;
	bool nonDialTextFocused = false;
	if (auto xamlRoot = RootGrid().XamlRoot()) {
		modalOpen = (Media::VisualTreeHelper::GetOpenPopupsForXamlRoot(xamlRoot).Size() > 0);
		if (auto focused = Input::FocusManager::GetFocusedElement(xamlRoot)) {
			if (auto tb = focused.try_as<TextBox>()) {
				if (tb != DialBox()) {
					nonDialTextFocused = true;
				}
			} else if (focused.try_as<PasswordBox>() ||
			           focused.try_as<RichEditBox>() ||
			           focused.try_as<AutoSuggestBox>()) {
				nonDialTextFocused = true;
			}
		}
	}

	if (!tsip_winui_dial::ShouldCaptureKeyboardDtmf(true, isRepeat, modalOpen, nonDialTextFocused))
		return;

	const bool shiftDown = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
	const bool ctrlDown = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
	const bool altDown = (GetKeyState(VK_MENU) & 0x8000) != 0;
	const char digit = tsip_winui_dial::MapVirtualKeyToDtmf(
	    static_cast<uint32_t>(e.Key()), shiftDown, ctrlDown, altDown);
	if (digit == '\0')
		return;

	if (SendInCallDtmf(digit)) {
		e.Handled(true);
	}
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
	std::string d = to_utf8(digit);
	if (d.empty())
		return;

	if (HasEstablishedActiveCall()) {
		SendInCallDtmf(d[0]);
		return;
	}

	DialBox().Text(DialBox().Text() + digit);
	if (m_sound_logic.ShouldPlayKeypadTone(d[0])) {
		m_sound_mgr.PlayKeypadTone(d[0]);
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
	auto now = std::chrono::steady_clock::now();
	if (target == m_last_dial_target &&
	    std::chrono::duration_cast<std::chrono::milliseconds>(now - m_last_dial_time).count() < 1200) {
		AppendDiagLog("[CALL] Ignored duplicate dial within 1.2s for " + target);
		return;
	}
	m_last_dial_target = target;
	m_last_dial_time = now;
	uint32_t uid = 0;
	int err = m_controller.Dial(0, target, uid);
	if (err == 0) {
		m_current_call_uid = uid;
		if (uid != 0) {
			m_call_dialed_targets[uid] = target;
		}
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

	dlg.Closed([weak](ContentDialog const &, ContentDialogClosedEventArgs const &) {
		if (auto strong = weak.get()) {
			strong->m_sound_logic.SetTestRingtone(false);
			strong->m_sound_logic.UpdateSettings({
			    strong->m_ringtone_enabled,
			    strong->m_ringtone_volume,
			    strong->m_keypad_sounds_enabled,
			    strong->m_ringback_enabled});
			strong->m_sound_mgr.SetDevices(strong->m_ringtone_device_id, strong->m_speaker_id);
			strong->SyncSoundState();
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
	RebuildSidecarGrid();
}

void MainWindow::OnBlfClickModeChanged(IInspectable const &, SelectionChangedEventArgs const &) {
	if (m_initializing)
		return;
	m_blf_click_mode = (BlfInCallModeBox().SelectedIndex() == 1) ? 1 : 0;
	SaveSettings();
}

void MainWindow::OnBlfDensityChanged(IInspectable const &, SelectionChangedEventArgs const &) {
	if (m_initializing)
		return;
	int idx = BlfDensityBox().SelectedIndex();
	if (idx < 0 || idx > 2)
		idx = 1;
	auto density = static_cast<tsip_winui_cfg::BlfDensity>(idx);
	ActiveSidecarLayout().density = density;
	if (!m_sidecar_editing) {
		m_sidecar.density = density;
		SaveSettings();
	}
	RebuildSidecarGrid();
}

void MainWindow::UpdateResponsiveLayout(double windowWidth) {
	if (windowWidth <= 0.0)
		return;
	m_last_window_width = windowWidth;

	if (windowWidth >= 1200.0) {
		// Mode A: Wide Desktop — three independent Grid columns
		MainSplitGrid().ColumnSpacing(14);
		PhoneColDef().MinWidth(300.0);
		PhoneColDef().MaxWidth(350.0);
		PhoneColDef().Width(GridLength{336, GridUnitType::Pixel});
		PhoneScrollViewer().Visibility(Visibility::Visible);

		SidecarColDef().MinWidth(420.0);
		SidecarColDef().MaxWidth(780.0);
		SidecarColDef().Width(GridLength{1, GridUnitType::Star});
		SidecarPanel().Visibility(Visibility::Visible);

		Grid::SetColumn(WorkspacePanel(), 2);
		Grid::SetColumnSpan(WorkspacePanel(), 1);
		if (m_workspace_expanded) {
			WorkspaceColDef().Width(GridLength{340, GridUnitType::Pixel});
			WorkspacePanel().Visibility(Visibility::Visible);
			WorkspaceBackToBlfBtn().Visibility(Visibility::Collapsed);
			WorkspaceCloseBtn().Visibility(Visibility::Visible);
		} else {
			WorkspaceColDef().Width(GridLength{0, GridUnitType::Pixel});
			WorkspacePanel().Visibility(Visibility::Collapsed);
		}
	} else if (windowWidth >= 740.0) {
		// Mode B: Normal / Compact Window — Phone + exclusive center region (BLF OR Workspace)
		MainSplitGrid().ColumnSpacing(14);
		PhoneColDef().MinWidth(300.0);
		PhoneColDef().MaxWidth(350.0);
		PhoneColDef().Width(GridLength{windowWidth < 960.0 ? 308.0 : 336.0, GridUnitType::Pixel});
		PhoneScrollViewer().Visibility(Visibility::Visible);

		SidecarColDef().MinWidth(420.0);
		SidecarColDef().MaxWidth(780.0);
		SidecarColDef().Width(GridLength{1, GridUnitType::Star});
		WorkspaceColDef().Width(GridLength{0, GridUnitType::Pixel});

		if (m_workspace_expanded) {
			SidecarPanel().Visibility(Visibility::Collapsed);
			Grid::SetColumn(WorkspacePanel(), 1);
			Grid::SetColumnSpan(WorkspacePanel(), 1);
			WorkspacePanel().Visibility(Visibility::Visible);
			WorkspaceBackToBlfBtn().Visibility(Visibility::Visible);
			WorkspaceBackToBlfText().Text(L"BLF");
			WorkspaceCloseBtn().Visibility(Visibility::Collapsed);
		} else {
			SidecarPanel().Visibility(Visibility::Visible);
			Grid::SetColumn(WorkspacePanel(), 2);
			Grid::SetColumnSpan(WorkspacePanel(), 1);
			WorkspacePanel().Visibility(Visibility::Collapsed);
		}
	} else {
		// Mode C: Very Narrow Window — single-panel mode (Dialer OR Workspace)
		MainSplitGrid().ColumnSpacing(0);
		WorkspaceColDef().Width(GridLength{0, GridUnitType::Pixel});

		if (m_workspace_expanded) {
			PhoneColDef().MinWidth(0.0);
			PhoneColDef().MaxWidth(9999.0);
			PhoneColDef().Width(GridLength{0, GridUnitType::Pixel});
			PhoneScrollViewer().Visibility(Visibility::Collapsed);

			SidecarColDef().MinWidth(0.0);
			SidecarColDef().MaxWidth(9999.0);
			SidecarColDef().Width(GridLength{1, GridUnitType::Star});
			SidecarPanel().Visibility(Visibility::Collapsed);

			Grid::SetColumn(WorkspacePanel(), 1);
			Grid::SetColumnSpan(WorkspacePanel(), 1);
			WorkspacePanel().Visibility(Visibility::Visible);
			WorkspaceBackToBlfBtn().Visibility(Visibility::Visible);
			WorkspaceBackToBlfText().Text(L"Dialer");
			WorkspaceCloseBtn().Visibility(Visibility::Collapsed);
		} else {
			PhoneColDef().MinWidth(0.0);
			PhoneColDef().MaxWidth(9999.0);
			PhoneColDef().Width(GridLength{1, GridUnitType::Star});
			PhoneScrollViewer().Visibility(Visibility::Visible);

			SidecarColDef().MinWidth(0.0);
			SidecarColDef().MaxWidth(9999.0);
			SidecarColDef().Width(GridLength{0, GridUnitType::Pixel});
			SidecarPanel().Visibility(Visibility::Collapsed);

			Grid::SetColumn(WorkspacePanel(), 2);
			Grid::SetColumnSpan(WorkspacePanel(), 1);
			WorkspacePanel().Visibility(Visibility::Collapsed);
		}
	}
}

void MainWindow::SetWorkspaceExpanded(bool expanded) {
	m_workspace_expanded = expanded;
	double w = m_last_window_width;
	try {
		double actual = RootGrid().ActualWidth();
		if (actual > 0.0) {
			w = actual;
		}
	} catch (...) {
	}
	UpdateResponsiveLayout(w);
	if (!m_initializing) {
		SaveSettings();
	}
}

void MainWindow::OnVoicemailClick(IInspectable const &, RoutedEventArgs const &) {
	const std::string target = trim_ascii(m_voicemail_dial).empty() ? "*97" : trim_ascii(m_voicemail_dial);
	DialFromDirectory(target, "Voicemail");
}

void MainWindow::OnCallVolumeChanged(IInspectable const &, Controls::Primitives::RangeBaseValueChangedEventArgs const &e) {
	if (m_initializing)
		return;
	int vol = tsip_win32::ClampVolumePercent(static_cast<int>(std::lround(e.NewValue())));
	m_call_volume = vol;
	CallVolumeText().Text(to_hstr(std::to_string(vol) + "%"));
	m_controller.SetSpeakerVolume(vol);
	SaveSettings();
}

void MainWindow::UpdateVoicemailUi() {
	const int badgeCount = tsip_win32::MwiNotificationTracker::BadgeCount(m_mwi_supported, m_mwi_new);
	if (badgeCount > 0) {
		VoicemailCountText().Text(to_hstr(std::to_string(badgeCount)));
		VoicemailBadge().Visibility(Visibility::Visible);
	} else {
		VoicemailBadge().Visibility(Visibility::Collapsed);
	}
	std::string tip = "Dial Voicemail (" + (m_voicemail_dial.empty() ? std::string("*97") : m_voicemail_dial) + ")";
	if (m_mwi_supported) {
		tip += " — " + std::to_string(m_mwi_new) + " new, " + std::to_string(m_mwi_old) + " old";
	} else {
		tip += " — MWI status unknown";
	}
	ToolTipService::SetToolTip(VoicemailBtn(), box_value(to_hstr(tip)));
}

void MainWindow::SetVerboseSipTrace(bool enabled) {
	m_verbose_sip_trace = enabled;
	SaveSettings();
	if (m_controller.IsConnectedOrStarting()) {
		m_controller.SetSipTrace(m_verbose_sip_trace);
	}
	if (m_verbose_sip_trace) {
		if (!m_diag_auto_off_timer) {
			m_diag_auto_off_timer = DispatcherTimer();
			m_diag_auto_off_timer.Interval(std::chrono::minutes(15));
			auto weak = get_weak();
			m_diag_auto_off_timer.Tick([weak](auto &&, auto &&) {
				if (auto strong = weak.get()) {
					strong->SetVerboseSipTrace(false);
					strong->AppendDiagLog("[DIAG] Verbose SIP tracing automatically disabled after 15 minutes.");
				}
			});
		}
		m_diag_auto_off_timer.Start();
	} else if (m_diag_auto_off_timer) {
		m_diag_auto_off_timer.Stop();
	}
	AppendDiagLog(std::string("[DIAG] Verbose SIP tracing ") + (m_verbose_sip_trace ? "enabled (15m auto-off)" : "disabled"));
}

std::string MainWindow::BuildSanitizedDiagnosticsText() const {
	std::ostringstream oss;
	oss << "=== CWS Softphone v0.5.1 Diagnostics (Sanitized) ===\n";
	oss << "Registration: " << m_last_reg_summary << "\n";
	oss << "Account: " << (m_user.empty() ? "(none)" : m_user) << "@" << (m_server.empty() ? "(none)" : m_server)
	    << ":" << m_port << " (" << (m_transport == TSIP_TRANSPORT_TLS ? "TLS" : (m_transport == TSIP_TRANSPORT_TCP ? "TCP" : "UDP")) << ")\n";
	oss << "MWI: " << m_mwi_status_text << "\n";
	oss << "Audio Devices:\n";
	oss << "  Input (Mic): " << (m_mic_name.empty() ? "Windows Default" : m_mic_name)
	    << (m_runtime_mic_error.empty() ? "" : (" [ERR: " + m_runtime_mic_error + "]")) << "\n";
	oss << "  Call Output (Speaker): " << (m_speaker_name.empty() ? "Windows Default" : m_speaker_name)
	    << " (Vol " << m_call_volume << "%)"
	    << (m_runtime_speaker_error.empty() ? "" : (" [ERR: " + m_runtime_speaker_error + "]")) << "\n";
	oss << "  Ringtone/Notification Output: " << (m_ringtone_device_name.empty() ? "Windows Default" : m_ringtone_device_name)
	    << " (Vol " << m_ringtone_volume << "%)\n";
	oss << "RTP: " << m_last_rtp_summary << "\n";
	oss << "Network: " << (m_is_registered ? "Registered / Online" : (m_controller.IsConnectedOrStarting() ? "Connecting / Active" : "Idle / Disconnected")) << "\n";
	oss << "\n--- Recent Sanitized Log (" << m_diag_lines.size() << " lines) ---\n";
	for (const auto &line : m_diag_lines) {
		oss << tsip_winui_sec::RedactSensitiveLogText(line) << "\n";
	}
	return tsip_winui_sec::RedactSensitiveLogText(oss.str());
}

void MainWindow::OpenDiagnosticExportDialog() {
	std::wstring outPath;
	if (!ShowSaveFileDialog(L"cws_softphone_diagnostics.txt", L"Text Files (*.txt)", L"*.txt", outPath))
		return;
	std::string text = BuildSanitizedDiagnosticsText();
	std::string err;
	if (tsip_win32::WindowsCredentialStore::WriteFileAtomic(std::filesystem::path(outPath), text, &err)) {
		FooterLogText().Text(L"Sanitized diagnostic bundle exported.");
	} else {
		FooterLogText().Text(to_hstr("Export failed: " + err));
	}
}

void MainWindow::OpenLogFolder() {
	std::filesystem::path dir = get_log_dir_path();
	std::error_code ec;
	std::filesystem::create_directories(dir, ec);
	ShellExecuteW(nullptr, L"open", dir.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void MainWindow::OnContactsSourceFilterChanged(IInspectable const &, Controls::SelectionChangedEventArgs const &) {
	if (m_initializing)
		return;
	int idx = ContactsSourceFilterBox().SelectedIndex();
	if (idx == 1)
		m_contacts_source_filter = tsip_winui_dir::ContactSourceFilter::PersonalOnly;
	else if (idx == 2)
		m_contacts_source_filter = tsip_winui_dir::ContactSourceFilter::CompanyOnly;
	else
		m_contacts_source_filter = tsip_winui_dir::ContactSourceFilter::All;
	RebuildContactsList();
}

void MainWindow::OnRefreshCompanyContactsClick(IInspectable const &, RoutedEventArgs const &) {
	RefreshCompanyDirectoryAsync(true);
}

void MainWindow::RefreshCompanyDirectoryAsync(bool user_initiated) {
	if (m_company_refresh_inflight.exchange(true)) {
		return;
	}
	const std::string csvPath = m_company_csv_path;
	const std::filesystem::path cachePath = get_company_cache_path();
	auto dq = DispatcherQueue();
	auto alive = m_ui_alive;
	auto weak = get_weak();

	std::thread([csvPath, cachePath, user_initiated, dq, alive, weak]() {
		auto store = std::make_shared<tsip_winui_dir::CompanyDirectoryStore>();
		std::string cacheErr;
		if (!cachePath.empty()) {
			store->LoadCache(cachePath, cacheErr);
		}
		bool ok = store->Refresh(csvPath, cachePath);
		if (!alive->load(std::memory_order_acquire) || !dq)
			return;
		dq.TryEnqueue([alive, weak, store, ok, user_initiated]() {
			if (!alive->load(std::memory_order_acquire))
				return;
			auto strong = weak.get();
			if (!strong)
				return;
			strong->m_company_dir = std::move(*store);
			strong->m_company_refresh_inflight.store(false);
			strong->RebuildContactsList();
			strong->RebuildHistoryList();
			const auto &st = strong->m_company_dir.Status();
			if (user_initiated) {
				if (st.source_path.empty()) {
					strong->FooterLogText().Text(L"Company Contacts CSV path is not configured in Settings.");
				} else if (ok) {
					strong->FooterLogText().Text(to_hstr("Loaded " + std::to_string(st.count) + " company contact(s)."));
				} else {
					strong->FooterLogText().Text(to_hstr(st.last_error + (st.count > 0 ? " (using cached contacts)" : "")));
				}
			}
		});
	}).detach();
}

tsip_winui_cfg::BlfSidecarLayout &MainWindow::ActiveSidecarLayout() {
	return m_sidecar_editing ? m_sidecar_draft : m_sidecar;
}

void MainWindow::UpdateSidecarChrome() {
	const auto &layout = ActiveSidecarLayout();

	if (m_sidecar_editing) {
		SidecarLockIcon().Glyph(L"\xE785"); // Unlock glyph
		SidecarLockText().Text(L"Unlocked");
		SidecarEditBar().Visibility(Visibility::Visible);
	} else {
		SidecarLockIcon().Glyph(L"\xE72E"); // Lock glyph
		SidecarLockText().Text(L"Locked");
		SidecarEditBar().Visibility(Visibility::Collapsed);
	}
	BlfCountText().Text(to_hstr(std::to_string(layout.keys.size())));
}

void MainWindow::OnSidecarLockToggleClick(IInspectable const &, RoutedEventArgs const &) {
	if (!m_sidecar_editing) {
		m_sidecar_draft = m_sidecar;
		m_sidecar_draft.locked = false;
		m_sidecar_editing = true;
		m_drag_key_id.clear();
		UpdateSidecarChrome();
		RebuildSidecarGrid();
		FooterLogText().Text(L"Sidecar unlocked for editing. Drag keys to move/swap or click a slot to edit.");
	} else {
		OnSidecarSaveClick(nullptr, nullptr);
	}
}

void MainWindow::OnSidecarAddRowClick(IInspectable const &, RoutedEventArgs const &) {
	if (!m_sidecar_editing)
		return;
	if (tsip_winui_cfg::AddRow(m_sidecar_draft)) {
		RebuildSidecarGrid();
		FooterLogText().Text(to_hstr("Added sidecar row (total " + std::to_string(m_sidecar_draft.row_count) + " rows)."));
	} else {
		FooterLogText().Text(L"Maximum sidecar row limit reached.");
	}
}

void MainWindow::OnSidecarRemoveRowClick(IInspectable const &, RoutedEventArgs const &) {
	if (!m_sidecar_editing)
		return;
	std::string err;
	if (tsip_winui_cfg::RemoveLastRow(m_sidecar_draft, err)) {
		RebuildSidecarGrid();
		FooterLogText().Text(to_hstr("Removed last sidecar row (total " + std::to_string(m_sidecar_draft.row_count) + " rows)."));
	} else {
		FooterLogText().Text(to_hstr(err));
	}
}

void MainWindow::OnSidecarSaveClick(IInspectable const &, RoutedEventArgs const &) {
	if (!m_sidecar_editing)
		return;
	tsip_winui_cfg::ValidateAndRepairLayout(m_sidecar_draft);
	const bool subsChanged = tsip_winui_cfg::SubscriptionSetChanged(m_sidecar, m_sidecar_draft);

	m_sidecar = m_sidecar_draft;
	m_sidecar.locked = true;
	m_sidecar_editing = false;
	m_drag_key_id.clear();
	SaveSettings();
	UpdateSidecarChrome();
	RebuildSidecarGrid();

	if (subsChanged && m_controller.IsConnectedOrStarting()) {
		AppendDiagLog("[BLF] Sidecar subscription set changed; reconnecting to refresh SIP SUBSCRIBE list.");
		ConnectWithCurrentConfig(m_session_password);
	} else {
		AppendDiagLog("[BLF] Sidecar layout saved (subscriptions unchanged).");
		FooterLogText().Text(L"Saved Sidecar layout and locked keys.");
	}
}

void MainWindow::OnSidecarCancelClick(IInspectable const &, RoutedEventArgs const &) {
	if (!m_sidecar_editing)
		return;
	m_sidecar_editing = false;
	m_sidecar.locked = true;
	m_drag_key_id.clear();
	UpdateSidecarChrome();
	RebuildSidecarGrid();
	FooterLogText().Text(L"Cancelled sidecar edits; restored saved layout.");
}

void MainWindow::ExecuteBlfKeyAction(const tsip_winui_cfg::BlfSidecarKey &key) {
	if (key.extension.empty())
		return;
	if (!m_controller.IsConnectedOrStarting()) {
		FooterLogText().Text(L"Not connected. Open Settings to configure a SIP account.");
		return;
	}
	auto it = m_calls.find(m_current_call_uid);
	const bool inEstablished = (it != m_calls.end() && it->second.state == TSIP_CALL_ESTABLISHED);
	if (!inEstablished || key.key_type == tsip_winui_cfg::SidecarKeyType::SpeedDial ||
	    key.click_action == tsip_winui_cfg::BlfClickAction::DialOnly) {
		uint32_t uid = 0;
		if (m_controller.Dial(0, key.extension, uid) == 0 && uid != 0) {
			m_current_call_uid = uid;
			m_call_dialed_targets[uid] = key.extension;
		}
		FooterLogText().Text(to_hstr("Calling " + key.display_name + " (" + key.extension + ")..."));
		return;
	}

	bool useAttended = false;
	if (key.click_action == tsip_winui_cfg::BlfClickAction::AttendedTransfer) {
		useAttended = true;
	} else if (key.click_action == tsip_winui_cfg::BlfClickAction::BlindTransfer) {
		useAttended = false;
	} else {
		useAttended = (BlfInCallModeBox().SelectedIndex() == 1);
	}

	if (!useAttended) {
		m_controller.TransferBlind(m_current_call_uid, key.extension);
		FooterLogText().Text(to_hstr("Sending blind transfer REFER to " + key.extension + "..."));
	} else {
		it->second.held = true;
		m_controller.SetHold(m_current_call_uid, true);
		uint32_t consult_uid = 0;
		if (m_controller.Dial(0, key.extension, consult_uid) == 0 && consult_uid != 0) {
			m_current_call_uid = consult_uid;
		}
		FooterLogText().Text(to_hstr("Consulting " + key.extension + " for attended transfer..."));
		UpdateCallControls();
	}
}

void MainWindow::OpenEditKeyDialog(int row, int col) {
	if (!m_sidecar_editing)
		return;
	auto weak = get_weak();
	const tsip_winui_cfg::BlfSidecarKey *existing = tsip_winui_cfg::FindKeyAt(m_sidecar_draft, row, col);
	const bool hasExisting = (existing != nullptr);

	StackPanel p;
	p.Spacing(10);

	ComboBox typeBox;
	typeBox.Header(box_value(L"Key Type"));
	typeBox.HorizontalAlignment(HorizontalAlignment::Stretch);
	typeBox.Items().Append(box_value(L"BLF (Monitored Presence)"));
	typeBox.Items().Append(box_value(L"Speed Dial (No Subscription)"));
	const int initTypeIdx = (hasExisting && existing->key_type == tsip_winui_cfg::SidecarKeyType::SpeedDial) ? 1 : 0;
	typeBox.SelectedIndex(initTypeIdx);

	TextBox nameBox;
	nameBox.Header(box_value(L"Display Name"));
	nameBox.PlaceholderText(L"e.g. Chris, Park 1, or Main Office");
	nameBox.Text(hasExisting ? to_hstr(existing->display_name) : L"");

	TextBox extBox;
	extBox.Header(box_value(L"Extension, Number, or SIP URI"));
	extBox.PlaceholderText(L"e.g. 105, 701, *97, or 6305550100");
	extBox.Text(hasExisting ? to_hstr(existing->extension) : L"");

	TextBox descBox;
	descBox.Header(box_value(L"Optional Description"));
	descBox.PlaceholderText(L"e.g. Reception / Front Desk");
	descBox.Text(hasExisting ? to_hstr(existing->description) : L"");

	ComboBox actionBox;
	actionBox.Header(box_value(L"In-Call Click Behavior (BLF)"));
	actionBox.HorizontalAlignment(HorizontalAlignment::Stretch);
	actionBox.Items().Append(box_value(L"Use Toolbar In-Call Mode"));
	actionBox.Items().Append(box_value(L"Always Dial New Call"));
	actionBox.Items().Append(box_value(L"Always Blind Transfer"));
	actionBox.Items().Append(box_value(L"Always Attended Consult"));
	int initActionIdx = hasExisting ? static_cast<int>(existing->click_action) : 0;
	actionBox.SelectedIndex((initActionIdx >= 0 && initActionIdx <= 3) ? initActionIdx : 0);
	actionBox.IsEnabled(initTypeIdx == 0);
	typeBox.SelectionChanged([typeBox, actionBox](IInspectable const &, Controls::SelectionChangedEventArgs const &) {
		actionBox.IsEnabled(typeBox.SelectedIndex() == 0);
	});

	TextBlock errText;
	errText.Foreground(SolidColorBrush(make_color(218, 54, 51)));
	errText.TextWrapping(TextWrapping::Wrap);
	errText.FontSize(12);
	errText.Visibility(Visibility::Collapsed);

	p.Children().Append(typeBox);
	p.Children().Append(nameBox);
	p.Children().Append(extBox);
	p.Children().Append(descBox);
	p.Children().Append(actionBox);
	p.Children().Append(errText);

	ContentDialog dlg;
	dlg.XamlRoot(RootGrid().XamlRoot());
	dlg.Title(box_value(hasExisting ? L"Edit Sidecar Key" : L"Add Sidecar Key"));
	dlg.Content(p);
	dlg.PrimaryButtonText(L"Save Key");
	if (hasExisting) {
		dlg.SecondaryButtonText(L"Remove Key");
	}
	dlg.CloseButtonText(L"Cancel");
	dlg.DefaultButton(ContentDialogButton::Primary);

	dlg.PrimaryButtonClick([weak, row, col, typeBox, nameBox, extBox, descBox, actionBox, errText](
	                           ContentDialog const &, ContentDialogButtonClickEventArgs const &args) {
		auto strong = weak.get();
		if (!strong || !strong->m_sidecar_editing)
			return;

		const auto ktype = (typeBox.SelectedIndex() == 1)
		                       ? tsip_winui_cfg::SidecarKeyType::SpeedDial
		                       : tsip_winui_cfg::SidecarKeyType::Blf;
		auto act = static_cast<tsip_winui_cfg::BlfClickAction>(
		    (actionBox.SelectedIndex() >= 0 && actionBox.SelectedIndex() <= 3) ? actionBox.SelectedIndex() : 0);

		std::string err;
		if (!tsip_winui_cfg::SetKeyAt(strong->m_sidecar_draft, row, col,
		                              to_utf8(extBox.Text()), to_utf8(nameBox.Text()), act, err,
		                              ktype, to_utf8(descBox.Text()))) {
			errText.Text(to_hstr(err));
			errText.Visibility(Visibility::Visible);
			args.Cancel(true);
			return;
		}

		strong->UpdateSidecarChrome();
		strong->RebuildSidecarGrid();
	});

	if (hasExisting) {
		dlg.SecondaryButtonClick([weak, row, col](ContentDialog const &, ContentDialogButtonClickEventArgs const &) {
			auto strong = weak.get();
			if (!strong || !strong->m_sidecar_editing)
				return;
			tsip_winui_cfg::RemoveKeyAt(strong->m_sidecar_draft, row, col);
			strong->UpdateSidecarChrome();
			strong->RebuildSidecarGrid();
		});
	}

	dlg.ShowAsync();
}

void MainWindow::ResetPointerDragVisuals() {
	m_drag_key_id.clear();
	m_drag_src_row = -1;
	m_drag_src_col = -1;
	m_drag_pointer_down = false;
	m_drag_active = false;
	m_drag_hover_row = -1;
	m_drag_hover_col = -1;

	auto normalBorderBrush = SolidColorBrush(make_color(128, 128, 128, 100));
	for (const auto &slot : m_sidecar_edit_slots) {
		if (slot.border) {
			slot.border.Opacity(1.0);
			slot.border.BorderBrush(normalBorderBrush);
			slot.border.BorderThickness(Thickness{1.5, 1.5, 1.5, 1.5});
		}
	}
	if (auto ghost = SidecarDragGhost()) {
		ghost.Visibility(Visibility::Collapsed);
	}
	if (auto sv = SidecarScrollViewer()) {
		sv.VerticalScrollMode(ScrollMode::Auto);
	}
}

bool MainWindow::HitTestSidecarSlot(Windows::Foundation::Point ptInGrid, int &out_row, int &out_col) {
	auto grid = SidecarGrid();
	for (const auto &slot : m_sidecar_edit_slots) {
		if (!slot.border)
			continue;
		const double w = slot.border.ActualWidth();
		const double h = slot.border.ActualHeight();
		if (w <= 0.0 || h <= 0.0)
			continue;
		try {
			auto xf = slot.border.TransformToVisual(grid);
			auto tl = xf.TransformPoint(Windows::Foundation::Point{0.0f, 0.0f});
			if (ptInGrid.X >= tl.X && ptInGrid.X <= tl.X + w &&
			    ptInGrid.Y >= tl.Y && ptInGrid.Y <= tl.Y + h) {
				out_row = slot.row;
				out_col = slot.col;
				return true;
			}
		} catch (...) {
		}
	}
	return false;
}

void MainWindow::UpdateDragHoverHighlight(int hover_row, int hover_col) {
	auto normalBorderBrush = SolidColorBrush(make_color(128, 128, 128, 100));
	auto highlightBorderBrush = SolidColorBrush(make_color(0, 120, 212, 255));
	for (const auto &slot : m_sidecar_edit_slots) {
		if (!slot.border)
			continue;
		const bool isTarget = (hover_row >= 0 && hover_col >= 0 &&
		                       slot.row == hover_row && slot.col == hover_col &&
		                       !(slot.row == m_drag_src_row && slot.col == m_drag_src_col));
		if (isTarget) {
			slot.border.BorderBrush(highlightBorderBrush);
			slot.border.BorderThickness(Thickness{2.5, 2.5, 2.5, 2.5});
		} else {
			slot.border.BorderBrush(normalBorderBrush);
			slot.border.BorderThickness(Thickness{1.5, 1.5, 1.5, 1.5});
		}
	}
}

void MainWindow::ScheduleSidecarRebuild() {
	auto dq = DispatcherQueue();
	if (!dq)
		return;
	auto aliveFlag = m_ui_alive;
	auto weak = get_weak();
	dq.TryEnqueue([aliveFlag, weak]() {
		if (!aliveFlag->load(std::memory_order_acquire))
			return;
		if (auto strong = weak.get()) {
			strong->UpdateSidecarChrome();
			strong->RebuildSidecarGrid();
		}
	});
}

void MainWindow::RebuildSidecarGrid() {
	ResetPointerDragVisuals();
	auto grid = SidecarGrid();
	grid.Children().Clear();
	grid.RowDefinitions().Clear();
	m_sidecar_tiles.clear();
	m_sidecar_edit_slots.clear();

	const auto &layout = ActiveSidecarLayout();
	const double rowHeight = static_cast<double>(tsip_winui_cfg::SidecarRowHeightPx(layout.density));
	const double rowSpacing = (layout.density == tsip_winui_cfg::BlfDensity::Compact)
	                              ? 5.0
	                              : ((layout.density == tsip_winui_cfg::BlfDensity::Large) ? 8.0 : 7.0);
	const Thickness cardPad = (layout.density == tsip_winui_cfg::BlfDensity::Compact)
	                              ? Thickness{6, 2, 8, 2}
	                              : ((layout.density == tsip_winui_cfg::BlfDensity::Large)
	                                     ? Thickness{10, 7, 12, 7}
	                                     : Thickness{8, 4, 10, 4});
	const double titleSize = (layout.density == tsip_winui_cfg::BlfDensity::Compact)
	                             ? 12.0
	                             : ((layout.density == tsip_winui_cfg::BlfDensity::Large) ? 14.0 : 13.0);
	const double extSize = (layout.density == tsip_winui_cfg::BlfDensity::Compact)
	                           ? 11.0
	                           : ((layout.density == tsip_winui_cfg::BlfDensity::Large) ? 12.0 : 11.5);
	const double subSize = (layout.density == tsip_winui_cfg::BlfDensity::Compact)
	                           ? 10.0
	                           : ((layout.density == tsip_winui_cfg::BlfDensity::Large) ? 11.5 : 11.0);

	grid.RowSpacing(rowSpacing);
	const std::string filter = to_lower_ascii(trim_ascii(to_utf8(BlfFilterBox().Text())));
	size_t visibleCount = 0;

	for (int r = 0; r < layout.row_count; ++r) {
		RowDefinition rd;
		rd.Height(GridLength{rowHeight, GridUnitType::Pixel});
		grid.RowDefinitions().Append(rd);
	}

	auto weak = get_weak();

	for (int r = 0; r < layout.row_count; ++r) {
		for (int c = 0; c < 2; ++c) {
			const tsip_winui_cfg::BlfSidecarKey *k = tsip_winui_cfg::FindKeyAt(layout, r, c);
			if (k && !filter.empty()) {
				std::string hay = to_lower_ascii(k->display_name + " " + k->extension);
				if (hay.find(filter) == std::string::npos)
					k = nullptr;
			}

			const hstring slotAutoId = to_hstr("BlfSlot_r" + std::to_string(r) + "_c" + std::to_string(c));

			if (!k) {
				if (m_sidecar_editing) {
					auto normalBorderBrush = SolidColorBrush(make_color(128, 128, 128, 100));
					auto cardBgBrush = Application::Current().Resources().Lookup(box_value(L"SubtleFillColorSecondaryBrush")).as<Brush>();

					Border emptySlot;
					emptySlot.HorizontalAlignment(HorizontalAlignment::Stretch);
					emptySlot.VerticalAlignment(VerticalAlignment::Stretch);
					emptySlot.CornerRadius(CornerRadius{6, 6, 6, 6});
					emptySlot.BorderThickness(Thickness{1.5, 1.5, 1.5, 1.5});
					emptySlot.BorderBrush(normalBorderBrush);
					emptySlot.Background(cardBgBrush);
					Automation::AutomationProperties::SetAutomationId(emptySlot, slotAutoId);
					Automation::AutomationProperties::SetName(emptySlot, L"Empty");

					TextBlock lbl;
					lbl.Text(L"+ Empty Slot");
					lbl.FontSize(12);
					lbl.Opacity(0.75);
					lbl.HorizontalAlignment(HorizontalAlignment::Center);
					lbl.VerticalAlignment(VerticalAlignment::Center);
					emptySlot.Child(lbl);

					emptySlot.Tapped([weak, r, c](IInspectable const &, TappedRoutedEventArgs const &) {
						auto strong = weak.get();
						if (!strong || !strong->m_sidecar_editing || strong->m_drag_active)
							return;
						auto sinceDrag = std::chrono::duration_cast<std::chrono::milliseconds>(
						    std::chrono::steady_clock::now() - strong->m_last_drag_end);
						if (sinceDrag.count() < 250)
							return;
						strong->OpenEditKeyDialog(r, c);
					});

					Grid::SetRow(emptySlot, r);
					Grid::SetColumn(emptySlot, c);
					grid.Children().Append(emptySlot);
					m_sidecar_edit_slots.push_back({r, c, "", emptySlot});
				} else {
					Border emptySlot;
					emptySlot.Background(SolidColorBrush(make_color(0, 0, 0, 0)));
					emptySlot.BorderThickness(Thickness{0, 0, 0, 0});
					emptySlot.IsHitTestVisible(false);
					Automation::AutomationProperties::SetAutomationId(emptySlot, slotAutoId);
					Automation::AutomationProperties::SetName(emptySlot, L"Empty");

					Grid::SetRow(emptySlot, r);
					Grid::SetColumn(emptySlot, c);
					grid.Children().Append(emptySlot);
				}
				continue;
			}

			++visibleCount;
			Grid rootCardGrid;
			rootCardGrid.ColumnSpacing(8);
			ColumnDefinition cAccent;
			cAccent.Width(GridLength{4, GridUnitType::Pixel});
			ColumnDefinition cDot;
			cDot.Width(GridLength{12, GridUnitType::Pixel});
			ColumnDefinition cText;
			cText.Width(GridLength{1, GridUnitType::Star});
			rootCardGrid.ColumnDefinitions().Append(cAccent);
			rootCardGrid.ColumnDefinitions().Append(cDot);
			rootCardGrid.ColumnDefinitions().Append(cText);
			if (m_sidecar_editing) {
				ColumnDefinition cGrip;
				cGrip.Width(GridLength{16, GridUnitType::Pixel});
				rootCardGrid.ColumnDefinitions().Append(cGrip);
			}

			Border accentBar;
			accentBar.Width(4);
			accentBar.CornerRadius(CornerRadius{2, 2, 2, 2});
			accentBar.VerticalAlignment(VerticalAlignment::Stretch);
			accentBar.Margin(Thickness{0, 2, 0, 2});

			const bool isSpeedDial = (k->key_type == tsip_winui_cfg::SidecarKeyType::SpeedDial);
			Shapes::Ellipse dot{nullptr};
			FrameworkElement indicatorEl{nullptr};
			if (isSpeedDial) {
				FontIcon sdIcon;
				sdIcon.Glyph(L"\xE717");
				sdIcon.FontSize(11);
				sdIcon.Foreground(SolidColorBrush(make_color(46, 168, 230)));
				sdIcon.VerticalAlignment(VerticalAlignment::Center);
				accentBar.Background(SolidColorBrush(make_color(46, 168, 230)));
				indicatorEl = sdIcon;
			} else {
				dot = Shapes::Ellipse();
				dot.Width(10);
				dot.Height(10);
				dot.VerticalAlignment(VerticalAlignment::Center);
				indicatorEl = dot;
			}

			StackPanel textPanel;
			textPanel.VerticalAlignment(VerticalAlignment::Center);
			textPanel.Spacing(1);

			Grid topLine;
			topLine.ColumnSpacing(6);
			ColumnDefinition tl0;
			tl0.Width(GridLength{1, GridUnitType::Star});
			ColumnDefinition tl1;
			tl1.Width(GridLength{0, GridUnitType::Auto});
			topLine.ColumnDefinitions().Append(tl0);
			topLine.ColumnDefinitions().Append(tl1);

			TextBlock title;
			title.Text(to_hstr(k->display_name));
			title.FontSize(titleSize);
			title.FontWeight(winrt::Microsoft::UI::Text::FontWeights::SemiBold());
			title.MaxLines(1);
			title.TextTrimming(TextTrimming::CharacterEllipsis);

			TextBlock extLine;
			extLine.Text(to_hstr(k->extension));
			extLine.FontSize(extSize);
			extLine.FontFamily(FontFamily(L"Consolas"));
			extLine.FontWeight(winrt::Microsoft::UI::Text::FontWeights::SemiBold());
			extLine.Opacity(0.92);
			extLine.VerticalAlignment(VerticalAlignment::Center);

			Grid::SetColumn(title, 0);
			Grid::SetColumn(extLine, 1);
			topLine.Children().Append(title);
			topLine.Children().Append(extLine);

			TextBlock sub;
			sub.FontSize(subSize);
			sub.Opacity(0.86);
			sub.MaxLines(1);
			sub.TextTrimming(TextTrimming::CharacterEllipsis);

			textPanel.Children().Append(topLine);
			textPanel.Children().Append(sub);

			Grid::SetColumn(accentBar, 0);
			Grid::SetColumn(indicatorEl, 1);
			Grid::SetColumn(textPanel, 2);
			rootCardGrid.Children().Append(accentBar);
			rootCardGrid.Children().Append(indicatorEl);
			rootCardGrid.Children().Append(textPanel);
			if (isSpeedDial) {
				sub.Text(k->description.empty() ? L"Speed Dial" : to_hstr(k->description));
			}

			if (m_sidecar_editing) {
				FontIcon grip;
				grip.Glyph(L"\xE700");
				grip.FontSize(11);
				grip.Opacity(0.55);
				grip.VerticalAlignment(VerticalAlignment::Center);
				Grid::SetColumn(grip, 3);
				rootCardGrid.Children().Append(grip);
			}

			const hstring keyAutoName = to_hstr(k->display_name + " (" + k->extension + ")");

			if (m_sidecar_editing) {
				auto normalBorderBrush = SolidColorBrush(make_color(128, 128, 128, 100));
				auto cardBgBrush = Application::Current().Resources().Lookup(box_value(L"CardBackgroundFillColorDefaultBrush")).as<Brush>();

				Border card;
				card.Padding(cardPad);
				card.CornerRadius(CornerRadius{6, 6, 6, 6});
				card.BorderThickness(Thickness{1.5, 1.5, 1.5, 1.5});
				card.BorderBrush(normalBorderBrush);
				card.Background(cardBgBrush);
				card.HorizontalAlignment(HorizontalAlignment::Stretch);
				card.VerticalAlignment(VerticalAlignment::Stretch);
				card.ManipulationMode(ManipulationModes::None);
				card.Child(rootCardGrid);
				Automation::AutomationProperties::SetAutomationId(card, slotAutoId);
				Automation::AutomationProperties::SetName(card, keyAutoName);

				const std::string keyId = k->id;

				card.PointerPressed([weak, keyId, r, c, card](IInspectable const &, PointerRoutedEventArgs const &e) {
					auto strong = weak.get();
					if (!strong || !strong->m_sidecar_editing)
						return;
					auto ptProps = e.GetCurrentPoint(card).Properties();
					if (!ptProps.IsLeftButtonPressed())
						return;
					strong->m_drag_key_id = keyId;
					strong->m_drag_src_row = r;
					strong->m_drag_src_col = c;
					strong->m_drag_pointer_down = true;
					strong->m_drag_active = false;
					strong->m_drag_hover_row = -1;
					strong->m_drag_hover_col = -1;
					strong->m_drag_start_pt = e.GetCurrentPoint(strong->SidecarGrid()).Position();
					if (auto sv = strong->SidecarScrollViewer()) {
						sv.VerticalScrollMode(ScrollMode::Disabled);
					}
					e.Handled(true);
				});

				Grid::SetRow(card, r);
				Grid::SetColumn(card, c);
				grid.Children().Append(card);
				m_sidecar_edit_slots.push_back({r, c, keyId, card});
			} else {
				Button btn;
				btn.Padding(cardPad);
				btn.CornerRadius(CornerRadius{6, 6, 6, 6});
				btn.HorizontalAlignment(HorizontalAlignment::Stretch);
				btn.VerticalAlignment(VerticalAlignment::Stretch);
				btn.HorizontalContentAlignment(HorizontalAlignment::Stretch);
				btn.Content(rootCardGrid);
				btn.CanDrag(false);
				btn.AllowDrop(false);
				Automation::AutomationProperties::SetAutomationId(btn, slotAutoId);
				Automation::AutomationProperties::SetName(btn, keyAutoName);
				ToolTipService::SetToolTip(btn, box_value(to_hstr(k->display_name + " — Ext " + k->extension + "\nClick to dial, or transfer during an active call")));
				tsip_winui_cfg::BlfSidecarKey keyCopy = *k;
				btn.Click([weak, keyCopy](IInspectable const &, RoutedEventArgs const &) {
					if (auto strong = weak.get()) {
						strong->ExecuteBlfKeyAction(keyCopy);
					}
				});

				Grid::SetRow(btn, r);
				Grid::SetColumn(btn, c);
				grid.Children().Append(btn);
			}

			if (!isSpeedDial) {
				SidecarTileRefs refs;
				refs.key_id = k->id;
				refs.norm_ext = to_lower_ascii(trim_ascii(k->extension));
				refs.accent_bar = accentBar;
				refs.dot = dot;
				refs.sub_text = sub;
				m_sidecar_tiles.push_back(refs);
				UpdateSidecarTileVisual(m_sidecar_tiles.back());
			}
		}
	}

	BlfCountText().Text(to_hstr(std::to_string(layout.keys.size())));
	BlfEmptyText().Visibility((!filter.empty() && visibleCount == 0) ? Visibility::Visible : Visibility::Collapsed);
}

void MainWindow::UpdateSidecarTileVisual(const SidecarTileRefs &tile) {
	if (!tile.dot || !tile.sub_text || !tile.accent_bar)
		return;

	BlfRuntimeState rt{};
	auto it = m_blf_states.find(tile.norm_ext);
	if (it != m_blf_states.end()) {
		rt = it->second;
	} else {
		rt.state = m_controller.IsConnectedOrStarting() ? TSIP_BLF_UNKNOWN : TSIP_BLF_OFFLINE;
	}

	switch (rt.state) {
	case TSIP_BLF_TERMINATED: {
		auto brush = SolidColorBrush(make_color(46, 160, 67)); // Available
		tile.dot.Fill(brush);
		tile.dot.Stroke(nullptr);
		tile.dot.StrokeThickness(0);
		tile.accent_bar.Background(brush);
		tile.sub_text.Text(rt.remote_text.empty() ? L"Available" : to_hstr("Available · " + rt.remote_text));
		break;
	}
	case TSIP_BLF_EARLY: {
		auto brush = SolidColorBrush(make_color(210, 153, 34)); // Ringing
		tile.dot.Fill(brush);
		tile.dot.Stroke(nullptr);
		tile.dot.StrokeThickness(0);
		tile.accent_bar.Background(brush);
		tile.sub_text.Text(rt.remote_text.empty() ? L"Ringing" : to_hstr("Ringing: " + rt.remote_text));
		break;
	}
	case TSIP_BLF_CONFIRMED: {
		auto brush = SolidColorBrush(make_color(218, 54, 51)); // Busy
		tile.dot.Fill(brush);
		tile.dot.Stroke(nullptr);
		tile.dot.StrokeThickness(0);
		tile.accent_bar.Background(brush);
		tile.sub_text.Text(rt.remote_text.empty() ? L"Busy" : to_hstr("Busy: " + rt.remote_text));
		break;
	}
	case TSIP_BLF_OFFLINE: {
		auto brush = SolidColorBrush(make_color(110, 118, 129)); // Offline
		tile.dot.Fill(brush);
		tile.dot.Stroke(nullptr);
		tile.dot.StrokeThickness(0);
		tile.accent_bar.Background(brush);
		std::string label = rt.remote_text.empty() ? "Offline" : ("Offline · " + rt.remote_text);
		tile.sub_text.Text(to_hstr(label));
		break;
	}
	case TSIP_BLF_UNKNOWN:
	default: {
		auto ring = SolidColorBrush(make_color(139, 148, 158)); // Unknown (hollow ring)
		tile.dot.Fill(SolidColorBrush(make_color(0, 0, 0, 0)));
		tile.dot.Stroke(ring);
		tile.dot.StrokeThickness(1.5);
		tile.accent_bar.Background(SolidColorBrush(make_color(139, 148, 158, 120)));
		tile.sub_text.Text(m_controller.IsConnectedOrStarting() ? L"Unknown (awaiting PBX)" : L"Unknown");
		break;
	}
	}
}

void MainWindow::UpdateSidecarVisualsForExtension(const std::string &norm_ext) {
	for (const auto &tile : m_sidecar_tiles) {
		if (tile.norm_ext == norm_ext) {
			UpdateSidecarTileVisual(tile);
		}
	}
}

void MainWindow::ResetAllBlfStates(tsip_blf_state_t state) {
	m_blf_states.clear();
	for (const auto &ext : tsip_winui_cfg::BuildUniqueSubscriptions(m_sidecar)) {
		m_blf_states[to_lower_ascii(trim_ascii(ext))] = {state, ""};
	}
	for (const auto &tile : m_sidecar_tiles) {
		m_blf_states[tile.norm_ext] = {state, ""};
		UpdateSidecarTileVisual(tile);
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
		m_last_rtp_summary = "No active media";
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
	std::string safe = tsip_winui_sec::RedactSensitiveLogText(line);
	m_controller.LogFileAsync(safe);
	m_diag_lines.push_back(std::move(safe));
	while (m_diag_lines.size() > 400) {
		m_diag_lines.pop_front();
	}
}

void MainWindow::ConnectWithCurrentConfig(const std::string &password) {
	m_is_registered = false;
	m_calls.clear();
	m_call_dialed_targets.clear();
	m_recorded_call_uids.clear();
	m_current_call_uid = 0;
	m_mwi_tracker.Reset();
	m_mwi_supported = false;
	m_mwi_new = 0;
	m_mwi_old = 0;
	m_mwi_status_text = m_mwi_enabled ? "Subscribing..." : "Disabled";
	UpdateVoicemailUi();
	m_sound_logic.ResetAllCalls();
	SyncSoundState();
	m_notif_mgr.DismissAllIncomingCalls();
	UpdateCallControls();

	SipAccountConfig acc{};
	acc.server = m_server;
	acc.port = m_port;
	acc.transport = m_transport;
	acc.media_enc = m_media_enc;
	acc.tls_ca_file = m_tls_ca_file;
	acc.proxy = m_proxy;
	acc.user = m_user;
	acc.auth_user = m_auth_user;
	acc.display_name = m_display_name;
	ResolveEffectiveAudioConfig(acc.audio_src_mod, acc.audio_src_dev, acc.audio_play_mod, acc.audio_play_dev);
	acc.log_sip = m_verbose_sip_trace;
	acc.reg_expires = 60;
	acc.mwi_enabled = m_mwi_enabled;
	acc.mwi_mailbox = m_mwi_mailbox;
	acc.speaker_volume = m_call_volume;

	std::vector<BlfTargetConfig> blfs;
	m_subscribed_extensions.clear();
	auto uniqueEntries = tsip_winui_cfg::BuildUniqueSubscriptionEntries(m_sidecar);
	blfs.reserve(uniqueEntries.size());
	m_subscribed_extensions.reserve(uniqueEntries.size());
	for (const auto &entry : uniqueEntries) {
		blfs.push_back({entry.first, entry.second, 60});
		m_subscribed_extensions.push_back(to_lower_ascii(trim_ascii(entry.first)));
	}

	UpdateSidecarChrome();
	RebuildSidecarGrid();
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
	m_sound_logic.ResetAllCalls();
	SyncSoundState();
	m_notif_mgr.DismissAllIncomingCalls();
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

uint64_t MainWindow::NowMs() {
	return static_cast<uint64_t>(
	    std::chrono::duration_cast<std::chrono::milliseconds>(
	        std::chrono::steady_clock::now().time_since_epoch())
	        .count());
}

void MainWindow::SyncSoundState() {
	auto desired = m_sound_logic.Evaluate();
	m_sound_mgr.SetContinuousState(desired.continuous_mode, desired.ringtone_volume, desired.is_test_ringtone);
	if (m_early_media_timer) {
		if (desired.needs_fast_diag_poll) {
			if (!m_early_media_timer.IsEnabled()) {
				m_early_media_timer.Start();
			}
		} else {
			if (m_early_media_timer.IsEnabled()) {
				m_early_media_timer.Stop();
			}
		}
	}
}

bool MainWindow::IsWindowForeground() const {
	try {
		HWND hwnd = winrt::Microsoft::UI::GetWindowFromWindowId(AppWindow().Id());
		if (!hwnd)
			return true;
		if (IsIconic(hwnd))
			return false;
		return GetForegroundWindow() == hwnd;
	} catch (...) {
		return true;
	}
}

void MainWindow::HideToTray() {
	try {
		if (auto aw = AppWindow()) {
			aw.Hide();
		}
	} catch (...) {
	}
}

void MainWindow::RestoreFromTray() {
	BringWindowToForeground();
}

void MainWindow::RequestFullExit() {
	m_force_exit = true;
	m_tray_mgr.Shutdown();
	Close();
}

void MainWindow::BringWindowToForeground() {
	try {
		if (auto aw = AppWindow()) {
			aw.Show();
		}
		HWND hwnd = winrt::Microsoft::UI::GetWindowFromWindowId(AppWindow().Id());
		if (hwnd) {
			if (IsIconic(hwnd)) {
				ShowWindow(hwnd, SW_RESTORE);
			} else {
				ShowWindow(hwnd, SW_SHOW);
			}
			SetForegroundWindow(hwnd);
		}
	} catch (...) {
	}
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
			m_sound_logic.ResetAllCalls();
			SyncSoundState();
			m_notif_mgr.DismissAllIncomingCalls();
			RegStatusDot().Fill(SolidColorBrush(make_color(218, 54, 51)));
			RegStatusText().Text(to_hstr("Start Failed (err=" + std::to_string(ev.data.app.err_code) + ")"));
			ResetAllBlfStates(TSIP_BLF_OFFLINE);
		} else if (ev.data.app.state == TSIP_APP_STOPPED) {
			m_is_registered = false;
			m_sound_logic.ResetAllCalls();
			SyncSoundState();
			m_notif_mgr.DismissAllIncomingCalls();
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
			m_last_reg_summary = "Registered (" + std::to_string(ev.data.reg.sip_code) + " " + ev.data.reg.reason + ")";
			m_reconnect_policy.OnRegistrationSucceeded();
			if (m_reconnect_timer)
				m_reconnect_timer.Stop();
			RegStatusDot().Fill(SolidColorBrush(make_color(46, 160, 67)));
			RegStatusText().Text(L"Registered");
			break;
		case TSIP_REG_REGISTERING:
			m_last_reg_summary = "Registering...";
			RegStatusDot().Fill(SolidColorBrush(make_color(210, 153, 34)));
			RegStatusText().Text(L"Registering...");
			break;
		case TSIP_REG_REGISTER_FAIL:
			m_is_registered = false;
			m_last_reg_summary = "Registration failed (SIP " + std::to_string(ev.data.reg.sip_code) + " " + ev.data.reg.reason + ")";
			RegStatusDot().Fill(SolidColorBrush(make_color(218, 54, 51)));
			RegStatusText().Text(to_hstr(ev.data.reg.reason[0]
			                                 ? (std::string("Reg Failed: ") + ev.data.reg.reason)
			                                 : ("Reg Failed (" + std::to_string(ev.data.reg.sip_code) + ")")));
			ResetAllBlfStates(TSIP_BLF_OFFLINE);
			ScheduleReconnectIfNeeded(ev.data.reg.sip_code);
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

	case TSIP_EVENT_BLF_STATE: {
		std::string ext = trim_ascii(ev.data.blf.extension);
		if (ext.empty() && ev.data.blf.contact_id >= 0 &&
		    static_cast<size_t>(ev.data.blf.contact_id) < m_subscribed_extensions.size()) {
			ext = m_subscribed_extensions[static_cast<size_t>(ev.data.blf.contact_id)];
		}
		std::string norm_ext = to_lower_ascii(ext);
		if (norm_ext.empty())
			break;

		std::string rem = ev.data.blf.remote_display[0] ? ev.data.blf.remote_display : ev.data.blf.remote_identity;
		if (!rem.empty()) {
			if (ev.data.blf.direction == TSIP_BLF_DIR_INITIATOR)
				rem = "-> " + rem;
			else if (ev.data.blf.direction == TSIP_BLF_DIR_RECIPIENT)
				rem = "<- " + rem;
		}
		m_blf_states[norm_ext] = {ev.data.blf.state, rem};
		UpdateSidecarVisualsForExtension(norm_ext);
		AppendDiagLog("[UI] BLF event id=" + std::to_string(ev.data.blf.contact_id) +
		              " ext=" + ext +
		              " state=" + std::to_string(static_cast<int>(ev.data.blf.state)) + " applied=1");
		break;
	}

	case TSIP_EVENT_CALL_STATE: {
		AppendDiagLog("[CALL] uid=" + std::to_string(ev.data.call.call_uid) +
		              " state=" + std::to_string(static_cast<int>(ev.data.call.state)) +
		              " code=" + std::to_string(ev.data.call.sip_code) +
		              " peer=" + ev.data.call.peer +
		              " reason=" + ev.data.call.reason);
		if (ev.data.call.state == TSIP_CALL_CLOSED) {
			std::string footerMsg;
			switch (ev.data.call.disposition) {
			case TSIP_CALL_DISP_MISSED: {
				std::string who = ev.data.call.peer_display[0]
				                      ? std::string(ev.data.call.peer_display)
				                      : tsip_winui_dir::ExtractDialableTarget(ev.data.call.peer);
				footerMsg = who.empty() ? "Missed call." : ("Missed call from " + who + ".");
				break;
			}
			case TSIP_CALL_DISP_DECLINED:
				footerMsg = "Call declined.";
				break;
			case TSIP_CALL_DISP_ANSWERED_ELSEWHERE:
				footerMsg = "Call answered elsewhere.";
				break;
			case TSIP_CALL_DISP_OUTBOUND_CANCELED:
				footerMsg = "Call canceled.";
				break;
			case TSIP_CALL_DISP_CALLER_CANCELED:
				footerMsg = "Call canceled by caller.";
				break;
			case TSIP_CALL_DISP_ANSWERED:
				footerMsg = "Call ended.";
				break;
			default: {
				std::string r = ev.data.call.reason;
				if (to_lower_ascii(r) == "unknown error")
					r.clear();
				if (!r.empty() || ev.data.call.sip_code > 0) {
					footerMsg = "Call ended";
					if (ev.data.call.sip_code > 0)
						footerMsg += " (" + std::to_string(ev.data.call.sip_code) + ")";
					if (!r.empty())
						footerMsg += ": " + r;
				} else {
					footerMsg = "Call ended.";
				}
				break;
			}
			}
			FooterLogText().Text(to_hstr(footerMsg));
			std::string endedTarget;
			if (auto dit = m_call_dialed_targets.find(ev.data.call.call_uid); dit != m_call_dialed_targets.end()) {
				endedTarget = dit->second;
				m_call_dialed_targets.erase(dit);
			} else {
				endedTarget = ev.data.call.peer;
			}
			m_calls.erase(ev.data.call.call_uid);
			if (tsip_winui_dial::ShouldClearDialFieldOnCallClosed(
			        to_utf8(DialBox().Text()), endedTarget, !m_calls.empty())) {
				DialBox().Text(L"");
				m_last_dial_target.clear();
			}
			m_sound_logic.OnCallState(ev.data.call.call_uid, TSIP_CALL_CLOSED, NowMs());
			SyncSoundState();
			m_notif_mgr.DismissIncomingCall(ev.data.call.call_uid);

			if (ev.data.call.call_uid != 0 &&
			    m_recorded_call_uids.insert(ev.data.call.call_uid).second) {
				tsip_winui_dir::CallHistoryRecord hr;
				hr.id = "h-" + std::to_string(m_session_epoch) + "-" + std::to_string(ev.data.call.call_uid);
				hr.account_id = ev.data.call.account_id;
				hr.call_uid = ev.data.call.call_uid;
				hr.direction = ev.data.call.direction;
				hr.disposition = ev.data.call.disposition;
				hr.peer_uri = ev.data.call.peer;
				hr.peer_display = ev.data.call.peer_display;
				hr.sip_code = ev.data.call.sip_code;
				hr.reason = ev.data.call.reason;
				hr.started_utc_ms = ev.data.call.started_utc_ms;
				hr.connected_utc_ms = ev.data.call.connected_utc_ms;
				hr.ended_utc_ms = ev.data.call.ended_utc_ms;
				if (hr.connected_utc_ms > 0 && hr.ended_utc_ms >= hr.connected_utc_ms) {
					hr.duration_sec = static_cast<uint32_t>((hr.ended_utc_ms - hr.connected_utc_ms) / 1000ULL);
				}
				if (m_history.AddOrDeduplicate(std::move(hr))) {
					EnqueueSaveHistory();
					RebuildHistoryList();
					UpdateMissedBadge();
				}
			}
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
				m_notif_mgr.DismissIncomingCall(ev.data.call.call_uid);
			}
			m_sound_logic.OnCallState(ev.data.call.call_uid, ev.data.call.state, NowMs());
			SyncSoundState();
			if (ev.data.call.state == TSIP_CALL_PROGRESS) {
				m_controller.RequestCallDiagnostics(ev.data.call.call_uid);
			}
			if (ev.data.call.state == TSIP_CALL_INCOMING) {
				m_current_call_uid = ev.data.call.call_uid;
				m_notif_mgr.ShowIncomingCall(ev.data.call.call_uid,
				                             ev.data.call.peer_display,
				                             ev.data.call.peer,
				                             IsWindowForeground());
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
		m_sound_logic.OnCallDiagnostics(ev.data.diag.call_uid,
		                                 ev.data.diag.rx_packets,
		                                 ev.data.diag.rx_audio_active != 0,
		                                 NowMs());
		SyncSoundState();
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
		m_last_rtp_summary = oss.str();
		break;
	}

	case TSIP_EVENT_MWI_STATE: {
		m_mwi_supported = (ev.data.mwi.supported != 0);
		m_mwi_new = ev.data.mwi.voice_new;
		m_mwi_old = ev.data.mwi.voice_old;
		m_mwi_status_text = ev.data.mwi.status_text[0] ? ev.data.mwi.status_text : (m_mwi_supported ? "Active" : "Unknown / Unsupported");
		UpdateVoicemailUi();
		if (m_mwi_tracker.ShouldNotify(m_mwi_notify_enabled && m_desktop_notifications_enabled,
		                               m_mwi_supported, m_mwi_new)) {
			const std::string label = !m_mwi_mailbox.empty() ? m_mwi_mailbox : m_user;
			m_notif_mgr.ShowVoicemailNotification(m_mwi_new, m_mwi_old, label);
			if (m_ringtone_enabled && m_calls.empty()) {
				m_sound_mgr.PlayVoicemailAlert(m_ringtone_volume);
			}
		}
		AppendDiagLog("[MWI] " + m_mwi_status_text);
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

bool MainWindow::ShowSaveJsonFileDialog(const std::wstring &default_name, std::wstring &out_path) {
	out_path.clear();
	IFileSaveDialog *pfd = nullptr;
	HRESULT hr = CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pfd));
	if (FAILED(hr) || !pfd)
		return false;

	COMDLG_FILTERSPEC filters[] = {
	    {L"JSON Configuration (*.json)", L"*.json"},
	    {L"All Files (*.*)", L"*.*"},
	};
	pfd->SetFileTypes(2, filters);
	pfd->SetDefaultExtension(L"json");
	pfd->SetFileName(default_name.c_str());

	DWORD opts = 0;
	if (SUCCEEDED(pfd->GetOptions(&opts))) {
		pfd->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT | FOS_PATHMUSTEXIST);
	}

	HWND hwnd = nullptr;
	try {
		hwnd = winrt::Microsoft::UI::GetWindowFromWindowId(AppWindow().Id());
	} catch (...) {
	}

	bool ok = false;
	if (SUCCEEDED(pfd->Show(hwnd))) {
		IShellItem *psi = nullptr;
		if (SUCCEEDED(pfd->GetResult(&psi)) && psi) {
			PWSTR pszPath = nullptr;
			if (SUCCEEDED(psi->GetDisplayName(SIGDN_FILESYSPATH, &pszPath)) && pszPath) {
				out_path = pszPath;
				CoTaskMemFree(pszPath);
				ok = !out_path.empty();
			}
			psi->Release();
		}
	}
	pfd->Release();
	return ok;
}

bool MainWindow::ShowOpenJsonFileDialog(std::wstring &out_path) {
	out_path.clear();
	IFileOpenDialog *pfd = nullptr;
	HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pfd));
	if (FAILED(hr) || !pfd)
		return false;

	COMDLG_FILTERSPEC filters[] = {
	    {L"JSON Configuration (*.json)", L"*.json"},
	    {L"All Files (*.*)", L"*.*"},
	};
	pfd->SetFileTypes(2, filters);

	DWORD opts = 0;
	if (SUCCEEDED(pfd->GetOptions(&opts))) {
		pfd->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST);
	}

	HWND hwnd = nullptr;
	try {
		hwnd = winrt::Microsoft::UI::GetWindowFromWindowId(AppWindow().Id());
	} catch (...) {
	}

	bool ok = false;
	if (SUCCEEDED(pfd->Show(hwnd))) {
		IShellItem *psi = nullptr;
		if (SUCCEEDED(pfd->GetResult(&psi)) && psi) {
			PWSTR pszPath = nullptr;
			if (SUCCEEDED(psi->GetDisplayName(SIGDN_FILESYSPATH, &pszPath)) && pszPath) {
				out_path = pszPath;
				CoTaskMemFree(pszPath);
				ok = !out_path.empty();
			}
			psi->Release();
		}
	}
	pfd->Release();
	return ok;
}

void MainWindow::ShowImportConfirmationDialog(const tsip_winui_cfg::ConfigImportResult &parsed,
                                              bool is_full_config,
                                              const std::string &source_path) {
	auto weak = get_weak();

	StackPanel p;
	p.Spacing(8);

	std::ostringstream oss;
	oss << "Source: " << source_path << "\n"
	    << "Type: " << (is_full_config ? "Full Configuration" : "BLF Layout")
	    << " (schema v" << parsed.schema_version << ")\n"
	    << "BLF Keys: " << parsed.sidecar.keys.size()
	    << " across " << parsed.sidecar.row_count << " row(s)"
	    << " (" << parsed.unique_subscription_count << " unique SIP subscription(s))\n\n";

	if (is_full_config) {
		oss << "Will replace:\n"
		    << "- SIP server (" << (parsed.account.server.empty() ? "(empty)" : parsed.account.server)
		    << ":" << parsed.account.port << ", " << parsed.account.transport << ") & username ("
		    << (parsed.account.user.empty() ? "(empty)" : parsed.account.user) << ")\n"
		    << "- UI theme, sounds & notifications preferences\n"
		    << "- BLF sidecar layout & keys\n\n"
		    << "Preserved: Your current SIP password and local Windows audio device selections.\n"
		    << "Note: tSIP will disconnect (if active) and will NOT auto-connect. Please review SIP Account Settings before connecting.";
	} else {
		oss << "Will replace:\n"
		    << "- Current BLF sidecar layout, row count, and keys.\n\n"
		    << "Preserved: SIP account, password, audio devices, sounds, and theme.";
	}

	if (!parsed.warnings.empty()) {
		oss << "\n\nSecurity notices:";
		for (const auto &w : parsed.warnings) {
			oss << "\n- " << w;
		}
	}

	TextBlock previewText;
	previewText.Text(to_hstr(oss.str()));
	previewText.TextWrapping(TextWrapping::Wrap);
	previewText.FontSize(12);
	p.Children().Append(previewText);

	ContentDialog dlg;
	dlg.XamlRoot(RootGrid().XamlRoot());
	dlg.Title(box_value(is_full_config ? L"Confirm Full Configuration Import" : L"Confirm BLF Layout Import"));
	dlg.Content(p);
	dlg.PrimaryButtonText(L"Apply Import");
	dlg.CloseButtonText(L"Cancel");
	dlg.DefaultButton(ContentDialogButton::Close);

	dlg.PrimaryButtonClick([weak, parsed, is_full_config](ContentDialog const &, ContentDialogButtonClickEventArgs const &) {
		auto strong = weak.get();
		if (!strong)
			return;

		std::filesystem::path bakPath;
		std::string bakErr;
		if (!tsip_winui_cfg::BackupSettingsFile(get_settings_path(), bakPath, bakErr)) {
			strong->AppendDiagLog("[CFG] Backup failed before import: " + bakErr);
			strong->FooterLogText().Text(to_hstr(bakErr));
			return;
		}
		if (!bakPath.empty()) {
			strong->AppendDiagLog("[CFG] Backed up previous settings to " + bakPath.string());
		}

		if (!is_full_config) {
			const bool subsChanged = tsip_winui_cfg::SubscriptionSetChanged(strong->m_sidecar, parsed.sidecar);
			strong->m_sidecar_editing = false;
			strong->m_sidecar = parsed.sidecar;
			if (parsed.has_blf_click_mode) {
				strong->m_blf_click_mode = parsed.blf_click_mode;
				strong->m_initializing = true;
				strong->BlfInCallModeBox().SelectedIndex(strong->m_blf_click_mode == 1 ? 1 : 0);
				strong->m_initializing = false;
			}
			strong->SaveSettings();
			strong->m_initializing = true;
			strong->BlfDensityBox().SelectedIndex(static_cast<int>(strong->m_sidecar.density));
			strong->m_initializing = false;
			strong->UpdateSidecarChrome();
			strong->RebuildSidecarGrid();

			if (subsChanged && strong->m_controller.IsConnectedOrStarting()) {
				strong->AppendDiagLog("[CFG] Imported BLF layout changed subscriptions; reconnecting.");
				strong->ConnectWithCurrentConfig(strong->m_session_password);
			} else {
				strong->AppendDiagLog("[CFG] Imported BLF layout applied (subscriptions unchanged).");
				strong->FooterLogText().Text(L"Imported BLF layout applied.");
			}
		} else {
			if (strong->m_controller.IsConnectedOrStarting()) {
				strong->DisconnectCore();
			}
			strong->m_sidecar_editing = false;
			strong->m_server = parsed.account.server;
			strong->m_port = parsed.account.port;
			if (parsed.account.transport == "tls")
				strong->m_transport = TSIP_TRANSPORT_TLS;
			else if (parsed.account.transport == "tcp")
				strong->m_transport = TSIP_TRANSPORT_TCP;
			else
				strong->m_transport = TSIP_TRANSPORT_UDP;
			if (parsed.account.media_enc == "srtp-mand")
				strong->m_media_enc = TSIP_MEDIA_ENC_SRTP_MANDATORY;
			else if (parsed.account.media_enc == "srtp")
				strong->m_media_enc = TSIP_MEDIA_ENC_SRTP_OPTIONAL;
			else
				strong->m_media_enc = TSIP_MEDIA_ENC_NONE;
			strong->m_proxy = parsed.account.proxy;
			strong->m_user = parsed.account.user;
			strong->m_auth_user = parsed.account.auth_user;
			strong->m_display_name = parsed.account.display_name;
			strong->LoadSavedPasswordForCurrentAccount();
			strong->m_reconnect_policy.OnCredentialsOrConfigChanged();

			strong->m_theme_mode = parsed.ui.theme_mode;
			strong->m_blf_click_mode = parsed.ui.blf_click_mode;
			strong->m_initializing = true;
			strong->BlfInCallModeBox().SelectedIndex(strong->m_blf_click_mode == 1 ? 1 : 0);
			strong->m_initializing = false;

			strong->m_voicemail_dial = parsed.account.voicemail_dial.empty() ? "*97" : parsed.account.voicemail_dial;
			strong->m_mwi_enabled = parsed.account.mwi_enabled;
			strong->m_mwi_mailbox = parsed.account.mwi_mailbox;
			strong->m_mwi_notify_enabled = parsed.account.mwi_notify_enabled;
			strong->UpdateVoicemailUi();
			strong->m_ringtone_enabled = parsed.sounds.ringtone_enabled;
			strong->m_ringtone_volume = parsed.sounds.ringtone_volume;
			strong->m_call_volume = parsed.sounds.call_volume;
			strong->m_controller.SetSpeakerVolume(strong->m_call_volume);
			strong->CallVolumeSlider().Value(static_cast<double>(strong->m_call_volume));
			strong->CallVolumeText().Text(to_hstr(std::to_string(strong->m_call_volume) + "%"));
			strong->m_keypad_sounds_enabled = parsed.sounds.keypad_sounds_enabled;
			strong->m_ringback_enabled = parsed.sounds.ringback_enabled;
			strong->m_desktop_notifications_enabled = parsed.sounds.desktop_notifications_enabled;
			strong->m_sound_logic.UpdateSettings({
			    strong->m_ringtone_enabled,
			    strong->m_ringtone_volume,
			    strong->m_keypad_sounds_enabled,
			    strong->m_ringback_enabled});
			strong->m_notif_mgr.SetEnabled(strong->m_desktop_notifications_enabled);
			strong->SyncSoundState();

			strong->m_sidecar = parsed.sidecar;
			strong->SaveSettings();
			strong->m_initializing = true;
			strong->BlfDensityBox().SelectedIndex(static_cast<int>(strong->m_sidecar.density));
			strong->m_initializing = false;
			strong->ApplyThemeMode();
			strong->UpdateSidecarChrome();
			strong->RebuildSidecarGrid();
			strong->ResetAllBlfStates(TSIP_BLF_OFFLINE);

			strong->RegStatusText().Text(strong->m_server.empty() || strong->m_user.empty()
			                                 ? L"Not Configured"
			                                 : L"Disconnected");
			strong->AccountSummaryText().Text(strong->m_server.empty() || strong->m_user.empty()
			                                      ? L"No SIP account configured — open Settings to connect"
			                                      : to_hstr(strong->m_user + "@" + strong->m_server + " — Disconnected (review Settings before connecting)"));
			strong->ReconnectBtn().IsEnabled(!strong->m_server.empty() && !strong->m_user.empty());
			strong->AppendDiagLog("[CFG] Imported full configuration; auto-connect suppressed for user review.");
			strong->FooterLogText().Text(L"Imported full configuration. Review SIP Account Settings before connecting.");
		}
	});

	dlg.ShowAsync();
}

void MainWindow::StartDirectoryWriter() {
	std::lock_guard<std::mutex> lock(m_dir_io_mutex);
	if (!m_dir_io_thread.joinable()) {
		m_dir_io_stop = false;
		m_dir_io_thread = std::thread(&MainWindow::DirectoryWriterLoop, this);
	}
}

void MainWindow::StopDirectoryWriter() {
	{
		std::lock_guard<std::mutex> lock(m_dir_io_mutex);
		m_dir_io_stop = true;
	}
	m_dir_io_cv.notify_all();
	if (m_dir_io_thread.joinable()) {
		m_dir_io_thread.join();
	}
}

void MainWindow::DirectoryWriterLoop() {
	for (;;) {
		bool savePb = false;
		bool saveHist = false;
		std::string pbJson;
		std::string histJson;
		{
			std::unique_lock<std::mutex> lock(m_dir_io_mutex);
			m_dir_io_cv.wait(lock, [&] {
				return m_dir_io_stop || m_dir_save_phonebook || m_dir_save_history;
			});
			if (!m_dir_save_phonebook && !m_dir_save_history && m_dir_io_stop)
				break;
			savePb = m_dir_save_phonebook;
			saveHist = m_dir_save_history;
			m_dir_save_phonebook = false;
			m_dir_save_history = false;
			if (savePb)
				pbJson = std::move(m_dir_phonebook_json);
			if (saveHist)
				histJson = std::move(m_dir_history_json);
		}
		if (savePb) {
			tsip_win32::WindowsCredentialStore::WriteFileAtomic(get_phonebook_path(), pbJson);
		}
		if (saveHist) {
			tsip_win32::WindowsCredentialStore::WriteFileAtomic(get_history_path(), histJson);
		}
	}
}

void MainWindow::EnqueueSavePhonebook() {
	{
		std::lock_guard<std::mutex> lock(m_dir_io_mutex);
		m_dir_phonebook_json = m_phonebook.SerializeJson();
		m_dir_save_phonebook = true;
	}
	m_dir_io_cv.notify_one();
}

void MainWindow::EnqueueSaveHistory() {
	{
		std::lock_guard<std::mutex> lock(m_dir_io_mutex);
		m_dir_history_json = m_history.SerializeJson();
		m_dir_save_history = true;
	}
	m_dir_io_cv.notify_one();
}

void MainWindow::SetWorkspaceTab(int tab) {
	m_workspace_tab = (tab == 1) ? 1 : 0;
	UpdateWorkspaceTabChrome();
	if (!m_initializing) {
		SaveSettings();
	}
}

void MainWindow::UpdateWorkspaceTabChrome() {
	const bool isContacts = (m_workspace_tab == 0);
	ContactsTabGrid().Visibility(isContacts ? Visibility::Visible : Visibility::Collapsed);
	HistoryTabGrid().Visibility(isContacts ? Visibility::Collapsed : Visibility::Visible);

	if (isContacts) {
		WorkspaceContactsTabBtn().BorderBrush(SolidColorBrush(make_color(0, 120, 212)));
		WorkspaceContactsTabBtn().BorderThickness(Thickness{1.5, 1.5, 1.5, 1.5});
		WorkspaceHistoryTabBtn().BorderThickness(Thickness{1, 1, 1, 1});
		WorkspaceHistoryTabBtn().ClearValue(Control::BorderBrushProperty());
	} else {
		WorkspaceHistoryTabBtn().BorderBrush(SolidColorBrush(make_color(0, 120, 212)));
		WorkspaceHistoryTabBtn().BorderThickness(Thickness{1.5, 1.5, 1.5, 1.5});
		WorkspaceContactsTabBtn().BorderThickness(Thickness{1, 1, 1, 1});
		WorkspaceContactsTabBtn().ClearValue(Control::BorderBrushProperty());
	}
}

void MainWindow::OnContactsToggleClick(IInspectable const &, RoutedEventArgs const &) {
	if (m_workspace_expanded && m_workspace_tab == 0) {
		SetWorkspaceExpanded(false);
	} else {
		SetWorkspaceTab(0);
		SetWorkspaceExpanded(true);
	}
}

void MainWindow::OnHistoryToggleClick(IInspectable const &, RoutedEventArgs const &) {
	if (m_workspace_expanded && m_workspace_tab == 1) {
		SetWorkspaceExpanded(false);
	} else {
		SetWorkspaceTab(1);
		SetWorkspaceExpanded(true);
	}
}

void MainWindow::OnWorkspaceContactsTabClick(IInspectable const &, RoutedEventArgs const &) {
	SetWorkspaceTab(0);
}

void MainWindow::OnWorkspaceHistoryTabClick(IInspectable const &, RoutedEventArgs const &) {
	SetWorkspaceTab(1);
}

void MainWindow::OnWorkspaceCloseClick(IInspectable const &, RoutedEventArgs const &) {
	SetWorkspaceExpanded(false);
}

void MainWindow::OnContactsSearchChanged(IInspectable const &, TextChangedEventArgs const &) {
	RebuildContactsList();
}

void MainWindow::OnAddContactClick(IInspectable const &, RoutedEventArgs const &) {
	OpenContactEditorDialog("");
}

void MainWindow::OnHistorySearchChanged(IInspectable const &, TextChangedEventArgs const &) {
	RebuildHistoryList();
}

void MainWindow::OnHistoryFilterChanged(IInspectable const &, SelectionChangedEventArgs const &) {
	if (m_initializing)
		return;
	RebuildHistoryList();
}

void MainWindow::CopyTextToClipboard(const std::string &text, const std::string &statusMsg) {
	if (text.empty())
		return;
	Windows::ApplicationModel::DataTransfer::DataPackage pkg;
	pkg.SetText(to_hstr(text));
	Windows::ApplicationModel::DataTransfer::Clipboard::SetContent(pkg);
	FooterLogText().Text(to_hstr(statusMsg));
}

void MainWindow::DialFromDirectory(const std::string &target, const std::string &label) {
	std::string cleanTarget = trim_ascii(target);
	if (cleanTarget.empty())
		return;
	if (!m_controller.IsConnectedOrStarting()) {
		FooterLogText().Text(L"Not connected. Open Settings to configure a SIP account.");
		return;
	}
	if (!m_calls.empty()) {
		FooterLogText().Text(L"A call is already active. Hang up or use Transfer / Switch before placing a new directory call.");
		return;
	}
	DialBox().Text(to_hstr(cleanTarget));
	uint32_t uid = 0;
	int err = m_controller.Dial(0, cleanTarget, uid);
	if (err == 0) {
		m_current_call_uid = uid;
		if (uid != 0) {
			m_call_dialed_targets[uid] = cleanTarget;
		}
		FooterLogText().Text(to_hstr("Dialing " + (label.empty() ? cleanTarget : (label + " (" + cleanTarget + ")")) + "..."));
	} else {
		FooterLogText().Text(to_hstr("Dial failed (err=" + std::to_string(err) + ")"));
	}
}

void MainWindow::UpdateMissedBadge() {
	size_t missed = m_history.MissedCount();
	if (missed > 0) {
		HistoryMissedCountText().Text(to_hstr(std::to_string(missed)));
		HistoryMissedBadge().Visibility(Visibility::Visible);
	} else {
		HistoryMissedBadge().Visibility(Visibility::Collapsed);
	}
}

void MainWindow::RebuildContactsList() {
	auto panel = ContactsListPanel();
	panel.Children().Clear();

	const auto &coStatus = m_company_dir.Status();
	if (coStatus.configured) {
		std::string stLine = "Company [" + tsip_winui_dir::SyncStateLabel(coStatus.sync_state) + "]: " +
		                     std::to_string(coStatus.count) + " contact(s)";
		if (coStatus.last_synced_utc_ms > 0) {
			stLine += " • Synced " + format_local_timestamp(coStatus.last_synced_utc_ms);
		}
		if (!coStatus.last_error.empty() && coStatus.sync_state != tsip_winui_dir::CompanyDirectorySyncState::Current) {
			stLine += " — " + coStatus.last_error;
		}
		CompanyDirStatusText().Text(to_hstr(stLine));
		CompanyDirStatusText().Visibility(Visibility::Visible);
	} else {
		CompanyDirStatusText().Visibility(Visibility::Collapsed);
	}

	const std::string q = trim_ascii(to_utf8(ContactsSearchBox().Text()));
	struct ListedContact {
		const tsip_winui_dir::PhonebookContact *contact;
		bool is_company;
	};
	std::vector<ListedContact> listed;
	if (m_contacts_source_filter != tsip_winui_dir::ContactSourceFilter::CompanyOnly) {
		for (const auto *c : m_phonebook.Search(q)) {
			listed.push_back({c, false});
		}
	}
	if (m_contacts_source_filter != tsip_winui_dir::ContactSourceFilter::PersonalOnly) {
		for (const auto *c : m_company_dir.Search(q)) {
			listed.push_back({c, true});
		}
	}
	if (listed.empty()) {
		ContactsEmptyPanel().Visibility(Visibility::Visible);
		return;
	}
	ContactsEmptyPanel().Visibility(Visibility::Collapsed);

	auto weak = get_weak();
	for (const auto &entry : listed) {
		const auto *c = entry.contact;
		const bool isCompany = entry.is_company;
		Border card;
		card.CornerRadius(CornerRadius{6, 6, 6, 6});
		card.Padding(Thickness{10, 8, 10, 8});
		card.Background(Application::Current().Resources().Lookup(box_value(L"SubtleFillColorSecondaryBrush")).try_as<Brush>());
		const bool highlighted = (!m_highlight_contact_id.empty() && c->id == m_highlight_contact_id);
		card.BorderThickness(Thickness{highlighted ? 1.5 : 1.0, highlighted ? 1.5 : 1.0, highlighted ? 1.5 : 1.0, highlighted ? 1.5 : 1.0});
		if (highlighted) {
			card.BorderBrush(SolidColorBrush(make_color(0, 120, 212)));
		}

		StackPanel rootStack;
		rootStack.Spacing(6);

		// Header: Display Name + Edit/Delete
		Grid hdrGrid;
		hdrGrid.ColumnSpacing(6);
		ColumnDefinition hc0, hc1, hc2;
		hc0.Width(GridLength{1, GridUnitType::Star});
		hc1.Width(GridLength{0, GridUnitType::Auto});
		hc2.Width(GridLength{0, GridUnitType::Auto});
		hdrGrid.ColumnDefinitions().Append(hc0);
		hdrGrid.ColumnDefinitions().Append(hc1);
		hdrGrid.ColumnDefinitions().Append(hc2);

		StackPanel titleStack;
		titleStack.Spacing(1);
		TextBlock nameTb;
		nameTb.Text(to_hstr(c->display_name.empty() ? "Unnamed Contact" : c->display_name));
		nameTb.FontWeight(winrt::Microsoft::UI::Text::FontWeights::SemiBold());
		nameTb.FontSize(13);
		nameTb.TextTrimming(TextTrimming::CharacterEllipsis);
		titleStack.Children().Append(nameTb);

		std::string orgLine;
		if (!c->company.empty() && !c->department.empty())
			orgLine = c->company + " — " + c->department;
		else if (!c->company.empty())
			orgLine = c->company;
		else if (!c->department.empty())
			orgLine = c->department;
		if (!orgLine.empty()) {
			TextBlock orgTb;
			orgTb.Text(to_hstr(orgLine));
			orgTb.FontSize(11);
			orgTb.Opacity(0.75);
			orgTb.TextTrimming(TextTrimming::CharacterEllipsis);
			titleStack.Children().Append(orgTb);
		}
		if (!c->email.empty()) {
			TextBlock mailTb;
			mailTb.Text(to_hstr(c->email));
			mailTb.FontSize(11);
			mailTb.Opacity(0.68);
			mailTb.TextTrimming(TextTrimming::CharacterEllipsis);
			titleStack.Children().Append(mailTb);
		}

		const std::string cid = c->id;
		if (isCompany) {
			Border badge;
			badge.CornerRadius(CornerRadius{4, 4, 4, 4});
			badge.Padding(Thickness{6, 2, 6, 2});
			badge.Background(SolidColorBrush(make_color(15, 76, 129)));
			badge.VerticalAlignment(VerticalAlignment::Center);
			TextBlock badgeTb;
			badgeTb.Text(L"Company");
			badgeTb.Foreground(SolidColorBrush(make_color(255, 255, 255)));
			badgeTb.FontSize(10);
			badgeTb.FontWeight(winrt::Microsoft::UI::Text::FontWeights::SemiBold());
			badge.Child(badgeTb);
			Grid::SetColumn(titleStack, 0);
			Grid::SetColumn(badge, 1);
			hdrGrid.Children().Append(titleStack);
			hdrGrid.Children().Append(badge);
		} else {
			Button editBtn;
			editBtn.Content(box_value(L"Edit"));
			editBtn.FontSize(11);
			editBtn.Padding(Thickness{8, 3, 8, 3});
			editBtn.CornerRadius(CornerRadius{5, 5, 5, 5});
			editBtn.Click([weak, cid](IInspectable const &, RoutedEventArgs const &) {
				if (auto strong = weak.get()) {
					strong->OpenContactEditorDialog(cid);
				}
			});

			Button delBtn;
			delBtn.Content(box_value(L"Del"));
			delBtn.FontSize(11);
			delBtn.Padding(Thickness{8, 3, 8, 3});
			delBtn.CornerRadius(CornerRadius{5, 5, 5, 5});
			delBtn.Click([weak, cid](IInspectable const &, RoutedEventArgs const &) {
				if (auto strong = weak.get()) {
					strong->OpenDeleteContactConfirmDialog(cid);
				}
			});

			Grid::SetColumn(titleStack, 0);
			Grid::SetColumn(editBtn, 1);
			Grid::SetColumn(delBtn, 2);
			hdrGrid.Children().Append(titleStack);
			hdrGrid.Children().Append(editBtn);
			hdrGrid.Children().Append(delBtn);
		}
		rootStack.Children().Append(hdrGrid);

		// Numbers list (Click-to-call, Copy, optional Add to BLF for internal extensions)
		std::string blfExt;
		for (const auto &num : c->numbers) {
			Grid nRow;
			nRow.ColumnSpacing(6);
			ColumnDefinition nc0, nc1, nc2;
			nc0.Width(GridLength{1, GridUnitType::Star});
			nc1.Width(GridLength{0, GridUnitType::Auto});
			nc2.Width(GridLength{0, GridUnitType::Auto});
			nRow.ColumnDefinitions().Append(nc0);
			nRow.ColumnDefinitions().Append(nc1);
			nRow.ColumnDefinitions().Append(nc2);

			TextBlock numTb;
			std::string lbl = num.label.empty() ? "Work" : num.label;
			numTb.Text(to_hstr(lbl + ": " + num.number));
			numTb.FontSize(12);
			numTb.VerticalAlignment(VerticalAlignment::Center);
			numTb.TextTrimming(TextTrimming::CharacterEllipsis);

			const std::string dialNum = num.number;
			const std::string dispName = c->display_name;
			Button callBtn;
			callBtn.Content(box_value(L"Call"));
			callBtn.FontSize(11);
			callBtn.Padding(Thickness{8, 3, 8, 3});
			callBtn.CornerRadius(CornerRadius{5, 5, 5, 5});
			callBtn.Click([weak, dialNum, dispName](IInspectable const &, RoutedEventArgs const &) {
				if (auto strong = weak.get()) {
					strong->DialFromDirectory(dialNum, dispName);
				}
			});

			Button copyBtn;
			copyBtn.Content(box_value(L"Copy"));
			copyBtn.FontSize(11);
			copyBtn.Padding(Thickness{8, 3, 8, 3});
			copyBtn.CornerRadius(CornerRadius{5, 5, 5, 5});
			copyBtn.Click([weak, dialNum](IInspectable const &, RoutedEventArgs const &) {
				if (auto strong = weak.get()) {
					strong->CopyTextToClipboard(dialNum, "Copied " + dialNum + " to clipboard.");
				}
			});

			Grid::SetColumn(numTb, 0);
			Grid::SetColumn(callBtn, 1);
			Grid::SetColumn(copyBtn, 2);
			nRow.Children().Append(numTb);
			nRow.Children().Append(callBtn);
			nRow.Children().Append(copyBtn);
			rootStack.Children().Append(nRow);

			if (blfExt.empty() && (num.is_internal || tsip_winui_dir::IsInternalExtensionCandidate(num.number))) {
				blfExt = num.number;
			}
		}

		if (!blfExt.empty()) {
			const std::string dispName = c->display_name;
			Button blfBtn;
			blfBtn.Content(box_value(to_hstr("Add Ext " + blfExt + " to BLF")));
			blfBtn.FontSize(11);
			blfBtn.Padding(Thickness{8, 3, 8, 3});
			blfBtn.CornerRadius(CornerRadius{5, 5, 5, 5});
			blfBtn.Click([weak, dispName, blfExt](IInspectable const &, RoutedEventArgs const &) {
				if (auto strong = weak.get()) {
					strong->OpenAddToBlfDialog(dispName, blfExt);
				}
			});
			rootStack.Children().Append(blfBtn);
		}

		card.Child(rootStack);
		panel.Children().Append(card);
	}
}

void MainWindow::RebuildHistoryList() {
	auto panel = HistoryListPanel();
	panel.Children().Clear();

	tsip_winui_dir::CallHistoryFilter filter = tsip_winui_dir::CallHistoryFilter::All;
	int fIdx = HistoryFilterBox().SelectedIndex();
	if (fIdx == 1) filter = tsip_winui_dir::CallHistoryFilter::Missed;
	else if (fIdx == 2) filter = tsip_winui_dir::CallHistoryFilter::Incoming;
	else if (fIdx == 3) filter = tsip_winui_dir::CallHistoryFilter::Outgoing;

	const std::string q = trim_ascii(to_utf8(HistorySearchBox().Text()));
	std::vector<tsip_winui_dir::PhonebookContact> combinedContacts = m_phonebook.Contacts();
	const auto &coContacts = m_company_dir.Contacts();
	combinedContacts.insert(combinedContacts.end(), coContacts.begin(), coContacts.end());
	auto rows = m_history.FilterAndSearch(filter, q, combinedContacts);
	if (rows.empty()) {
		HistoryEmptyPanel().Visibility(Visibility::Visible);
		return;
	}
	HistoryEmptyPanel().Visibility(Visibility::Collapsed);

	auto weak = get_weak();
	for (const auto &row : rows) {
		const auto &r = row.record;
		Border card;
		card.CornerRadius(CornerRadius{6, 6, 6, 6});
		card.Padding(Thickness{10, 8, 10, 8});
		card.Background(Application::Current().Resources().Lookup(box_value(L"SubtleFillColorSecondaryBrush")).try_as<Brush>());
		card.BorderThickness(Thickness{1, 1, 1, 1});

		StackPanel rootStack;
		rootStack.Spacing(4);

		// Top row: direction glyph + resolved name + disposition badge
		Grid topGrid;
		topGrid.ColumnSpacing(6);
		ColumnDefinition tc0, tc1, tc2;
		tc0.Width(GridLength{0, GridUnitType::Auto});
		tc1.Width(GridLength{1, GridUnitType::Star});
		tc2.Width(GridLength{0, GridUnitType::Auto});
		topGrid.ColumnDefinitions().Append(tc0);
		topGrid.ColumnDefinitions().Append(tc1);
		topGrid.ColumnDefinitions().Append(tc2);

		FontIcon dirIcon;
		dirIcon.FontSize(13);
		dirIcon.VerticalAlignment(VerticalAlignment::Center);
		if (r.disposition == TSIP_CALL_DISP_MISSED) {
			dirIcon.Glyph(L"\xE717");
			dirIcon.Foreground(SolidColorBrush(make_color(218, 54, 51)));
		} else if (r.direction == TSIP_CALL_DIR_INBOUND) {
			dirIcon.Glyph(L"\xE77E");
			dirIcon.Foreground(SolidColorBrush(make_color(46, 160, 67)));
		} else {
			dirIcon.Glyph(L"\xE77D");
			dirIcon.Foreground(SolidColorBrush(make_color(0, 120, 212)));
		}

		TextBlock nameTb;
		nameTb.Text(to_hstr(row.resolved_name.empty() ? "Unknown" : row.resolved_name));
		nameTb.FontWeight(winrt::Microsoft::UI::Text::FontWeights::SemiBold());
		nameTb.FontSize(13);
		nameTb.TextTrimming(TextTrimming::CharacterEllipsis);

		TextBlock dispTb;
		dispTb.Text(to_hstr(tsip_winui_dir::DispositionDisplayLabel(r.disposition)));
		dispTb.FontSize(11);
		dispTb.Opacity(0.85);
		dispTb.VerticalAlignment(VerticalAlignment::Center);
		if (r.disposition == TSIP_CALL_DISP_MISSED) {
			dispTb.Foreground(SolidColorBrush(make_color(218, 54, 51)));
		}

		Grid::SetColumn(dirIcon, 0);
		Grid::SetColumn(nameTb, 1);
		Grid::SetColumn(dispTb, 2);
		topGrid.Children().Append(dirIcon);
		topGrid.Children().Append(nameTb);
		topGrid.Children().Append(dispTb);
		rootStack.Children().Append(topGrid);

		// Details row: raw number + localized timestamp + duration
		std::string metaLine = row.raw_number;
		std::string localTs = format_local_timestamp(r.started_utc_ms);
		if (!localTs.empty())
			metaLine += (metaLine.empty() ? "" : " • ") + localTs;
		if (r.duration_sec > 0 || r.disposition == TSIP_CALL_DISP_ANSWERED)
			metaLine += " • " + format_duration(r.duration_sec);
		TextBlock metaTb;
		metaTb.Text(to_hstr(metaLine));
		metaTb.FontSize(11);
		metaTb.Opacity(0.75);
		metaTb.TextTrimming(TextTrimming::CharacterEllipsis);
		rootStack.Children().Append(metaTb);

		// Actions row: Redial, Copy, Open/Add Contact
		StackPanel actRow;
		actRow.Orientation(Orientation::Horizontal);
		actRow.Spacing(6);

		const std::string targetNum = row.raw_number;
		const std::string resName = row.resolved_name;
		Button redialBtn;
		redialBtn.Content(box_value(L"Redial"));
		redialBtn.FontSize(11);
		redialBtn.Padding(Thickness{8, 3, 8, 3});
		redialBtn.CornerRadius(CornerRadius{5, 5, 5, 5});
		redialBtn.IsEnabled(!targetNum.empty());
		redialBtn.Click([weak, targetNum, resName](IInspectable const &, RoutedEventArgs const &) {
			if (auto strong = weak.get()) {
				strong->DialFromDirectory(targetNum, resName);
			}
		});
		actRow.Children().Append(redialBtn);

		Button copyBtn;
		copyBtn.Content(box_value(L"Copy"));
		copyBtn.FontSize(11);
		copyBtn.Padding(Thickness{8, 3, 8, 3});
		copyBtn.CornerRadius(CornerRadius{5, 5, 5, 5});
		copyBtn.IsEnabled(!targetNum.empty());
		copyBtn.Click([weak, targetNum](IInspectable const &, RoutedEventArgs const &) {
			if (auto strong = weak.get()) {
				strong->CopyTextToClipboard(targetNum, "Copied " + targetNum + " to clipboard.");
			}
		});
		actRow.Children().Append(copyBtn);

		if (row.has_contact_match) {
			const std::string cid = row.matched_contact_id;
			Button openBtn;
			openBtn.Content(box_value(L"Open Contact"));
			openBtn.FontSize(11);
			openBtn.Padding(Thickness{8, 3, 8, 3});
			openBtn.CornerRadius(CornerRadius{5, 5, 5, 5});
			openBtn.Click([weak, cid](IInspectable const &, RoutedEventArgs const &) {
				if (auto strong = weak.get()) {
					strong->m_highlight_contact_id = cid;
					strong->SetWorkspaceTab(0);
					strong->SetWorkspaceExpanded(true);
					strong->RebuildContactsList();
				}
			});
			actRow.Children().Append(openBtn);
		} else if (!targetNum.empty()) {
			const std::string prefillName = r.peer_display;
			Button addBtn;
			addBtn.Content(box_value(L"Add Contact"));
			addBtn.FontSize(11);
			addBtn.Padding(Thickness{8, 3, 8, 3});
			addBtn.CornerRadius(CornerRadius{5, 5, 5, 5});
			addBtn.Click([weak, prefillName, targetNum](IInspectable const &, RoutedEventArgs const &) {
				if (auto strong = weak.get()) {
					strong->OpenContactEditorDialog("", prefillName, targetNum);
				}
			});
			actRow.Children().Append(addBtn);
		}

		rootStack.Children().Append(actRow);
		card.Child(rootStack);
		panel.Children().Append(card);
	}
}

void MainWindow::OpenContactEditorDialog(const std::string &edit_contact_id,
                                         const std::string &prefill_name,
                                         const std::string &prefill_number) {
	auto weak = get_weak();
	const tsip_winui_dir::PhonebookContact *existing =
	    edit_contact_id.empty() ? nullptr : m_phonebook.FindById(edit_contact_id);

	StackPanel panel;
	panel.Spacing(8);

	TextBox nameBox;
	nameBox.Header(box_value(L"Display Name"));
	nameBox.Text(to_hstr(existing ? existing->display_name : prefill_name));

	TextBox companyBox;
	companyBox.Header(box_value(L"Company"));
	companyBox.Text(to_hstr(existing ? existing->company : ""));

	TextBox deptBox;
	deptBox.Header(box_value(L"Department"));
	deptBox.Text(to_hstr(existing ? existing->department : ""));

	TextBox emailBox;
	emailBox.Header(box_value(L"Email"));
	emailBox.Text(to_hstr(existing ? existing->email : ""));

	TextBlock numsHdr;
	numsHdr.Text(L"Phone Numbers / Extensions");
	numsHdr.FontWeight(winrt::Microsoft::UI::Text::FontWeights::SemiBold());

	StackPanel numbersPanel;
	numbersPanel.Spacing(6);

	struct NumRowControls {
		ComboBox labelBox;
		TextBox numBox;
		CheckBox internalCheck;
	};
	auto numRows = std::make_shared<std::vector<NumRowControls>>();

	auto addNumRow = [numbersPanel, numRows](const std::string &lbl, const std::string &num, bool is_int) {
		Grid g;
		g.ColumnSpacing(6);
		ColumnDefinition c0, c1, c2;
		c0.Width(GridLength{100, GridUnitType::Pixel});
		c1.Width(GridLength{1, GridUnitType::Star});
		c2.Width(GridLength{0, GridUnitType::Auto});
		g.ColumnDefinitions().Append(c0);
		g.ColumnDefinitions().Append(c1);
		g.ColumnDefinitions().Append(c2);

		ComboBox lb;
		lb.Items().Append(box_value(L"Work"));
		lb.Items().Append(box_value(L"Mobile"));
		lb.Items().Append(box_value(L"Extension"));
		lb.Items().Append(box_value(L"Other"));
		std::string llow = to_lower_ascii(lbl);
		lb.SelectedIndex(llow == "mobile" ? 1 : (llow == "extension" ? 2 : (llow == "other" ? 3 : 0)));

		TextBox nb;
		nb.PlaceholderText(L"Number or ext");
		nb.Text(to_hstr(num));

		CheckBox ic;
		ic.Content(box_value(L"Ext"));
		ic.IsChecked(is_int);

		Grid::SetColumn(lb, 0);
		Grid::SetColumn(nb, 1);
		Grid::SetColumn(ic, 2);
		g.Children().Append(lb);
		g.Children().Append(nb);
		g.Children().Append(ic);
		numbersPanel.Children().Append(g);
		numRows->push_back({lb, nb, ic});
	};

	if (existing && !existing->numbers.empty()) {
		for (const auto &n : existing->numbers) {
			addNumRow(n.label, n.number, n.is_internal);
		}
	} else {
		const bool isInt = tsip_winui_dir::IsInternalExtensionCandidate(prefill_number);
		addNumRow(isInt ? "Extension" : "Work", prefill_number, isInt);
	}

	Button addNumBtn;
	addNumBtn.Content(box_value(L"+ Add Number"));
	addNumBtn.CornerRadius(CornerRadius{5, 5, 5, 5});
	addNumBtn.Click([addNumRow](IInspectable const &, RoutedEventArgs const &) {
		addNumRow("Mobile", "", false);
	});

	TextBlock errTb;
	errTb.FontSize(11);
	errTb.Foreground(SolidColorBrush(make_color(218, 54, 51)));

	panel.Children().Append(nameBox);
	panel.Children().Append(companyBox);
	panel.Children().Append(deptBox);
	panel.Children().Append(emailBox);
	panel.Children().Append(numsHdr);
	panel.Children().Append(numbersPanel);
	panel.Children().Append(addNumBtn);
	panel.Children().Append(errTb);

	ScrollViewer scroll;
	scroll.MaxHeight(440);
	scroll.Content(panel);

	ContentDialog dlg;
	dlg.XamlRoot(RootGrid().XamlRoot());
	dlg.Title(box_value(existing ? L"Edit Contact" : L"Add Contact"));
	dlg.Content(scroll);
	dlg.PrimaryButtonText(L"Save");
	dlg.CloseButtonText(L"Cancel");
	dlg.DefaultButton(ContentDialogButton::Primary);

	dlg.PrimaryButtonClick([weak, edit_contact_id, nameBox, companyBox, deptBox, emailBox, numRows, errTb](
	                           ContentDialog const &, ContentDialogButtonClickEventArgs const &args) {
		auto strong = weak.get();
		if (!strong)
			return;
		tsip_winui_dir::PhonebookContact c;
		c.id = edit_contact_id;
		c.display_name = trim_ascii(to_utf8(nameBox.Text()));
		c.company = trim_ascii(to_utf8(companyBox.Text()));
		c.department = trim_ascii(to_utf8(deptBox.Text()));
		c.email = trim_ascii(to_utf8(emailBox.Text()));

		for (const auto &nr : *numRows) {
			std::string num = trim_ascii(to_utf8(nr.numBox.Text()));
			if (num.empty())
				continue;
			int idx = nr.labelBox.SelectedIndex();
			std::string lbl = (idx == 1) ? "Mobile" : ((idx == 2) ? "Extension" : ((idx == 3) ? "Other" : "Work"));
			bool isInt = nr.internalCheck.IsChecked() ? nr.internalCheck.IsChecked().Value() : false;
			c.numbers.push_back({lbl, num, isInt});
		}
		if (c.display_name.empty() || c.numbers.empty()) {
			errTb.Text(L"Please provide a display name and at least one phone number.");
			args.Cancel(true);
			return;
		}
		if (edit_contact_id.empty()) {
			strong->m_highlight_contact_id = strong->m_phonebook.Add(std::move(c));
		} else {
			strong->m_phonebook.Update(c);
			strong->m_highlight_contact_id = edit_contact_id;
		}
		strong->EnqueueSavePhonebook();
		strong->RebuildContactsList();
		strong->RebuildHistoryList();
	});

	dlg.ShowAsync();
}

void MainWindow::OpenDeleteContactConfirmDialog(const std::string &contact_id) {
	const auto *c = m_phonebook.FindById(contact_id);
	if (!c)
		return;
	auto weak = get_weak();
	ContentDialog dlg;
	dlg.XamlRoot(RootGrid().XamlRoot());
	dlg.Title(box_value(L"Delete Contact"));
	dlg.Content(box_value(to_hstr("Delete '" + c->display_name + "' from your local phonebook?")));
	dlg.PrimaryButtonText(L"Delete");
	dlg.CloseButtonText(L"Cancel");
	dlg.DefaultButton(ContentDialogButton::Close);
	dlg.PrimaryButtonClick([weak, contact_id](ContentDialog const &, ContentDialogButtonClickEventArgs const &) {
		if (auto strong = weak.get()) {
			strong->m_phonebook.Delete(contact_id);
			strong->EnqueueSavePhonebook();
			strong->RebuildContactsList();
			strong->RebuildHistoryList();
		}
	});
	dlg.ShowAsync();
}

void MainWindow::OnClearHistoryClick(IInspectable const &, RoutedEventArgs const &) {
	if (m_history.Records().empty())
		return;
	auto weak = get_weak();
	ContentDialog dlg;
	dlg.XamlRoot(RootGrid().XamlRoot());
	dlg.Title(box_value(L"Clear Call History"));
	dlg.Content(box_value(L"Clear all recorded calls from local call history? This cannot be undone."));
	dlg.PrimaryButtonText(L"Clear History");
	dlg.CloseButtonText(L"Cancel");
	dlg.DefaultButton(ContentDialogButton::Close);
	dlg.PrimaryButtonClick([weak](ContentDialog const &, ContentDialogButtonClickEventArgs const &) {
		if (auto strong = weak.get()) {
			strong->m_history.Clear();
			strong->EnqueueSaveHistory();
			strong->RebuildHistoryList();
			strong->UpdateMissedBadge();
			strong->FooterLogText().Text(L"Call history cleared.");
		}
	});
	dlg.ShowAsync();
}

void MainWindow::OpenAddToBlfDialog(const std::string &display_name, const std::string &extension) {
	if (m_sidecar.locked) {
		ContentDialog lockedDlg;
		lockedDlg.XamlRoot(RootGrid().XamlRoot());
		lockedDlg.Title(box_value(L"BLF Sidecar Locked"));
		lockedDlg.Content(box_value(L"Unlock the BLF sidecar first before adding or changing BLF keys."));
		lockedDlg.CloseButtonText(L"OK");
		lockedDlg.ShowAsync();
		return;
	}

	auto weak = get_weak();
	StackPanel panel;
	panel.Spacing(8);

	TextBlock infoTb;
	infoTb.Text(to_hstr("Assign '" + display_name + "' (Ext " + extension + ") to BLF sidecar slot:"));
	infoTb.TextWrapping(TextWrapping::Wrap);

	ComboBox slotBox;
	slotBox.HorizontalAlignment(HorizontalAlignment::Stretch);
	int firstEmpty = -1;
	for (int r = 0; r < m_sidecar.row_count; ++r) {
		for (int c = 0; c < 2; ++c) {
			const auto *k = tsip_winui_cfg::FindKeyAt(m_sidecar, r, c);
			ComboBoxItem item;
			std::string tag = std::to_string(r) + "," + std::to_string(c);
			item.Tag(box_value(to_hstr(tag)));
			if (k) {
				item.Content(box_value(to_hstr("Row " + std::to_string(r + 1) + ", Col " + std::to_string(c + 1) +
				                               " [Occupied: " + k->display_name + " (" + k->extension + ")]")));
			} else {
				item.Content(box_value(to_hstr("Row " + std::to_string(r + 1) + ", Col " + std::to_string(c + 1) + " [Empty]")));
				if (firstEmpty < 0)
					firstEmpty = static_cast<int>(slotBox.Items().Size());
			}
			slotBox.Items().Append(item);
		}
	}
	slotBox.SelectedIndex(firstEmpty >= 0 ? firstEmpty : 0);

	CheckBox confirmOverwriteCheck;
	confirmOverwriteCheck.Content(box_value(L"Confirm overwrite if selected slot is already occupied"));

	panel.Children().Append(infoTb);
	panel.Children().Append(slotBox);
	panel.Children().Append(confirmOverwriteCheck);

	ContentDialog dlg;
	dlg.XamlRoot(RootGrid().XamlRoot());
	dlg.Title(box_value(L"Add Contact to BLF"));
	dlg.Content(panel);
	dlg.PrimaryButtonText(L"Assign Slot");
	dlg.CloseButtonText(L"Cancel");
	dlg.DefaultButton(ContentDialogButton::Primary);

	dlg.PrimaryButtonClick([weak, slotBox, confirmOverwriteCheck, display_name, extension](
	                           ContentDialog const &, ContentDialogButtonClickEventArgs const &args) {
		auto strong = weak.get();
		if (!strong)
			return;
		auto item = slotBox.SelectedItem().try_as<ComboBoxItem>();
		if (!item)
			return;
		std::string tag = to_utf8(unbox_value<hstring>(item.Tag()));
		size_t comma = tag.find(',');
		if (comma == std::string::npos)
			return;
		int r = std::atoi(tag.substr(0, comma).c_str());
		int c = std::atoi(tag.substr(comma + 1).c_str());

		const auto *existing = tsip_winui_cfg::FindKeyAt(strong->m_sidecar, r, c);
		if (existing && !(confirmOverwriteCheck.IsChecked() && confirmOverwriteCheck.IsChecked().Value())) {
			strong->FooterLogText().Text(L"Slot is occupied; check 'Confirm overwrite' to replace it.");
			args.Cancel(true);
			return;
		}

		tsip_winui_cfg::BlfSidecarLayout prev = strong->m_sidecar;
		std::string err;
		if (!tsip_winui_cfg::SetKeyAt(strong->m_sidecar, r, c, extension, display_name,
		                              tsip_winui_cfg::BlfClickAction::Default, err)) {
			strong->FooterLogText().Text(to_hstr(err));
			args.Cancel(true);
			return;
		}
		if (strong->m_sidecar_editing) {
			strong->m_sidecar_draft = strong->m_sidecar;
		}
		strong->SaveSettings();
		strong->RebuildSidecarGrid();

		if (tsip_winui_cfg::SubscriptionSetChanged(prev, strong->m_sidecar) &&
		    strong->m_controller.IsConnectedOrStarting()) {
			strong->ConnectWithCurrentConfig(strong->m_session_password);
		} else {
			strong->FooterLogText().Text(to_hstr("Assigned Ext " + extension + " to BLF Row " + std::to_string(r + 1) + "."));
		}
	});

	dlg.ShowAsync();
}

bool MainWindow::ShowSaveFileDialog(const std::wstring &default_name,
                                      const wchar_t *filter_label,
                                      const wchar_t *filter_ext,
                                      std::wstring &out_path) {
	out_path.clear();
	IFileSaveDialog *pfd = nullptr;
	HRESULT hr = CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pfd));
	if (FAILED(hr) || !pfd)
		return false;

	COMDLG_FILTERSPEC filters[] = {
	    {filter_label, filter_ext},
	    {L"All Files (*.*)", L"*.*"},
	};
	pfd->SetFileTypes(2, filters);
	pfd->SetFileName(default_name.c_str());

	DWORD opts = 0;
	if (SUCCEEDED(pfd->GetOptions(&opts))) {
		pfd->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT | FOS_PATHMUSTEXIST);
	}

	HWND hwnd = nullptr;
	try {
		hwnd = winrt::Microsoft::UI::GetWindowFromWindowId(AppWindow().Id());
	} catch (...) {
	}

	bool ok = false;
	if (SUCCEEDED(pfd->Show(hwnd))) {
		IShellItem *psi = nullptr;
		if (SUCCEEDED(pfd->GetResult(&psi)) && psi) {
			PWSTR pszPath = nullptr;
			if (SUCCEEDED(psi->GetDisplayName(SIGDN_FILESYSPATH, &pszPath)) && pszPath) {
				out_path = pszPath;
				CoTaskMemFree(pszPath);
				ok = !out_path.empty();
			}
			psi->Release();
		}
	}
	pfd->Release();
	return ok;
}

bool MainWindow::ShowOpenFileDialog(const wchar_t *filter_label,
                                      const wchar_t *filter_ext,
                                      std::wstring &out_path) {
	out_path.clear();
	IFileOpenDialog *pfd = nullptr;
	HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pfd));
	if (FAILED(hr) || !pfd)
		return false;

	COMDLG_FILTERSPEC filters[] = {
	    {filter_label, filter_ext},
	    {L"All Files (*.*)", L"*.*"},
	};
	pfd->SetFileTypes(2, filters);

	DWORD opts = 0;
	if (SUCCEEDED(pfd->GetOptions(&opts))) {
		pfd->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST);
	}

	HWND hwnd = nullptr;
	try {
		hwnd = winrt::Microsoft::UI::GetWindowFromWindowId(AppWindow().Id());
	} catch (...) {
	}

	bool ok = false;
	if (SUCCEEDED(pfd->Show(hwnd))) {
		IShellItem *psi = nullptr;
		if (SUCCEEDED(pfd->GetResult(&psi)) && psi) {
			PWSTR pszPath = nullptr;
			if (SUCCEEDED(psi->GetDisplayName(SIGDN_FILESYSPATH, &pszPath)) && pszPath) {
				out_path = pszPath;
				CoTaskMemFree(pszPath);
				ok = !out_path.empty();
			}
			psi->Release();
		}
	}
	pfd->Release();
	return ok;
}

void MainWindow::OnExportContactsCsvClick(IInspectable const &, RoutedEventArgs const &) {
	std::wstring outPath;
	if (!ShowSaveFileDialog(L"tsip_contacts.csv", L"CSV Contacts (*.csv)", L"*.csv", outPath))
		return;
	std::string csv = tsip_winui_dir::ExportContactsCsv(m_phonebook.Contacts());
	std::string err;
	if (tsip_win32::WindowsCredentialStore::WriteFileAtomic(std::filesystem::path(outPath), csv, &err)) {
		FooterLogText().Text(to_hstr("Exported " + std::to_string(m_phonebook.Contacts().size()) + " contacts to CSV."));
	} else {
		FooterLogText().Text(to_hstr("CSV export failed: " + err));
	}
}

void MainWindow::OnImportContactsCsvClick(IInspectable const &, RoutedEventArgs const &) {
	std::wstring inPath;
	if (!ShowOpenFileDialog(L"CSV Contacts (*.csv)", L"*.csv", inPath))
		return;
	std::ifstream ifs(std::filesystem::path(inPath), std::ios::binary);
	if (!ifs) {
		FooterLogText().Text(L"Unable to open selected CSV file.");
		return;
	}
	std::ostringstream oss;
	oss << ifs.rdbuf();
	auto preview = tsip_winui_dir::PreviewContactsCsvImport(oss.str(), m_phonebook.Contacts());
	if (!preview.ok) {
		ContentDialog errDlg;
		errDlg.XamlRoot(RootGrid().XamlRoot());
		errDlg.Title(box_value(L"CSV Import Error"));
		errDlg.Content(box_value(to_hstr(preview.error)));
		errDlg.CloseButtonText(L"OK");
		errDlg.ShowAsync();
		return;
	}
	OpenCsvImportPreviewDialog(preview, to_utf8(hstring(inPath)));
}

void MainWindow::OpenCsvImportPreviewDialog(const tsip_winui_dir::CsvImportPreview &preview,
                                            const std::string &source_path) {
	auto weak = get_weak();
	StackPanel panel;
	panel.Spacing(8);

	std::ostringstream summary;
	summary << "File: " << source_path << "\n"
	        << "Valid contacts parsed: " << preview.imported_count << "\n"
	        << "Potential duplicates: " << preview.duplicate_count << "\n"
	        << "Blank rows skipped: " << preview.skipped_count << "\n"
	        << "Invalid rows: " << preview.invalid_count;
	TextBlock summaryTb;
	summaryTb.Text(to_hstr(summary.str()));
	summaryTb.TextWrapping(TextWrapping::Wrap);

	ComboBox dupBox;
	dupBox.Header(box_value(L"Duplicate Handling"));
	dupBox.HorizontalAlignment(HorizontalAlignment::Stretch);
	dupBox.Items().Append(box_value(L"Skip duplicates"));
	dupBox.Items().Append(box_value(L"Update existing contacts"));
	dupBox.Items().Append(box_value(L"Keep both"));
	dupBox.SelectedIndex(0);

	panel.Children().Append(summaryTb);
	panel.Children().Append(dupBox);

	ContentDialog dlg;
	dlg.XamlRoot(RootGrid().XamlRoot());
	dlg.Title(box_value(L"CSV Import Preview"));
	dlg.Content(panel);
	dlg.PrimaryButtonText(L"Import Contacts");
	dlg.CloseButtonText(L"Cancel");
	dlg.DefaultButton(ContentDialogButton::Primary);

	dlg.PrimaryButtonClick([weak, preview, dupBox](ContentDialog const &, ContentDialogButtonClickEventArgs const &) {
		auto strong = weak.get();
		if (!strong)
			return;
		int idx = dupBox.SelectedIndex();
		tsip_winui_dir::CsvDuplicatePolicy pol =
		    (idx == 1) ? tsip_winui_dir::CsvDuplicatePolicy::Update
		               : ((idx == 2) ? tsip_winui_dir::CsvDuplicatePolicy::KeepBoth
		                             : tsip_winui_dir::CsvDuplicatePolicy::Skip);
		auto res = tsip_winui_dir::ApplyContactsCsvImport(strong->m_phonebook, preview, pol);
		strong->EnqueueSavePhonebook();
		strong->RebuildContactsList();
		strong->RebuildHistoryList();
		strong->FooterLogText().Text(to_hstr(
		    "CSV import complete: " + std::to_string(res.added) + " added, " +
		    std::to_string(res.updated) + " updated, " +
		    std::to_string(res.skipped) + " skipped."));
	});

	dlg.ShowAsync();
}

} // namespace winrt::tsip_winui::implementation
