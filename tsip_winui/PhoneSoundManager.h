#pragma once

#include "PhoneSoundLogic.h"

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace tsip_win32 {

class PhoneSoundManager {
public:
	using LogCallback = std::function<void(const std::string &)>;

	PhoneSoundManager() = default;
	~PhoneSoundManager();

	PhoneSoundManager(const PhoneSoundManager &) = delete;
	PhoneSoundManager &operator=(const PhoneSoundManager &) = delete;

	void Start(LogCallback log_cb);
	void Shutdown();

	void SetDevices(const std::string &ringtone_device_id, const std::string &call_speaker_device_id);
	void SetContinuousState(ContinuousSoundMode mode, int ringtone_volume, bool is_test_ringtone);
	void PlayKeypadTone(char digit);
	void PlayVoicemailAlert(int volume_percent);
	void NotifyAudioDeviceChanged();
	void SetRingbackProfile(const RingbackProfile &profile);

	bool IsRunning() const;

private:
	void WorkerLoop();
	void WakeWorker();
	void EmitLog(const std::string &msg);

	mutable std::mutex m_mutex;
	LogCallback m_log_cb;

	std::string m_ringtone_device_id;
	std::string m_call_speaker_device_id;
	ContinuousSoundMode m_continuous_mode{ContinuousSoundMode::None};
	int m_ringtone_volume{80};
	bool m_is_test_ringtone{false};
	bool m_devices_dirty{false};
	RingbackProfile m_ringback_profile{};
	bool m_profile_dirty{false};

	char m_pending_keypad_digit{'\0'};
	uint64_t m_keypad_seq{0};
	uint64_t m_voicemail_alert_seq{0};
	int m_voicemail_alert_vol{80};

	std::atomic<bool> m_running{false};
	std::atomic<bool> m_stop_requested{false};
	void *m_wake_event{nullptr};
	std::thread m_worker;
};

} // namespace tsip_win32
