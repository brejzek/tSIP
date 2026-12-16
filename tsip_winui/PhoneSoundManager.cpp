#include "PhoneSoundManager.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <audioclient.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>

#include <algorithm>
#include <cstring>
#include <vector>

namespace tsip_win32 {

namespace {

std::wstring utf8_to_wide(const std::string &s) {
	if (s.empty())
		return {};
	int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
	if (len <= 0)
		return {};
	std::wstring out(static_cast<size_t>(len), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
	return out;
}

enum class SampleEncoding {
	Unsupported = 0,
	Float32 = 1,
	Pcm16 = 2
};

SampleEncoding DetectSampleEncoding(const WAVEFORMATEX *fmt) {
	if (!fmt)
		return SampleEncoding::Unsupported;
	if (fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT && fmt->wBitsPerSample == 32) {
		return SampleEncoding::Float32;
	}
	if (fmt->wFormatTag == WAVE_FORMAT_PCM && fmt->wBitsPerSample == 16) {
		return SampleEncoding::Pcm16;
	}
	if (fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
	    fmt->cbSize >= (sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX))) {
		const auto *ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE *>(fmt);
		if (IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) && fmt->wBitsPerSample == 32) {
			return SampleEncoding::Float32;
		}
		if (IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_PCM) && fmt->wBitsPerSample == 16) {
			return SampleEncoding::Pcm16;
		}
	}
	return SampleEncoding::Unsupported;
}

struct WasapiRenderStream {
	IMMDevice *device{nullptr};
	IAudioClient *client{nullptr};
	IAudioRenderClient *render{nullptr};
	WAVEFORMATEX *mix_fmt{nullptr};
	UINT32 buffer_frames{0};
	SampleEncoding encoding{SampleEncoding::Unsupported};
	std::string opened_device_id;
	bool is_ringtone_route{false};

	bool IsOpen() const {
		return client != nullptr && render != nullptr && mix_fmt != nullptr;
	}

	void Close() {
		if (client) {
			client->Stop();
		}
		if (render) {
			render->Release();
			render = nullptr;
		}
		if (client) {
			client->Release();
			client = nullptr;
		}
		if (mix_fmt) {
			CoTaskMemFree(mix_fmt);
			mix_fmt = nullptr;
		}
		if (device) {
			device->Release();
			device = nullptr;
		}
		buffer_frames = 0;
		encoding = SampleEncoding::Unsupported;
		opened_device_id.clear();
		is_ringtone_route = false;
	}
};

HRESULT OpenRenderStream(IMMDeviceEnumerator *enumerator,
                         const std::string &preferred_id,
                         bool is_ringtone_route,
                         WasapiRenderStream &stream,
                         bool &used_fallback_default) {
	stream.Close();
	used_fallback_default = false;
	if (!enumerator)
		return E_POINTER;

	IMMDevice *dev = nullptr;
	HRESULT hr = E_FAIL;

	if (!preferred_id.empty()) {
		std::wstring wid = utf8_to_wide(preferred_id);
		if (!wid.empty()) {
			hr = enumerator->GetDevice(wid.c_str(), &dev);
			if (SUCCEEDED(hr) && dev) {
				DWORD state = 0;
				if (FAILED(dev->GetState(&state)) || state != DEVICE_STATE_ACTIVE) {
					dev->Release();
					dev = nullptr;
					hr = E_NOTFOUND;
				}
			}
		}
		if (!dev) {
			used_fallback_default = true;
		}
	}

	if (!dev) {
		const ERole primary_role = is_ringtone_route ? eMultimedia : eCommunications;
		const ERole secondary_role = is_ringtone_route ? eCommunications : eMultimedia;
		hr = enumerator->GetDefaultAudioEndpoint(eRender, primary_role, &dev);
		if (FAILED(hr) || !dev) {
			hr = enumerator->GetDefaultAudioEndpoint(eRender, secondary_role, &dev);
		}
	}
	if (FAILED(hr) || !dev) {
		return FAILED(hr) ? hr : E_NOTFOUND;
	}

	IAudioClient *client = nullptr;
	hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void **>(&client));
	if (FAILED(hr) || !client) {
		dev->Release();
		return FAILED(hr) ? hr : E_FAIL;
	}

	WAVEFORMATEX *mix_fmt = nullptr;
	hr = client->GetMixFormat(&mix_fmt);
	if (FAILED(hr) || !mix_fmt) {
		client->Release();
		dev->Release();
		return FAILED(hr) ? hr : E_FAIL;
	}

	SampleEncoding enc = DetectSampleEncoding(mix_fmt);
	if (enc == SampleEncoding::Unsupported) {
		CoTaskMemFree(mix_fmt);
		client->Release();
		dev->Release();
		return AUDCLNT_E_UNSUPPORTED_FORMAT;
	}

	const REFERENCE_TIME hnsBufferDuration = 1000000; // 100 ms shared-mode buffer
	hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, hnsBufferDuration, 0, mix_fmt, nullptr);
	if (FAILED(hr)) {
		CoTaskMemFree(mix_fmt);
		client->Release();
		dev->Release();
		return hr;
	}

	UINT32 buf_frames = 0;
	hr = client->GetBufferSize(&buf_frames);
	if (FAILED(hr) || buf_frames == 0) {
		CoTaskMemFree(mix_fmt);
		client->Release();
		dev->Release();
		return FAILED(hr) ? hr : E_FAIL;
	}

	IAudioRenderClient *render = nullptr;
	hr = client->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void **>(&render));
	if (FAILED(hr) || !render) {
		CoTaskMemFree(mix_fmt);
		client->Release();
		dev->Release();
		return FAILED(hr) ? hr : E_FAIL;
	}

	hr = client->Start();
	if (FAILED(hr)) {
		render->Release();
		CoTaskMemFree(mix_fmt);
		client->Release();
		dev->Release();
		return hr;
	}

	stream.device = dev;
	stream.client = client;
	stream.render = render;
	stream.mix_fmt = mix_fmt;
	stream.buffer_frames = buf_frames;
	stream.encoding = enc;
	stream.opened_device_id = preferred_id;
	stream.is_ringtone_route = is_ringtone_route;
	return S_OK;
}

void WriteMonoToWasapiBuffer(const float *mono,
                             UINT32 frames,
                             const WAVEFORMATEX *fmt,
                             SampleEncoding enc,
                             BYTE *dst) {
	const WORD channels = std::max<WORD>(1, fmt->nChannels);
	if (enc == SampleEncoding::Float32) {
		auto *out = reinterpret_cast<float *>(dst);
		for (UINT32 i = 0; i < frames; ++i) {
			const float s = mono[i];
			for (WORD ch = 0; ch < channels; ++ch) {
				out[i * channels + ch] = s;
			}
		}
	} else if (enc == SampleEncoding::Pcm16) {
		auto *out = reinterpret_cast<int16_t *>(dst);
		for (UINT32 i = 0; i < frames; ++i) {
			const float clamped = std::max(-1.0f, std::min(1.0f, mono[i]));
			const int16_t s = static_cast<int16_t>(clamped * 32767.0f);
			for (WORD ch = 0; ch < channels; ++ch) {
				out[i * channels + ch] = s;
			}
		}
	}
}

} // namespace

PhoneSoundManager::~PhoneSoundManager() {
	Shutdown();
}

void PhoneSoundManager::Start(LogCallback log_cb) {
	if (m_running.load(std::memory_order_acquire))
		return;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_log_cb = std::move(log_cb);
	}
	m_stop_requested.store(false, std::memory_order_release);
	if (!m_wake_event) {
		m_wake_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	}
	m_running.store(true, std::memory_order_release);
	m_worker = std::thread(&PhoneSoundManager::WorkerLoop, this);
}

void PhoneSoundManager::Shutdown() {
	m_stop_requested.store(true, std::memory_order_release);
	WakeWorker();
	if (m_worker.joinable()) {
		m_worker.join();
	}
	m_running.store(false, std::memory_order_release);
	if (m_wake_event) {
		CloseHandle(static_cast<HANDLE>(m_wake_event));
		m_wake_event = nullptr;
	}
	std::lock_guard<std::mutex> lock(m_mutex);
	m_log_cb = nullptr;
}

void PhoneSoundManager::SetDevices(const std::string &ringtone_device_id, const std::string &call_speaker_device_id) {
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (m_ringtone_device_id != ringtone_device_id || m_call_speaker_device_id != call_speaker_device_id) {
			m_ringtone_device_id = ringtone_device_id;
			m_call_speaker_device_id = call_speaker_device_id;
			m_devices_dirty = true;
		}
	}
	WakeWorker();
}

void PhoneSoundManager::SetContinuousState(ContinuousSoundMode mode, int ringtone_volume, bool is_test_ringtone) {
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_continuous_mode = mode;
		m_ringtone_volume = ClampVolumePercent(ringtone_volume);
		m_is_test_ringtone = is_test_ringtone;
	}
	WakeWorker();
}

void PhoneSoundManager::PlayKeypadTone(char digit) {
	DtmfFreqPair unused{};
	if (!LookupDtmfFrequencies(digit, unused))
		return;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_pending_keypad_digit = digit;
		++m_keypad_seq;
	}
	WakeWorker();
}

void PhoneSoundManager::PlayVoicemailAlert(int volume_percent) {
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_voicemail_alert_vol = ClampVolumePercent(volume_percent);
		++m_voicemail_alert_seq;
	}
	WakeWorker();
}

void PhoneSoundManager::NotifyAudioDeviceChanged() {
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_devices_dirty = true;
	}
	WakeWorker();
}

void PhoneSoundManager::SetRingbackProfile(const RingbackProfile &profile) {
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_ringback_profile = profile;
		m_profile_dirty = true;
	}
	WakeWorker();
}

bool PhoneSoundManager::IsRunning() const {
	return m_running.load(std::memory_order_acquire);
}

void PhoneSoundManager::WakeWorker() {
	if (m_wake_event) {
		SetEvent(static_cast<HANDLE>(m_wake_event));
	}
}

void PhoneSoundManager::EmitLog(const std::string &msg) {
	LogCallback cb;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		cb = m_log_cb;
	}
	if (cb) {
		cb(msg);
	}
}

void PhoneSoundManager::WorkerLoop() {
	HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	const bool co_inited = SUCCEEDED(hrCo);

	IMMDeviceEnumerator *enumerator = nullptr;
	HRESULT hrEnum = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
	                                  __uuidof(IMMDeviceEnumerator), reinterpret_cast<void **>(&enumerator));
	if (FAILED(hrEnum)) {
		EmitLog("[SOUND] MMDeviceEnumerator initialization failed (hr=" + std::to_string(hrEnum) + ")");
	}

	WasapiRenderStream stream;
	PhoneToneSynthesizer synth;
	std::vector<float> mono_buf;

	ContinuousSoundMode last_mode = ContinuousSoundMode::None;
	uint64_t handled_keypad_seq = 0;
	char active_keypad_digit = '\0';
	uint32_t keypad_pos_frames = 0;
	uint32_t keypad_total_frames = 0;
	uint64_t handled_vm_seq = 0;
	bool active_vm_alert = false;
	int active_vm_vol = 80;
	uint32_t vm_pos_frames = 0;
	uint32_t vm_total_frames = 0;
	bool open_error_logged = false;

	while (!m_stop_requested.load(std::memory_order_acquire)) {
		ContinuousSoundMode mode = ContinuousSoundMode::None;
		int ringtone_vol = 80;
		bool is_test = false;
		std::string ringtone_dev;
		std::string speaker_dev;
		bool devices_dirty = false;
		char new_keypad_digit = '\0';
		uint64_t new_keypad_seq = 0;
		uint64_t new_vm_seq = 0;
		int new_vm_vol = 80;
		bool profile_dirty = false;
		RingbackProfile profile{};

		{
			std::lock_guard<std::mutex> lock(m_mutex);
			mode = m_continuous_mode;
			ringtone_vol = m_ringtone_volume;
			is_test = m_is_test_ringtone;
			ringtone_dev = m_ringtone_device_id;
			speaker_dev = m_call_speaker_device_id;
			devices_dirty = m_devices_dirty;
			m_devices_dirty = false;
			new_keypad_digit = m_pending_keypad_digit;
			new_keypad_seq = m_keypad_seq;
			new_vm_seq = m_voicemail_alert_seq;
			new_vm_vol = m_voicemail_alert_vol;
			profile_dirty = m_profile_dirty;
			if (profile_dirty) {
				profile = m_ringback_profile;
				m_profile_dirty = false;
			}
		}

		if (profile_dirty) {
			synth.SetRingbackProfile(profile);
		}

		if (new_keypad_seq != handled_keypad_seq) {
			handled_keypad_seq = new_keypad_seq;
			active_keypad_digit = new_keypad_digit;
			keypad_pos_frames = 0;
			keypad_total_frames = 0;
		}
		if (new_vm_seq != handled_vm_seq) {
			handled_vm_seq = new_vm_seq;
			active_vm_alert = (new_vm_vol > 0);
			active_vm_vol = new_vm_vol;
			vm_pos_frames = 0;
			vm_total_frames = 0;
		}

		if (mode != last_mode) {
			synth.Reset();
			last_mode = mode;
			open_error_logged = false;
		}

		const bool want_ringtone = (mode == ContinuousSoundMode::Ringtone && ringtone_vol > 0);
		const bool want_ringback = (mode == ContinuousSoundMode::Ringback);
		const bool want_keypad = (active_keypad_digit != '\0' && !want_ringtone);
		const bool want_vm_alert = (active_vm_alert && !want_ringtone && !want_ringback && active_vm_vol > 0);
		const bool any_audio_needed = want_ringtone || want_ringback || want_keypad || want_vm_alert;

		if (!any_audio_needed) {
			if (stream.IsOpen()) {
				stream.Close();
			}
			active_keypad_digit = '\0';
			keypad_pos_frames = 0;
			keypad_total_frames = 0;
			active_vm_alert = false;
			vm_pos_frames = 0;
			vm_total_frames = 0;
			open_error_logged = false;
			WaitForSingleObject(static_cast<HANDLE>(m_wake_event), INFINITE);
			continue;
		}

		if (!enumerator) {
			if (!open_error_logged) {
				EmitLog("[SOUND] Audio output unavailable: MMDeviceEnumerator not initialized.");
				open_error_logged = true;
			}
			active_keypad_digit = '\0';
			WaitForSingleObject(static_cast<HANDLE>(m_wake_event), 500);
			continue;
		}

		const bool need_ringtone_route = want_ringtone || want_vm_alert;
		const std::string &target_dev = need_ringtone_route ? ringtone_dev : speaker_dev;

		if (devices_dirty || !stream.IsOpen() ||
		    stream.is_ringtone_route != need_ringtone_route ||
		    stream.opened_device_id != target_dev) {
			bool used_fallback = false;
			HRESULT hrOpen = OpenRenderStream(enumerator, target_dev, need_ringtone_route, stream, used_fallback);
			if (FAILED(hrOpen)) {
				if (!open_error_logged) {
					EmitLog("[SOUND] Failed to open WASAPI render stream (hr=" + std::to_string(hrOpen) + ")");
					open_error_logged = true;
				}
				active_keypad_digit = '\0';
				WaitForSingleObject(static_cast<HANDLE>(m_wake_event), 250);
				continue;
			}
			open_error_logged = false;
			if (used_fallback) {
				EmitLog("[SOUND] Selected output device unavailable; using Windows Default render device.");
			}
			if (is_test) {
				EmitLog("[SOUND] Playing test ringtone preview.");
			}
		}

		if (want_keypad && keypad_total_frames == 0) {
			keypad_total_frames = std::max<uint32_t>(1, (stream.mix_fmt->nSamplesPerSec * 90) / 1000);
		}
		if (want_vm_alert && vm_total_frames == 0) {
			vm_total_frames = std::max<uint32_t>(1, (stream.mix_fmt->nSamplesPerSec * 220) / 1000);
		}

		UINT32 padding = 0;
		HRESULT hr = stream.client->GetCurrentPadding(&padding);
		if (FAILED(hr)) {
			stream.Close();
			if (hr == AUDCLNT_E_DEVICE_INVALIDATED || hr == AUDCLNT_E_SERVICE_NOT_RUNNING) {
				EmitLog("[SOUND] Output device invalidated; recovering stream.");
			}
			WaitForSingleObject(static_cast<HANDLE>(m_wake_event), 100);
			continue;
		}

		const UINT32 avail = (stream.buffer_frames > padding) ? (stream.buffer_frames - padding) : 0;
		if (avail == 0) {
			WaitForSingleObject(static_cast<HANDLE>(m_wake_event), 10);
			continue;
		}

		BYTE *dst = nullptr;
		hr = stream.render->GetBuffer(avail, &dst);
		if (FAILED(hr) || !dst) {
			stream.Close();
			WaitForSingleObject(static_cast<HANDLE>(m_wake_event), 100);
			continue;
		}

		mono_buf.resize(avail);
		const uint32_t sr = stream.mix_fmt->nSamplesPerSec;

		if (want_ringtone) {
			synth.RenderRingtoneFrames(sr, ringtone_vol, avail, mono_buf.data());
		} else if (want_ringback) {
			synth.RenderRingbackFrames(sr, 0.90f, avail, mono_buf.data());
		} else {
			std::fill(mono_buf.begin(), mono_buf.end(), 0.0f);
		}

		if (want_keypad && keypad_pos_frames < keypad_total_frames) {
			const uint32_t rem = keypad_total_frames - keypad_pos_frames;
			const uint32_t to_mix = std::min<uint32_t>(avail, rem);
			std::vector<float> dtmf_buf(to_mix, 0.0f);
			PhoneToneSynthesizer::RenderDtmfFrames(active_keypad_digit, sr, 0.75f,
			                                       keypad_pos_frames, to_mix,
			                                       keypad_total_frames, dtmf_buf.data());
			for (uint32_t i = 0; i < to_mix; ++i) {
				mono_buf[i] = std::max(-0.95f, std::min(0.95f, mono_buf[i] + dtmf_buf[i]));
			}
			keypad_pos_frames += to_mix;
			if (keypad_pos_frames >= keypad_total_frames) {
				active_keypad_digit = '\0';
				keypad_pos_frames = 0;
				keypad_total_frames = 0;
			}
		}

		if (want_vm_alert && vm_pos_frames < vm_total_frames) {
			const uint32_t rem = vm_total_frames - vm_pos_frames;
			const uint32_t to_mix = std::min<uint32_t>(avail, rem);
			const float gain = 0.25f * (static_cast<float>(active_vm_vol) / 100.0f);
			const uint32_t half = vm_total_frames / 2;
			const uint32_t fade = std::max<uint32_t>(1, (sr * 10) / 1000);
			for (uint32_t i = 0; i < to_mix; ++i) {
				const uint32_t idx = vm_pos_frames + i;
				const float freq = (idx < half) ? 880.0f : 1174.66f;
				float env = 1.0f;
				if (idx < fade) {
					env = static_cast<float>(idx) / static_cast<float>(fade);
				} else if (vm_total_frames - idx < fade) {
					env = static_cast<float>(vm_total_frames - idx) / static_cast<float>(fade);
				}
				const float s = std::sin(2.0f * 3.14159265f * freq * static_cast<float>(idx) / static_cast<float>(sr)) * gain * env;
				mono_buf[i] = std::max(-0.95f, std::min(0.95f, mono_buf[i] + s));
			}
			vm_pos_frames += to_mix;
			if (vm_pos_frames >= vm_total_frames) {
				active_vm_alert = false;
				vm_pos_frames = 0;
				vm_total_frames = 0;
			}
		}

		WriteMonoToWasapiBuffer(mono_buf.data(), avail, stream.mix_fmt, stream.encoding, dst);
		hr = stream.render->ReleaseBuffer(avail, 0);
		if (FAILED(hr)) {
			stream.Close();
			WaitForSingleObject(static_cast<HANDLE>(m_wake_event), 100);
			continue;
		}

		WaitForSingleObject(static_cast<HANDLE>(m_wake_event), 15);
	}

	stream.Close();
	if (enumerator) {
		enumerator->Release();
		enumerator = nullptr;
	}
	if (co_inited) {
		CoUninitialize();
	}
}

} // namespace tsip_win32
