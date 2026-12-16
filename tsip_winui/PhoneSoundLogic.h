#pragma once

#include "tsip_core.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace tsip_win32 {

struct RingbackProfile {
	double freq1_hz{440.0};
	double freq2_hz{480.0};
	uint32_t on_ms{2000};
	uint32_t off_ms{4000};
};

struct DtmfFreqPair {
	double low_hz{0.0};
	double high_hz{0.0};
};

inline bool LookupDtmfFrequencies(char digit, DtmfFreqPair &out) {
	switch (digit) {
	case '1': out = {697.0, 1209.0}; return true;
	case '2': out = {697.0, 1336.0}; return true;
	case '3': out = {697.0, 1477.0}; return true;
	case '4': out = {770.0, 1209.0}; return true;
	case '5': out = {770.0, 1336.0}; return true;
	case '6': out = {770.0, 1477.0}; return true;
	case '7': out = {852.0, 1209.0}; return true;
	case '8': out = {852.0, 1336.0}; return true;
	case '9': out = {852.0, 1477.0}; return true;
	case '*': out = {941.0, 1209.0}; return true;
	case '0': out = {941.0, 1336.0}; return true;
	case '#': out = {941.0, 1477.0}; return true;
	default: return false;
	}
}

enum class ContinuousSoundMode {
	None = 0,
	Ringtone = 1,
	Ringback = 2
};

inline int ClampVolumePercent(int vol) {
	if (vol < 0)
		return 0;
	if (vol > 100)
		return 100;
	return vol;
}

inline float VolumePercentToGain(int vol) {
	const int clamped = ClampVolumePercent(vol);
	if (clamped == 0)
		return 0.0f;
	const double norm = static_cast<double>(clamped) / 100.0;
	return static_cast<float>(std::pow(norm, 1.5));
}

class PhoneToneSynthesizer {
public:
	static constexpr double kTwoPi = 6.28318530717958647692;
	static constexpr double kPi = 3.14159265358979323846;

	void Reset() {
		m_sample_index = 0;
	}

	void SetRingbackProfile(const RingbackProfile &profile) {
		m_ringback_profile = profile;
	}

	const RingbackProfile &GetRingbackProfile() const {
		return m_ringback_profile;
	}

	// Renders mono float samples in [-1.0f, 1.0f] for a 90 ms DTMF keypad burst
	// with 8 ms raised-cosine attack and release envelopes to eliminate clicks.
	static void RenderDtmfFrames(char digit, uint32_t sample_rate, float gain,
	                             uint32_t start_frame, uint32_t frame_count,
	                             uint32_t total_frames, float *out_mono) {
		if (!out_mono || frame_count == 0 || sample_rate == 0)
			return;
		DtmfFreqPair freqs{};
		if (!LookupDtmfFrequencies(digit, freqs) || gain <= 0.0f || total_frames == 0) {
			std::fill(out_mono, out_mono + frame_count, 0.0f);
			return;
		}
		const uint32_t env_frames = std::max<uint32_t>(1, (sample_rate * 8) / 1000);
		for (uint32_t i = 0; i < frame_count; ++i) {
			const uint32_t pos = start_frame + i;
			if (pos >= total_frames) {
				out_mono[i] = 0.0f;
				continue;
			}
			double env = 1.0;
			if (pos < env_frames) {
				env = 0.5 * (1.0 - std::cos(kPi * static_cast<double>(pos) / static_cast<double>(env_frames)));
			} else if (pos >= total_frames - env_frames) {
				const uint32_t rem = total_frames - 1 - pos;
				env = 0.5 * (1.0 - std::cos(kPi * static_cast<double>(rem) / static_cast<double>(env_frames)));
			}
			const double t = static_cast<double>(pos) / static_cast<double>(sample_rate);
			const double s = 0.20 * std::sin(kTwoPi * freqs.low_hz * t) +
			                 0.20 * std::sin(kTwoPi * freqs.high_hz * t);
			out_mono[i] = ClampSample(static_cast<float>(s * env * static_cast<double>(gain)));
		}
	}

	// Renders original synthesized telephone ringtone (no copyrighted assets):
	// Dual-tone 440 Hz + 480 Hz with gentle 20 Hz warble + 880 Hz warmth,
	// 5000 ms cycle: two 850 ms bursts separated by 150 ms pause (total 1850 ms active),
	// followed by 3150 ms silence. 15 ms raised-cosine edge smoothing per burst.
	void RenderRingtoneFrames(uint32_t sample_rate, int volume_percent,
	                          uint32_t frame_count, float *out_mono) {
		if (!out_mono || frame_count == 0 || sample_rate == 0)
			return;
		const float gain = VolumePercentToGain(volume_percent);
		if (gain <= 0.0f) {
			std::fill(out_mono, out_mono + frame_count, 0.0f);
			m_sample_index += frame_count;
			return;
		}
		const uint64_t cycle_frames = static_cast<uint64_t>(sample_rate) * 5;
		const uint64_t b1_end = (static_cast<uint64_t>(sample_rate) * 850) / 1000;
		const uint64_t b2_start = (static_cast<uint64_t>(sample_rate) * 1000) / 1000;
		const uint64_t b2_end = (static_cast<uint64_t>(sample_rate) * 1850) / 1000;
		const uint64_t fade_frames = std::max<uint64_t>(1, (static_cast<uint64_t>(sample_rate) * 15) / 1000);

		for (uint32_t i = 0; i < frame_count; ++i) {
			const uint64_t idx = m_sample_index++;
			const uint64_t pos = idx % cycle_frames;
			double env = 0.0;
			if (pos < b1_end) {
				env = BurstEnvelope(pos, 0, b1_end, fade_frames);
			} else if (pos >= b2_start && pos < b2_end) {
				env = BurstEnvelope(pos, b2_start, b2_end, fade_frames);
			}
			if (env <= 0.0) {
				out_mono[i] = 0.0f;
				continue;
			}
			const double t = static_cast<double>(idx) / static_cast<double>(sample_rate);
			const double warble = 0.80 + 0.20 * std::sin(kTwoPi * 20.0 * t);
			const double base = 0.22 * std::sin(kTwoPi * 440.0 * t) +
			                    0.22 * std::sin(kTwoPi * 480.0 * t) +
			                    0.06 * std::sin(kTwoPi * 880.0 * t);
			out_mono[i] = ClampSample(static_cast<float>(base * warble * env * static_cast<double>(gain)));
		}
	}

	// Renders outgoing ringback cadence (North American default: 440+480 Hz, 2000ms ON / 4000ms OFF)
	// with 15 ms raised-cosine fade-in/out on burst edges.
	void RenderRingbackFrames(uint32_t sample_rate, float gain,
	                          uint32_t frame_count, float *out_mono) {
		if (!out_mono || frame_count == 0 || sample_rate == 0)
			return;
		if (gain <= 0.0f || m_ringback_profile.on_ms == 0) {
			std::fill(out_mono, out_mono + frame_count, 0.0f);
			m_sample_index += frame_count;
			return;
		}
		const uint64_t on_frames = (static_cast<uint64_t>(sample_rate) * m_ringback_profile.on_ms) / 1000;
		const uint64_t off_frames = (static_cast<uint64_t>(sample_rate) * m_ringback_profile.off_ms) / 1000;
		const uint64_t cycle_frames = std::max<uint64_t>(1, on_frames + off_frames);
		const uint64_t fade_frames = std::max<uint64_t>(1, (static_cast<uint64_t>(sample_rate) * 15) / 1000);

		for (uint32_t i = 0; i < frame_count; ++i) {
			const uint64_t idx = m_sample_index++;
			const uint64_t pos = idx % cycle_frames;
			if (pos >= on_frames) {
				out_mono[i] = 0.0f;
				continue;
			}
			const double env = BurstEnvelope(pos, 0, on_frames, fade_frames);
			const double t = static_cast<double>(idx) / static_cast<double>(sample_rate);
			const double s = 0.18 * std::sin(kTwoPi * m_ringback_profile.freq1_hz * t) +
			                 0.18 * std::sin(kTwoPi * m_ringback_profile.freq2_hz * t);
			out_mono[i] = ClampSample(static_cast<float>(s * env * static_cast<double>(gain)));
		}
	}

private:
	static double BurstEnvelope(uint64_t pos, uint64_t start, uint64_t end, uint64_t fade) {
		if (pos < start || pos >= end)
			return 0.0;
		const uint64_t len = end - start;
		const uint64_t eff_fade = std::min<uint64_t>(fade, std::max<uint64_t>(1, len / 2));
		const uint64_t rel = pos - start;
		if (rel < eff_fade) {
			return 0.5 * (1.0 - std::cos(kPi * static_cast<double>(rel) / static_cast<double>(eff_fade)));
		}
		const uint64_t rem = end - 1 - pos;
		if (rem < eff_fade) {
			return 0.5 * (1.0 - std::cos(kPi * static_cast<double>(rem) / static_cast<double>(eff_fade)));
		}
		return 1.0;
	}

	static float ClampSample(float v) {
		if (v > 0.95f)
			return 0.95f;
		if (v < -0.95f)
			return -0.95f;
		return v;
	}

	uint64_t m_sample_index{0};
	RingbackProfile m_ringback_profile{};
};

struct SoundSettings {
	bool ringtone_enabled{true};
	int ringtone_volume{80};
	bool keypad_sounds_enabled{true};
	bool ringback_enabled{true};
};

struct SoundDesiredState {
	ContinuousSoundMode continuous_mode{ContinuousSoundMode::None};
	bool is_test_ringtone{false};
	bool needs_fast_diag_poll{false};
	int ringtone_volume{80};
};

class PhoneSoundControllerLogic {
public:
	enum class OutgoingPhase {
		Trying = 0,
		Ringing180 = 1,
		Progress183WaitingRtp = 2,
		Progress183FallbackRingback = 3,
		EarlyMediaActive = 4
	};

	struct OutgoingState {
		OutgoingPhase phase{OutgoingPhase::Trying};
		uint64_t progress_started_ms{0};
	};

	explicit PhoneSoundControllerLogic(uint64_t early_media_grace_ms = 1500)
		: m_early_media_grace_ms(early_media_grace_ms) {}

	void UpdateSettings(const SoundSettings &settings) {
		m_settings = settings;
		m_settings.ringtone_volume = ClampVolumePercent(m_settings.ringtone_volume);
	}

	const SoundSettings &GetSettings() const {
		return m_settings;
	}

	void SetTestRingtone(bool active) {
		m_test_ringtone = active;
	}

	bool IsTestRingtoneActive() const {
		return m_test_ringtone;
	}

	void OnCallState(uint32_t call_uid, tsip_call_state_t state, uint64_t now_ms) {
		if (call_uid == 0)
			return;
		switch (state) {
		case TSIP_CALL_INCOMING:
			m_outgoing.erase(call_uid);
			m_incoming_uids.insert(call_uid);
			break;

		case TSIP_CALL_OUTGOING:
		case TSIP_CALL_TRYING:
			m_incoming_uids.erase(call_uid);
			if (m_outgoing.find(call_uid) == m_outgoing.end()) {
				m_outgoing[call_uid] = {OutgoingPhase::Trying, 0};
			}
			break;

		case TSIP_CALL_RINGING: {
			m_incoming_uids.erase(call_uid);
			auto it = m_outgoing.find(call_uid);
			if (it == m_outgoing.end() || it->second.phase != OutgoingPhase::EarlyMediaActive) {
				m_outgoing[call_uid] = {OutgoingPhase::Ringing180, 0};
			}
			break;
		}

		case TSIP_CALL_PROGRESS: {
			m_incoming_uids.erase(call_uid);
			auto it = m_outgoing.find(call_uid);
			if (it == m_outgoing.end() ||
			    (it->second.phase != OutgoingPhase::Progress183WaitingRtp &&
			     it->second.phase != OutgoingPhase::Progress183FallbackRingback &&
			     it->second.phase != OutgoingPhase::EarlyMediaActive)) {
				m_outgoing[call_uid] = {OutgoingPhase::Progress183WaitingRtp, now_ms};
			}
			break;
		}

		case TSIP_CALL_ESTABLISHED:
		case TSIP_CALL_CLOSED:
		case TSIP_CALL_TRANSFER:
		case TSIP_CALL_TRANSFER_OOD:
			m_incoming_uids.erase(call_uid);
			m_outgoing.erase(call_uid);
			break;

		default:
			break;
		}
	}

	void OnCallDiagnostics(uint32_t call_uid, uint64_t rx_packets, bool /*rx_audio_active*/, uint64_t /*now_ms*/) {
		if (call_uid == 0 || rx_packets == 0)
			return;
		auto it = m_outgoing.find(call_uid);
		if (it != m_outgoing.end()) {
			it->second.phase = OutgoingPhase::EarlyMediaActive;
		}
	}

	void OnTick(uint64_t now_ms) {
		for (auto &kv : m_outgoing) {
			if (kv.second.phase == OutgoingPhase::Progress183WaitingRtp) {
				if (now_ms >= kv.second.progress_started_ms + m_early_media_grace_ms) {
					kv.second.phase = OutgoingPhase::Progress183FallbackRingback;
				}
			}
		}
	}

	void ResetAllCalls() {
		m_incoming_uids.clear();
		m_outgoing.clear();
	}

	bool ShouldPlayKeypadTone(char digit) const {
		if (!m_settings.keypad_sounds_enabled)
			return false;
		DtmfFreqPair unused{};
		return LookupDtmfFrequencies(digit, unused);
	}

	SoundDesiredState Evaluate() const {
		SoundDesiredState out{};
		out.ringtone_volume = ClampVolumePercent(m_settings.ringtone_volume);

		if (m_test_ringtone) {
			out.continuous_mode = ContinuousSoundMode::Ringtone;
			out.is_test_ringtone = true;
			return out;
		}

		if (m_settings.ringtone_enabled && !m_incoming_uids.empty()) {
			out.continuous_mode = ContinuousSoundMode::Ringtone;
			return out;
		}

		bool want_ringback = false;
		for (const auto &kv : m_outgoing) {
			if (kv.second.phase == OutgoingPhase::Progress183WaitingRtp ||
			    kv.second.phase == OutgoingPhase::Progress183FallbackRingback) {
				out.needs_fast_diag_poll = true;
			}
			if (kv.second.phase == OutgoingPhase::Ringing180 ||
			    kv.second.phase == OutgoingPhase::Progress183FallbackRingback) {
				want_ringback = true;
			}
		}

		if (m_settings.ringback_enabled && want_ringback) {
			out.continuous_mode = ContinuousSoundMode::Ringback;
		}
		return out;
	}

	size_t IncomingCallCount() const { return m_incoming_uids.size(); }
	size_t OutgoingCallCount() const { return m_outgoing.size(); }

	bool GetOutgoingPhase(uint32_t call_uid, OutgoingPhase &out_phase) const {
		auto it = m_outgoing.find(call_uid);
		if (it == m_outgoing.end())
			return false;
		out_phase = it->second.phase;
		return true;
	}

private:
	uint64_t m_early_media_grace_ms{1500};
	SoundSettings m_settings{};
	bool m_test_ringtone{false};
	std::set<uint32_t> m_incoming_uids;
	std::map<uint32_t, OutgoingState> m_outgoing;
};

class IncomingNotificationTracker {
public:
	void SetEnabled(bool enabled) {
		m_enabled = enabled;
	}

	bool IsEnabled() const {
		return m_enabled;
	}

	bool ShouldPost(uint32_t call_uid, std::string &out_tag) {
		if (!m_enabled || call_uid == 0)
			return false;
		if (m_active_tags.find(call_uid) != m_active_tags.end())
			return false;
		out_tag = MakeTag(call_uid);
		m_active_tags[call_uid] = out_tag;
		return true;
	}

	bool ShouldDismiss(uint32_t call_uid, std::string &out_tag) {
		auto it = m_active_tags.find(call_uid);
		if (it == m_active_tags.end())
			return false;
		out_tag = it->second;
		m_active_tags.erase(it);
		return true;
	}

	std::vector<std::string> DismissAll() {
		std::vector<std::string> tags;
		tags.reserve(m_active_tags.size());
		for (const auto &kv : m_active_tags) {
			tags.push_back(kv.second);
		}
		m_active_tags.clear();
		return tags;
	}

	size_t ActiveCount() const {
		return m_active_tags.size();
	}

	static std::string MakeTag(uint32_t call_uid) {
		return "call_" + std::to_string(call_uid);
	}

private:
	bool m_enabled{true};
	std::map<uint32_t, std::string> m_active_tags;
};

class MwiNotificationTracker {
public:
	void Reset() {
		m_initialized = false;
		m_last_new_count = 0;
	}

	bool ShouldNotify(bool notify_enabled, bool mwi_supported, int new_count) {
		if (!mwi_supported)
			return false;
		if (new_count < 0)
			new_count = 0;
		// Treat the initial MWI snapshot at startup/connect separately so existing
		// unread messages update the badge without firing a duplicate toast/chime.
		if (!m_initialized) {
			m_initialized = true;
			m_last_new_count = new_count;
			return false;
		}
		const bool should = notify_enabled && new_count > 0 && new_count > m_last_new_count;
		m_last_new_count = new_count;
		return should;
	}

	static int BadgeCount(bool mwi_supported, int new_count) {
		return (mwi_supported && new_count > 0) ? new_count : 0;
	}

	int LastNewCount() const { return m_last_new_count; }

private:
	bool m_initialized{false};
	int m_last_new_count{0};
};

} // namespace tsip_win32
