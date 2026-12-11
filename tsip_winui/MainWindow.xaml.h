#pragma once
#include "MainWindow.g.h"
#include "MainWindow.xaml.g.h"
#include "SipCoreController.h"
#include "WindowsAudioManager.h"

#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace winrt::tsip_winui::implementation {

struct BlfEntry {
	std::string extension;
	std::string name;
	tsip_blf_state_t state{TSIP_BLF_OFFLINE};
	std::string remote_text;
	winrt::Microsoft::UI::Xaml::Controls::Button button{nullptr};
	winrt::Microsoft::UI::Xaml::Controls::Border accent_bar{nullptr};
	winrt::Microsoft::UI::Xaml::Shapes::Ellipse dot{nullptr};
	winrt::Microsoft::UI::Xaml::Controls::TextBlock sub_text{nullptr};
};

struct ActiveCallInfo {
	uint32_t uid{0};
	tsip_call_state_t state{TSIP_CALL_CLOSED};
	std::string peer;
	std::string peer_display;
	bool held{false};
	bool muted{false};
	bool has_connected{false};
	std::chrono::steady_clock::time_point established_at{};
};

struct MainWindow : MainWindowT<MainWindow> {
	MainWindow();
	~MainWindow();

	void ApplyThemeOverride(int mode);

	void OnReconnectClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnRetryAudioClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnThemeToggleClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnSettingsClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnDialBoxKeyDown(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::Input::KeyRoutedEventArgs const &);
	void OnBackspaceClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnClearDialClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnDigitClick(winrt::Windows::Foundation::IInspectable const &sender, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnCallClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnHangupClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnAnswerClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnDeclineClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnMuteClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnHoldClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnTransferClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnSwitchCallClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnCompleteTransferClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnBlfFilterChanged(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::Controls::TextChangedEventArgs const &);
	void OnBlfClickModeChanged(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const &);
	void OnCopyLogClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnClearLogClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnVerboseSipTraceClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);

private:
	void HandleCoreEvent(const tsip_event_t &ev);
	void OnAudioDeviceChanged(const tsip_win32::AudioDeviceChange &chg);
	void RefreshAudioInventory(bool applyToActiveCore, bool logChanges);
	void EvaluateAudioHealth();
	void ResolveEffectiveAudioConfig(std::string &src_mod, std::string &src_dev,
	                                 std::string &play_mod, std::string &play_dev) const;

	void RebuildBlfGrid();
	void UpdateBlfVisual(size_t index);
	void ResetAllBlfStates(tsip_blf_state_t state);
	void UpdateCallControls();
	void UpdateCallTimerDisplay();
	void AppendDiagLog(const std::string &line);
	void ConnectWithCurrentConfig(const std::string &password);
	void DisconnectCore();
	void LoadSettings();
	void SaveSettings();
	void ApplyThemeMode();
	void UpdateTitleBarColors();
	void FlashWindowIfInactive();

	SipCoreController m_controller;
	tsip_win32::WindowsAudioManager m_audio_mgr;
	tsip_win32::AudioInventory m_audio_inv;
	std::shared_ptr<std::atomic<bool>> m_ui_alive{std::make_shared<std::atomic<bool>>(true)};
	winrt::Microsoft::UI::Xaml::DispatcherTimer m_call_timer{nullptr};
	uint32_t m_diag_tick_counter{0};

	std::string m_server;
	int m_port{5060};
	tsip_transport_t m_transport{TSIP_TRANSPORT_UDP};
	std::string m_proxy;
	std::string m_user;
	std::string m_auth_user;
	std::string m_display_name;
	std::string m_session_password;
	std::string m_mic_id;
	std::string m_mic_name;
	std::string m_speaker_id;
	std::string m_speaker_name;
	bool m_receive_only_mode{false};
	bool m_verbose_sip_trace{false};
	std::string m_runtime_mic_error;
	std::string m_runtime_speaker_error;

	int m_theme_mode{0};     // 0=Auto, 1=Light, 2=Dark
	int m_blf_click_mode{0}; // 0=Blind Transfer, 1=Attended Consult
	bool m_is_registered{false};
	bool m_initializing{true};

	std::vector<BlfEntry> m_blfs;
	std::map<uint32_t, ActiveCallInfo> m_calls;
	uint32_t m_current_call_uid{0};
};

} // namespace winrt::tsip_winui::implementation

namespace winrt::tsip_winui::factory_implementation {

struct MainWindow : MainWindowT<MainWindow, implementation::MainWindow> {
};

} // namespace winrt::tsip_winui::factory_implementation
