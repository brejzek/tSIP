#pragma once
#include "MainWindow.g.h"
#include "MainWindow.xaml.g.h"
#include "SipCoreController.h"
#include "WindowsAudioManager.h"
#include "PhoneSoundLogic.h"
#include "PhoneSoundManager.h"
#include "WindowsNotificationManager.h"
#include "BlfSidecarModel.h"
#include "ConfigExportImport.h"
#include "WindowsCredentialStore.h"
#include "WindowsTrayManager.h"
#include "AudioRecoveryHelper.h"
#include "ReconnectPolicy.h"
#include "NetworkMonitor.h"
#include "ContactMatching.h"
#include "PhonebookModel.h"
#include "CompanyDirectoryModel.h"
#include "DialerDtmfLogic.h"
#include "CallHistoryModel.h"
#include "resource.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace winrt::tsip_winui::implementation {

struct BlfRuntimeState {
	tsip_blf_state_t state{TSIP_BLF_OFFLINE};
	std::string remote_text;
};

struct SidecarTileRefs {
	std::string key_id;
	std::string norm_ext;
	winrt::Microsoft::UI::Xaml::Controls::Border accent_bar{nullptr};
	winrt::Microsoft::UI::Xaml::Shapes::Ellipse dot{nullptr};
	winrt::Microsoft::UI::Xaml::Controls::TextBlock sub_text{nullptr};
};

struct SidecarSlotHit {
	int row{0};
	int col{0};
	std::string key_id;
	winrt::Microsoft::UI::Xaml::Controls::Border border{nullptr};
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
	void HideToTray();
	void RestoreFromTray();
	void RequestFullExit();
	bool ShouldStartMinimizedToTray() const { return m_start_minimized_to_tray; }

	void OnReconnectClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnRetryAudioClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnThemeToggleClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnSettingsClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnRootPreviewKeyDown(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::Input::KeyRoutedEventArgs const &);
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
	void OnBlfDensityChanged(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const &);
	void OnSidecarLockToggleClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnSidecarAddRowClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnSidecarRemoveRowClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnSidecarSaveClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnSidecarCancelClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnVoicemailClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnCallVolumeChanged(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::Controls::Primitives::RangeBaseValueChangedEventArgs const &);
	void OnContactsToggleClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnHistoryToggleClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnWorkspaceContactsTabClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnWorkspaceHistoryTabClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnWorkspaceCloseClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnContactsSearchChanged(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::Controls::TextChangedEventArgs const &);
	void OnContactsSourceFilterChanged(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const &);
	void OnRefreshCompanyContactsClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnAddContactClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnImportContactsCsvClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnExportContactsCsvClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);
	void OnHistorySearchChanged(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::Controls::TextChangedEventArgs const &);
	void OnHistoryFilterChanged(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const &);
	void OnClearHistoryClick(winrt::Windows::Foundation::IInspectable const &, winrt::Microsoft::UI::Xaml::RoutedEventArgs const &);

private:
	void HandleCoreEvent(const tsip_event_t &ev);
	void OnAudioDeviceChanged(const tsip_win32::AudioDeviceChange &chg);
	void RefreshAudioInventory(bool applyToActiveCore, bool logChanges);
	void EvaluateAudioHealth();
	void ResolveEffectiveAudioConfig(std::string &src_mod, std::string &src_dev,
	                                 std::string &play_mod, std::string &play_dev) const;
	void LoadSavedPasswordForCurrentAccount();
	void OnNetworkChanged();
	void OnSystemResume();
	void ScheduleReconnectIfNeeded(int sip_code);

	tsip_winui_cfg::BlfSidecarLayout &ActiveSidecarLayout();
	void UpdateSidecarChrome();
	void UpdateResponsiveLayout(double windowWidth);
	void SetWorkspaceExpanded(bool expanded);
	void SetWorkspaceTab(int tab);
	void UpdateWorkspaceTabChrome();
	void RebuildContactsList();
	void RebuildHistoryList();
	void UpdateMissedBadge();
	void DialFromDirectory(const std::string &target, const std::string &label);
	void CopyTextToClipboard(const std::string &text, const std::string &statusMsg);
	void OpenContactEditorDialog(const std::string &edit_contact_id,
	                             const std::string &prefill_name = "",
	                             const std::string &prefill_number = "");
	void OpenDeleteContactConfirmDialog(const std::string &contact_id);
	void OpenAddToBlfDialog(const std::string &display_name, const std::string &extension);
	void OpenCsvImportPreviewDialog(const tsip_winui_dir::CsvImportPreview &preview, const std::string &source_path);
	void EnqueueSavePhonebook();
	void EnqueueSaveHistory();
	void StartDirectoryWriter();
	void StopDirectoryWriter();
	void DirectoryWriterLoop();
	bool ShowSaveFileDialog(const std::wstring &default_name, const wchar_t *filter_label, const wchar_t *filter_ext, std::wstring &out_path);
	bool ShowOpenFileDialog(const wchar_t *filter_label, const wchar_t *filter_ext, std::wstring &out_path);
	void RebuildSidecarGrid();
	void ScheduleSidecarRebuild();
	void ResetPointerDragVisuals();
	bool HitTestSidecarSlot(winrt::Windows::Foundation::Point ptInGrid, int &out_row, int &out_col);
	void UpdateDragHoverHighlight(int hover_row, int hover_col);
	void UpdateSidecarTileVisual(const SidecarTileRefs &tile);
	void UpdateSidecarVisualsForExtension(const std::string &norm_ext);
	void ResetAllBlfStates(tsip_blf_state_t state);
	void ExecuteBlfKeyAction(const tsip_winui_cfg::BlfSidecarKey &key);
	void OpenEditKeyDialog(int row, int col);
	bool ShowSaveJsonFileDialog(const std::wstring &default_name, std::wstring &out_path);
	bool ShowOpenJsonFileDialog(std::wstring &out_path);
	void ShowImportConfirmationDialog(const tsip_winui_cfg::ConfigImportResult &parsed,
	                                  bool is_full_config,
	                                  const std::string &source_path);
	void UpdateCallControls();
	void UpdateCallTimerDisplay();
	bool HasEstablishedActiveCall() const;
	bool SendInCallDtmf(char digit);
	void UpdateVoicemailUi();
	void RefreshCompanyDirectoryAsync(bool user_initiated);
	void SetVerboseSipTrace(bool enabled);
	std::string BuildSanitizedDiagnosticsText() const;
	void OpenDiagnosticExportDialog();
	void OpenLogFolder();
	void AppendDiagLog(const std::string &line);
	void ConnectWithCurrentConfig(const std::string &password);
	void DisconnectCore();
	void LoadSettings();
	void SaveSettings();
	void ApplyThemeMode();
	void UpdateTitleBarColors();
	void FlashWindowIfInactive();
	void SyncSoundState();
	void BringWindowToForeground();
	bool IsWindowForeground() const;
	static uint64_t NowMs();

	SipCoreController m_controller;
	tsip_win32::WindowsAudioManager m_audio_mgr;
	tsip_win32::AudioInventory m_audio_inv;
	tsip_win32::PhoneSoundControllerLogic m_sound_logic;
	tsip_win32::PhoneSoundManager m_sound_mgr;
	WindowsNotificationManager m_notif_mgr;
	std::shared_ptr<std::atomic<bool>> m_ui_alive{std::make_shared<std::atomic<bool>>(true)};
	winrt::Microsoft::UI::Xaml::DispatcherTimer m_call_timer{nullptr};
	winrt::Microsoft::UI::Xaml::DispatcherTimer m_early_media_timer{nullptr};
	uint32_t m_diag_tick_counter{0};

	std::string m_server;
	int m_port{5060};
	tsip_transport_t m_transport{TSIP_TRANSPORT_UDP};
	tsip_media_enc_t m_media_enc{TSIP_MEDIA_ENC_NONE};
	std::string m_tls_ca_file;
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
	bool m_audio_fallback_to_default{true};
	std::string m_last_audio_alert_key;
	bool m_verbose_sip_trace{false};
	bool m_ringtone_enabled{true};
	int m_ringtone_volume{80};
	int m_call_volume{100};
	std::string m_ringtone_device_id;
	std::string m_ringtone_device_name;
	bool m_keypad_sounds_enabled{true};
	bool m_ringback_enabled{true};
	bool m_desktop_notifications_enabled{true};
	std::string m_voicemail_dial{"*97"};
	bool m_mwi_enabled{true};
	std::string m_mwi_mailbox;
	bool m_mwi_notify_enabled{true};
	bool m_mwi_supported{false};
	int m_mwi_new{0};
	int m_mwi_old{0};
	std::string m_mwi_status_text{"Not subscribed"};
	tsip_win32::MwiNotificationTracker m_mwi_tracker;
	std::string m_runtime_mic_error;
	std::string m_runtime_speaker_error;
	std::deque<std::string> m_diag_lines;
	std::string m_last_reg_summary{"Not Registered"};
	std::string m_last_rtp_summary{"No active media"};
	winrt::Microsoft::UI::Xaml::DispatcherTimer m_diag_auto_off_timer{nullptr};

	std::string m_company_csv_path;
	int m_company_refresh_min{5};
	tsip_winui_dir::CompanyDirectoryStore m_company_dir;
	tsip_winui_dir::ContactSourceFilter m_contacts_source_filter{tsip_winui_dir::ContactSourceFilter::All};
	std::atomic<bool> m_company_refresh_inflight{false};
	winrt::Microsoft::UI::Xaml::DispatcherTimer m_company_refresh_timer{nullptr};
	tsip_win32::WindowsTrayManager m_tray_mgr;
	bool m_close_to_tray{true};
	bool m_start_minimized_to_tray{false};
	bool m_launch_at_signin{false};
	bool m_force_exit{false};

	int m_theme_mode{0};     // 0=Auto, 1=Light, 2=Dark
	int m_blf_click_mode{0}; // 0=Blind Transfer, 1=Attended Consult
	bool m_is_registered{false};
	bool m_initializing{true};
	bool m_workspace_expanded{false};
	double m_last_window_width{1080.0};
	int m_workspace_tab{0}; // 0=Contacts, 1=History
	uint64_t m_session_epoch{0};
	tsip_winui_dir::PhonebookStore m_phonebook;
	tsip_winui_dir::CallHistoryStore m_history;
	std::set<uint32_t> m_recorded_call_uids;
	std::string m_highlight_contact_id;
	std::mutex m_dir_io_mutex;
	std::condition_variable m_dir_io_cv;
	bool m_dir_io_stop{false};
	bool m_dir_save_phonebook{false};
	bool m_dir_save_history{false};
	std::string m_dir_phonebook_json;
	std::string m_dir_history_json;
	std::thread m_dir_io_thread;

	tsip_winui_cfg::BlfSidecarLayout m_sidecar;
	tsip_winui_cfg::BlfSidecarLayout m_sidecar_draft;
	bool m_sidecar_editing{false};
	std::string m_drag_key_id;
	int m_drag_src_row{-1};
	int m_drag_src_col{-1};
	bool m_drag_pointer_down{false};
	bool m_drag_active{false};
	winrt::Windows::Foundation::Point m_drag_start_pt{0.0f, 0.0f};
	int m_drag_hover_row{-1};
	int m_drag_hover_col{-1};
	std::chrono::steady_clock::time_point m_last_drag_end{};
	std::vector<SidecarSlotHit> m_sidecar_edit_slots;
	std::map<std::string, BlfRuntimeState> m_blf_states;
	std::vector<std::string> m_subscribed_extensions;
	std::vector<SidecarTileRefs> m_sidecar_tiles;
	std::map<uint32_t, ActiveCallInfo> m_calls;
	std::map<uint32_t, std::string> m_call_dialed_targets;
	uint32_t m_current_call_uid{0};
	tsip_winui_net::ReconnectPolicy m_reconnect_policy;
	tsip_win32::NetworkMonitor m_net_monitor;
	winrt::Microsoft::UI::Xaml::DispatcherTimer m_reconnect_timer{nullptr};
	winrt::Microsoft::UI::Xaml::DispatcherTimer m_audio_debounce_timer{nullptr};
	winrt::Microsoft::UI::Xaml::DispatcherTimer m_net_debounce_timer{nullptr};
	std::chrono::steady_clock::time_point m_last_dial_time{};
	std::string m_last_dial_target;
	std::vector<std::string> m_startup_sec_warnings;
};

} // namespace winrt::tsip_winui::implementation

namespace winrt::tsip_winui::factory_implementation {

struct MainWindow : MainWindowT<MainWindow, implementation::MainWindow> {
};

} // namespace winrt::tsip_winui::factory_implementation
