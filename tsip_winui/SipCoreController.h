#pragma once

#include "tsip_core.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <winrt/Microsoft.UI.Dispatching.h>

namespace winrt::tsip_winui::implementation {

struct SipAccountConfig {
	std::string server;
	int port{5060};
	tsip_transport_t transport{TSIP_TRANSPORT_UDP};
	tsip_media_enc_t media_enc{TSIP_MEDIA_ENC_NONE};
	std::string tls_ca_file;
	std::string proxy;
	std::string user;
	std::string auth_user;
	std::string display_name;
	std::string audio_src_mod{"wasapi"};
	std::string audio_src_dev{"default"};
	std::string audio_play_mod{"wasapi"};
	std::string audio_play_dev{"default"};
	bool log_sip{false};
	int reg_expires{60};
	bool mwi_enabled{true};
	std::string mwi_mailbox;
	int speaker_volume{100};
};

struct BlfTargetConfig {
	std::string extension;
	std::string name;
	int expires{60};
};

class SipCoreController {
public:
	using EventHandler = std::function<void(const tsip_event_t &)>;

	SipCoreController();
	~SipCoreController();

	SipCoreController(const SipCoreController &) = delete;
	SipCoreController &operator=(const SipCoreController &) = delete;

	void Initialize(winrt::Microsoft::UI::Dispatching::DispatcherQueue const &dispatcher, EventHandler handler);
	void Shutdown();

	void ConnectAsync(const SipAccountConfig &acc,
	                  const std::vector<BlfTargetConfig> &blfs,
	                  const std::string &password);
	void DisconnectAsync();
	bool IsConnectedOrStarting() const;

	int Register(int account_id = 0);
	int Unregister(int account_id = 0);
	int ResetTransport();

	int Dial(int account_id, const std::string &target, uint32_t &outUid);
	int Answer(uint32_t call_uid);
	int Hangup(uint32_t call_uid, int sip_code = 0, const char *reason = nullptr);
	int SetHold(uint32_t call_uid, bool hold);
	int SetMute(uint32_t call_uid, bool muted);
	int TransferBlind(uint32_t call_uid, const std::string &target);
	int TransferAttended(uint32_t call_uid, uint32_t replace_call_uid);
	int SendDtmf(uint32_t call_uid, char digit);
	int SetAudioDevices(const std::string &src_mod, const std::string &src_dev,
	                    const std::string &play_mod, const std::string &play_dev);
	int SetSipTrace(bool enabled);
	int SetMwiConfig(int account_id, bool enabled, const std::string &mailbox_uri);
	int SetSpeakerVolume(int percent);
	int RequestCallDiagnostics(uint32_t call_uid);

	void LogFileAsync(const std::string &line);

private:
	struct EventSink;
	struct CallbackContext;

	static void OnCoreEventStatic(const tsip_event_t *ev, void *user_data);

	void EnsureLifecycleThread();
	void LifecycleLoop();
	void StopAndDestroyCurrentCore();
	void LogLoop();

	winrt::Microsoft::UI::Dispatching::DispatcherQueue m_dispatcher{nullptr};
	EventHandler m_handler;
	std::shared_ptr<std::atomic<bool>> m_alive;
	std::atomic<uint64_t> m_generation{0};
	std::atomic<bool> m_active_or_starting{false};

	mutable std::mutex m_core_mutex;
	tsip_core_t *m_core{nullptr};
	std::shared_ptr<EventSink> m_active_sink;
	std::unique_ptr<CallbackContext> m_active_ctx;

	std::mutex m_task_mutex;
	std::condition_variable m_task_cv;
	std::deque<std::function<void()>> m_tasks;
	bool m_stop_lifecycle{false};
	std::thread m_lifecycle_thread;

	std::mutex m_log_mutex;
	std::condition_variable m_log_cv;
	std::deque<std::string> m_log_queue;
	bool m_stop_log{false};
	std::thread m_log_thread;
};

} // namespace winrt::tsip_winui::implementation
