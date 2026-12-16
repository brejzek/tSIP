#pragma once

#include <algorithm>
#include <cstdint>
#include <string>

namespace tsip_winui_net {

struct ReconnectDecision {
	bool should_schedule{false};
	uint32_t delay_ms{0};
	uint32_t attempt{0};
	bool auth_halted{false};
	std::string reason;
};

class ReconnectPolicy {
public:
	static constexpr uint32_t kBaseDelayMs = 2000;
	static constexpr uint32_t kMaxDelayMs = 60000;
	static constexpr uint32_t kMaxConsecutiveAuthChallenges = 3;

	static bool IsPermanentAuthFailure(int sip_code) {
		return sip_code == 403 || sip_code == 404;
	}

	static bool IsAuthChallengeFailure(int sip_code) {
		return sip_code == 401 || sip_code == 407;
	}

	ReconnectDecision OnRegistrationFailed(int sip_code, uint32_t jitter_seed) {
		ReconnectDecision d;
		if (IsPermanentAuthFailure(sip_code)) {
			m_auth_halted = true;
			m_pending = false;
			d.should_schedule = false;
			d.auth_halted = true;
			d.reason = "Account rejected (SIP " + std::to_string(sip_code) +
			           "); automatic reconnect halted until credentials or settings change.";
			return d;
		}
		if (IsAuthChallengeFailure(sip_code)) {
			++m_consecutive_auth_failures;
			if (m_consecutive_auth_failures >= kMaxConsecutiveAuthChallenges) {
				m_auth_halted = true;
				m_pending = false;
				d.should_schedule = false;
				d.auth_halted = true;
				d.reason = "Authentication rejected repeatedly (SIP " + std::to_string(sip_code) +
				           "); automatic reconnect halted until credentials or settings change.";
				return d;
			}
		} else {
			m_consecutive_auth_failures = 0;
		}
		if (m_auth_halted) {
			d.should_schedule = false;
			d.auth_halted = true;
			d.reason = "Waiting for credential or configuration update.";
			return d;
		}
		if (m_pending) {
			d.should_schedule = false;
			d.reason = "Reconnect already scheduled.";
			return d;
		}

		const uint32_t shift = (std::min)(m_attempt, 5u);
		uint32_t raw_delay = kBaseDelayMs << shift;
		if (raw_delay > kMaxDelayMs)
			raw_delay = kMaxDelayMs;

		// Deterministic +/-20% jitter using jitter_seed (0..99 mapped to -20%..+20%)
		const int pct = static_cast<int>(jitter_seed % 41) - 20;
		int64_t jittered = static_cast<int64_t>(raw_delay) + (static_cast<int64_t>(raw_delay) * pct) / 100;
		if (jittered < 1000)
			jittered = 1000;
		if (jittered > static_cast<int64_t>(kMaxDelayMs))
			jittered = kMaxDelayMs;

		++m_attempt;
		m_pending = true;
		d.should_schedule = true;
		d.delay_ms = static_cast<uint32_t>(jittered);
		d.attempt = m_attempt;
		d.reason = "Scheduled reconnect attempt " + std::to_string(m_attempt) +
		           " in " + std::to_string(d.delay_ms) + " ms.";
		return d;
	}

	void OnRegistrationSucceeded() {
		m_attempt = 0;
		m_consecutive_auth_failures = 0;
		m_pending = false;
		m_auth_halted = false;
	}

	void OnReconnectDispatched() {
		m_pending = false;
	}

	void OnCredentialsOrConfigChanged() {
		m_attempt = 0;
		m_consecutive_auth_failures = 0;
		m_pending = false;
		m_auth_halted = false;
	}

	void OnManualReconnect() {
		m_attempt = 0;
		m_consecutive_auth_failures = 0;
		m_pending = false;
		m_auth_halted = false;
	}

	bool IsAuthHalted() const { return m_auth_halted; }
	bool IsPending() const { return m_pending; }
	uint32_t AttemptCount() const { return m_attempt; }
	uint32_t ConsecutiveAuthFailures() const { return m_consecutive_auth_failures; }

private:
	uint32_t m_attempt{0};
	uint32_t m_consecutive_auth_failures{0};
	bool m_pending{false};
	bool m_auth_halted{false};
};

} // namespace tsip_winui_net
