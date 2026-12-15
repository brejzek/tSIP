#pragma once

#include "WindowsAudioManager.h"

#include <sstream>
#include <string>
#include <vector>

namespace tsip_win32 {

enum class AudioHealthStatus {
	Ok = 0,
	ReceiveOnlyIntentional,
	MicUnavailableUnexpected,
	SpeakerUnavailable,
	FallbackActive,
	RecoveredPreferred
};

struct AudioRecoveryPlan {
	AudioHealthStatus status{AudioHealthStatus::Ok};
	std::string src_mod{"wasapi"};
	std::string src_dev{"default"};
	std::string play_mod{"wasapi"};
	std::string play_dev{"default"};
	std::string resolved_mic_name;
	std::string resolved_speaker_name;
	bool mic_available{true};
	bool speaker_available{true};
	bool using_mic_fallback{false};
	bool using_speaker_fallback{false};
	std::string alert_title;
	std::string alert_message;
	std::string alert_key;
};

class AudioRecoveryHelper {
public:
	static const AudioEndpointInfo *FindEndpoint(const std::vector<AudioEndpointInfo> &list, const std::string &id) {
		if (id.empty())
			return nullptr;
		for (const auto &ep : list) {
			if (ep.id == id)
				return &ep;
		}
		return nullptr;
	}

	static AudioRecoveryPlan Evaluate(const AudioInventory &inv,
	                                  const std::string &preferred_mic_id,
	                                  const std::string &preferred_mic_name,
	                                  const std::string &preferred_speaker_id,
	                                  const std::string &preferred_speaker_name,
	                                  bool receive_only_mode,
	                                  bool fallback_to_default,
	                                  const std::string &runtime_mic_error = "",
	                                  const std::string &runtime_speaker_error = "") {
		AudioRecoveryPlan plan;
		std::vector<std::string> issues;
		bool had_fallback = false;

		if (!inv.com_available) {
			plan.status = AudioHealthStatus::MicUnavailableUnexpected;
			plan.mic_available = false;
			plan.speaker_available = false;
			plan.src_mod = receive_only_mode ? "nullaudio" : "wasapi";
			plan.src_dev = receive_only_mode ? "" : "default";
			plan.play_mod = "wasapi";
			plan.play_dev = "default";
			plan.alert_title = "Audio Enumeration Unavailable";
			plan.alert_message = "Windows MMDevice audio enumeration failed to initialize.";
			plan.alert_key = "com_unavailable";
			return plan;
		}

		// Capture (microphone) evaluation
		if (receive_only_mode) {
			plan.src_mod = "nullaudio";
			plan.src_dev.clear();
			plan.mic_available = false;
			plan.status = AudioHealthStatus::ReceiveOnlyIntentional;
		} else if (preferred_mic_id.empty()) {
			plan.src_mod = "wasapi";
			plan.src_dev = "default";
			if (inv.capture_active.empty()) {
				plan.mic_available = false;
				std::ostringstream oss;
				oss << "No active Windows microphone detected ("
				    << inv.capture_disabled << " disabled, "
				    << inv.capture_unplugged << " unplugged). Capture is unavailable unless Receive-Only mode is selected.";
				issues.push_back(oss.str());
			}
		} else {
			const auto *ep = FindEndpoint(inv.capture_active, preferred_mic_id);
			if (ep) {
				plan.src_mod = "wasapi";
				plan.src_dev = WindowsAudioManager::MakeCoreDeviceSpec(ep->id);
				plan.resolved_mic_name = ep->name;
			} else if (fallback_to_default && !inv.capture_active.empty()) {
				plan.src_mod = "wasapi";
				plan.src_dev = "default";
				had_fallback = true;
				plan.using_mic_fallback = true;
				std::string label = preferred_mic_name.empty() ? preferred_mic_id : preferred_mic_name;
				issues.push_back("Preferred microphone '" + label + "' disconnected; temporarily using Windows default microphone.");
			} else {
				plan.src_mod = "wasapi";
				plan.src_dev = WindowsAudioManager::MakeCoreDeviceSpec(preferred_mic_id);
				plan.mic_available = false;
				std::string label = preferred_mic_name.empty() ? preferred_mic_id : preferred_mic_name;
				issues.push_back("Selected microphone '" + label + "' is missing, disabled, or unplugged.");
			}
		}

		// Render (speaker/headset) evaluation — independent of ringtone device
		if (preferred_speaker_id.empty()) {
			plan.play_mod = "wasapi";
			plan.play_dev = "default";
			if (inv.render_active.empty()) {
				plan.speaker_available = false;
				std::ostringstream oss;
				oss << "No active Windows speaker or headset detected ("
				    << inv.render_disabled << " disabled, "
				    << inv.render_unplugged << " unplugged).";
				issues.push_back(oss.str());
			}
		} else {
			const auto *ep = FindEndpoint(inv.render_active, preferred_speaker_id);
			if (ep) {
				plan.play_mod = "wasapi";
				plan.play_dev = WindowsAudioManager::MakeCoreDeviceSpec(ep->id);
				plan.resolved_speaker_name = ep->name;
			} else if (fallback_to_default && !inv.render_active.empty()) {
				plan.play_mod = "wasapi";
				plan.play_dev = "default";
				had_fallback = true;
				plan.using_speaker_fallback = true;
				std::string label = preferred_speaker_name.empty() ? preferred_speaker_id : preferred_speaker_name;
				issues.push_back("Preferred speaker '" + label + "' disconnected; temporarily using Windows default speaker.");
			} else {
				plan.play_mod = "wasapi";
				plan.play_dev = WindowsAudioManager::MakeCoreDeviceSpec(preferred_speaker_id);
				plan.speaker_available = false;
				std::string label = preferred_speaker_name.empty() ? preferred_speaker_id : preferred_speaker_name;
				issues.push_back("Selected speaker '" + label + "' is missing, disabled, or unplugged.");
			}
		}

		if (!runtime_mic_error.empty() && !receive_only_mode) {
			issues.push_back(runtime_mic_error);
			plan.mic_available = false;
		}
		if (!runtime_speaker_error.empty()) {
			issues.push_back(runtime_speaker_error);
			plan.speaker_available = false;
		}

		if (!issues.empty()) {
			std::ostringstream combined;
			for (size_t i = 0; i < issues.size(); ++i) {
				if (i > 0)
					combined << " ";
				combined << issues[i];
			}
			plan.alert_message = combined.str();
			if (!plan.mic_available) {
				plan.status = AudioHealthStatus::MicUnavailableUnexpected;
				plan.alert_title = "Microphone Unavailable";
			} else if (!plan.speaker_available) {
				plan.status = AudioHealthStatus::SpeakerUnavailable;
				plan.alert_title = "Speaker / Headset Unavailable";
			} else if (had_fallback) {
				plan.status = AudioHealthStatus::FallbackActive;
				plan.alert_title = "Audio Fallback Active";
			}
			plan.alert_key = std::to_string(static_cast<int>(plan.status)) + "|" + plan.alert_message;
		} else if (receive_only_mode) {
			plan.status = AudioHealthStatus::ReceiveOnlyIntentional;
		} else {
			plan.status = AudioHealthStatus::Ok;
		}

		return plan;
	}
};

} // namespace tsip_win32
