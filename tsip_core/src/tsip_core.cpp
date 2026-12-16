#include "tsip_core.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <cctype>
#include <cerrno>
#include <cstdint>
#define HAVE_INTTYPES_H 1
#define HAVE_STDBOOL_H 1
#ifndef __ssize_t_defined
typedef intptr_t ssize_t;
#define __ssize_t_defined
#endif

#include <re.h>
#define DEBUG_MODULE "tsip_core"
#define DEBUG_LEVEL 5
#include <re_dbg.h>
#include <rem.h>
#include <baresip.h>
#include "baresip_dialog_info_status.h"
#include "baresip_presence_status.h"

extern "C" {
#include "dialog_info.h"
#include "presence.h"
extern const struct mod_export *mod_table[];
#ifdef _WIN32
void wasapi_set_play_volume(int percent);
#endif
}

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

uint64_t utc_now_ms() {
	return static_cast<uint64_t>(
	    std::chrono::duration_cast<std::chrono::milliseconds>(
	        std::chrono::system_clock::now().time_since_epoch())
	        .count());
}

bool contains_ci(const char *haystack, const char *needle) {
	if (!haystack || !needle || !needle[0])
		return false;
	const size_t hlen = std::strlen(haystack);
	const size_t nlen = std::strlen(needle);
	if (nlen > hlen)
		return false;
	for (size_t i = 0; i + nlen <= hlen; ++i) {
		bool ok = true;
		for (size_t j = 0; j < nlen; ++j) {
			if (std::tolower(static_cast<unsigned char>(haystack[i + j])) !=
			    std::tolower(static_cast<unsigned char>(needle[j]))) {
				ok = false;
				break;
			}
		}
		if (ok)
			return true;
	}
	return false;
}

struct call_meta {
	tsip_call_direction_t direction{TSIP_CALL_DIR_UNKNOWN};
	bool was_offered{false};
	bool ever_established{false};
	uint64_t started_utc_ms{0};
	uint64_t connected_utc_ms{0};
};

void copy_str(char *dst, size_t dst_size, const char *src) {
	if (!dst || dst_size == 0)
		return;
	if (!src) {
		dst[0] = '\0';
		return;
	}
	std::strncpy(dst, src, dst_size - 1);
	dst[dst_size - 1] = '\0';
}

const char *transport_str(tsip_transport_t t) {
	switch (t) {
	case TSIP_TRANSPORT_TLS:
		return "tls";
	case TSIP_TRANSPORT_TCP:
		return "tcp";
	case TSIP_TRANSPORT_UDP:
	default:
		return "udp";
	}
}

std::string resolve_default_route_ip(const std::string &server_host_port) {
	if (server_host_port.empty())
		return "";
	std::string host = server_host_port;
	std::string port = "5060";
	size_t colon = host.rfind(':');
	if (colon != std::string::npos && host.find(']') == std::string::npos) {
		port = host.substr(colon + 1);
		host = host.substr(0, colon);
	}

	struct addrinfo hints{}, *res = nullptr;
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_DGRAM;
	if (getaddrinfo(host.c_str(), port.c_str(), &hints, &res) != 0 || !res) {
		return "";
	}

	std::string out_ip;
#ifdef _WIN32
	SOCKET s = socket(AF_INET, SOCK_DGRAM, 0);
	if (s != INVALID_SOCKET) {
#else
	int s = socket(AF_INET, SOCK_DGRAM, 0);
	if (s >= 0) {
#endif
		if (connect(s, res->ai_addr, static_cast<int>(res->ai_addrlen)) == 0) {
			struct sockaddr_in local{};
#ifdef _WIN32
			int len = sizeof(local);
#else
			socklen_t len = sizeof(local);
#endif
			if (getsockname(s, reinterpret_cast<struct sockaddr *>(&local), &len) == 0) {
				char buf[INET_ADDRSTRLEN] = {};
				if (inet_ntop(AF_INET, &local.sin_addr, buf, sizeof(buf))) {
					out_ip = buf;
				}
			}
		}
#ifdef _WIN32
		closesocket(s);
#else
		close(s);
#endif
	}
	freeaddrinfo(res);
	return out_ip;
}

std::string redact_sensitive_lines(const char *p, size_t len) {
	if (!p || len == 0)
		return "";
	std::string s(p, len);
	auto find_ci = [](const std::string &haystack, const char *needle, size_t start) -> size_t {
		const size_t nlen = std::strlen(needle);
		if (nlen == 0 || start + nlen > haystack.size())
			return std::string::npos;
		for (size_t i = start; i + nlen <= haystack.size(); ++i) {
			bool match = true;
			for (size_t j = 0; j < nlen; ++j) {
				if (std::tolower(static_cast<unsigned char>(haystack[i + j])) !=
				    std::tolower(static_cast<unsigned char>(needle[j]))) {
					match = false;
					break;
				}
			}
			if (match)
				return i;
		}
		return std::string::npos;
	};
	static const char *const headers[] = {
		"Authorization:",
		"Proxy-Authorization:"
	};
	for (const char *hdr : headers) {
		const size_t hlen = std::strlen(hdr);
		size_t pos = 0;
		while ((pos = find_ci(s, hdr, pos)) != std::string::npos) {
			size_t line_end = s.find('\n', pos);
			if (line_end == std::string::npos) {
				s.replace(pos + hlen, s.size() - (pos + hlen), " [REDACTED]");
				break;
			}
			s.replace(pos + hlen, line_end - (pos + hlen), " [REDACTED]");
			pos = line_end + 1;
		}
	}
	static const char *const kvs[] = {
		"password=",
		"secret=",
		"pass=",
		"token="
	};
	for (const char *kv : kvs) {
		size_t kvlen = std::strlen(kv);
		size_t pos = 0;
		while ((pos = find_ci(s, kv, pos)) != std::string::npos) {
			size_t val_start = pos + kvlen;
			size_t val_end = s.find_first_of(" \t\r\n;&>\"", val_start);
			if (val_end == std::string::npos)
				val_end = s.size();
			s.replace(val_start, val_end - val_start, "[REDACTED]");
			pos = val_start + 10;
		}
	}
	/* Redact SDES-SRTP inline key material in SDP a=crypto: lines */
	size_t cpos = 0;
	while ((cpos = find_ci(s, "a=crypto:", cpos)) != std::string::npos) {
		size_t line_end = s.find('\n', cpos);
		if (line_end == std::string::npos)
			line_end = s.size();
		size_t inl = find_ci(s, "inline:", cpos);
		if (inl != std::string::npos && inl < line_end) {
			size_t kstart = inl + 7;
			size_t kend = s.find_first_of(" \t\r\n;|", kstart);
			if (kend == std::string::npos || kend > line_end)
				kend = line_end;
			s.replace(kstart, kend - kstart, "[REDACTED]");
			cpos = kstart + 10;
		} else {
			cpos = line_end + 1;
		}
	}
	return s;
}

void format_sa_str(const struct sa *addr, char *dst, size_t dst_size) {
	if (!dst || dst_size == 0)
		return;
	dst[0] = '\0';
	if (!addr || !sa_isset(addr, SA_ALL))
		return;
	re_snprintf(dst, dst_size, "%J", addr);
}

void format_local_rtp_str(const struct sa *laddr, char *dst, size_t dst_size) {
	if (!dst || dst_size == 0)
		return;
	dst[0] = '\0';
	if (!laddr || !sa_isset(laddr, SA_PORT))
		return;
	if (sa_isset(laddr, SA_ADDR)) {
		re_snprintf(dst, dst_size, "%J", laddr);
		return;
	}
	const struct sa *net_addr = net_laddr_af(sa_af(laddr));
	if (net_addr && sa_isset(net_addr, SA_ADDR)) {
		struct sa combined {};
		sa_cpy(&combined, net_addr);
		sa_set_port(&combined, sa_port(laddr));
		re_snprintf(dst, dst_size, "%J", &combined);
	} else {
		re_snprintf(dst, dst_size, "%J", laddr);
	}
}

enum cmd_id {
	CMD_STOP = 1,
	CMD_FORCE_STOP = 2,
	CMD_REGISTER = 3,
	CMD_UNREGISTER = 4,
	CMD_RESET_TRANSPORT = 5,
	CMD_DIAL = 6,
	CMD_ANSWER = 7,
	CMD_HANGUP = 8,
	CMD_HOLD = 9,
	CMD_TRANSFER_BLIND = 10,
	CMD_TRANSFER_ATTENDED = 11,
	CMD_SEND_DTMF = 12,
	CMD_MUTE = 13,
	CMD_SET_AUDIO_DEVICES = 14,
	CMD_SET_SIP_TRACE = 15,
	CMD_GET_CALL_DIAGNOSTICS = 16,
	CMD_SET_MWI_CONFIG = 17,
	CMD_SET_SPEAKER_VOLUME = 18
};

struct core_cmd {
	cmd_id id;
	int account_id;
	uint32_t call_uid;
	uint32_t replace_call_uid;
	int int_arg;
	std::string str_arg;
	std::string str_arg2;
	std::string str_arg3;
	std::string str_arg4;
};

struct owned_account {
	std::string server;
	std::string outbound_proxy;
	std::string user;
	std::string auth_user;
	std::string password;
	std::string display_name;
	tsip_transport_t transport;
	int reg_expires;
	tsip_media_enc_t media_enc;
	std::string tls_ca_file;
};

struct owned_blf {
	int account_id;
	std::string extension;
	int expires;
};

} // namespace

struct tsip_core {
	std::string user_agent;
	std::string bind_addr;
	std::string audio_src_mod;
	std::string audio_play_mod;
	std::string audio_src_dev;
	std::string audio_play_dev;
	std::vector<owned_account> accounts;
	std::vector<owned_blf> blf_contacts;
	std::atomic<bool> log_sip{false};
	tsip_event_callback_t on_event{nullptr};
	void *user_data{nullptr};

	std::thread worker;
	std::atomic<bool> running{false};
	std::atomic<bool> stop_requested{false};
	std::atomic<uint32_t> next_call_uid{1};
	std::mutex state_mutex;
	std::condition_variable state_cv;

	std::mutex cmd_mutex;
	std::deque<core_cmd> cmd_queue;
	struct mqueue *mq{nullptr};

	// Protected by calls_mutex for cross-thread audio error lookups; mutated only on worker thread:
	int current_alloc_account_id{-1};
	std::vector<struct ua *> uas;
	std::vector<bool> had_reg_failure;
	std::vector<bool> mwi_enabled;
	std::vector<std::string> mwi_mailbox;
	std::vector<bool> mwi_unsupported;
	std::vector<struct sipsub *> mwi_subs;
	std::atomic<int> speaker_volume{100};
	std::mutex calls_mutex;
	std::map<uint32_t, struct call *> calls;
	std::map<uint32_t, call_meta> call_metas;
	struct tmr dtmf_tmr{};
	uint32_t dtmf_call_uid{0};
};

static std::mutex g_core_mutex;
static std::atomic<tsip_core *> g_active_core{nullptr};

static void emit_event(tsip_core *core, const tsip_event_t &ev) {
	if (core && core->on_event) {
		core->on_event(&ev, core->user_data);
	}
}

static void emit_app_state(tsip_core *core, tsip_app_state_t st, int err_code) {
	tsip_event_t ev{};
	ev.type = TSIP_EVENT_APP_STATE;
	ev.data.app.state = st;
	ev.data.app.err_code = err_code;
	emit_event(core, ev);
}

static void emit_log(tsip_core *core, int level, const char *msg) {
	tsip_event_t ev{};
	ev.type = TSIP_EVENT_LOG;
	ev.data.log.level = level;
	copy_str(ev.data.log.message, sizeof(ev.data.log.message), msg);
	emit_event(core, ev);
}

static int account_index_for_ua(tsip_core *core, const struct ua *ua) {
	if (!core || !ua)
		return -1;
	for (size_t i = 0; i < core->uas.size(); ++i) {
		if (core->uas[i] == ua)
			return static_cast<int>(i);
	}
	if (core->current_alloc_account_id >= 0)
		return core->current_alloc_account_id;
	return -1;
}

static uint32_t uid_for_call(tsip_core *core, const struct call *call) {
	if (!core || !call)
		return 0;
	std::lock_guard<std::mutex> lock(core->calls_mutex);
	for (const auto &kv : core->calls) {
		if (kv.second == call)
			return kv.first;
	}
	return 0;
}

static struct call *find_call(tsip_core *core, uint32_t uid) {
	if (!core || uid == 0)
		return nullptr;
	std::lock_guard<std::mutex> lock(core->calls_mutex);
	auto it = core->calls.find(uid);
	return (it != core->calls.end()) ? it->second : nullptr;
}

static void on_dtmf_release_tmr(void *arg) {
	tsip_core *core = static_cast<tsip_core *>(arg);
	if (!core || core->dtmf_call_uid == 0)
		return;
	struct call *c = find_call(core, core->dtmf_call_uid);
	core->dtmf_call_uid = 0;
	if (c) {
		call_send_digit(c, 0);
	}
}

static void emit_audio_error(tsip_core *core, uint32_t call_uid, int err_code, int is_capture, const char *msg) {
	tsip_event_t ev{};
	ev.type = TSIP_EVENT_AUDIO_ERROR;
	ev.data.audio_err.call_uid = call_uid;
	ev.data.audio_err.err_code = err_code;
	ev.data.audio_err.is_capture = is_capture;
	copy_str(ev.data.audio_err.message, sizeof(ev.data.audio_err.message), msg);
	emit_event(core, ev);
}

static void emit_transfer_state(tsip_core *core, uint32_t call_uid, tsip_transfer_state_t st, int sip_code, const char *reason) {
	tsip_event_t ev{};
	ev.type = TSIP_EVENT_TRANSFER_STATE;
	ev.data.transfer.call_uid = call_uid;
	ev.data.transfer.state = st;
	ev.data.transfer.sip_code = sip_code;
	copy_str(ev.data.transfer.reason, sizeof(ev.data.transfer.reason), reason);
	emit_event(core, ev);
}

static void process_cmd(tsip_core *core, const core_cmd &cmd) {
	switch (cmd.id) {
	case CMD_STOP:
		emit_log(core, DBG_INFO, "[BLF] Closing subscriptions");
		dialog_info_subscriber_close();
		presence_subscriber_close();
		ua_stop_all(false);
		break;

	case CMD_FORCE_STOP:
		ua_stop_all(true);
		re_cancel();
		break;

	case CMD_REGISTER:
		if (cmd.account_id >= 0 && static_cast<size_t>(cmd.account_id) < core->uas.size() &&
		    core->uas[cmd.account_id]) {
			ua_reregister(core->uas[cmd.account_id]);
		}
		break;

	case CMD_UNREGISTER:
		if (cmd.account_id >= 0 && static_cast<size_t>(cmd.account_id) < core->uas.size() &&
		    core->uas[cmd.account_id]) {
			ua_unregister(core->uas[cmd.account_id]);
		}
		break;

	case CMD_RESET_TRANSPORT:
		uag_reset_transp(true, true);
		emit_log(core, DBG_INFO, "[BLF] Resubscribing contacts (transport reset)");
		dialog_info_subscriber_resubscribe();
		break;

	case CMD_DIAL: {
		std::string dialLog = "[CALL] Dial queued uid=" + std::to_string(cmd.call_uid) +
		                      " acc=" + std::to_string(cmd.account_id) +
		                      " target=" + cmd.str_arg;
		emit_log(core, DBG_INFO, dialLog.c_str());
		if (cmd.account_id >= 0 && static_cast<size_t>(cmd.account_id) < core->uas.size() &&
		    core->uas[cmd.account_id]) {
			struct call *new_call = nullptr;
			int err = ua_connect(core->uas[cmd.account_id], cmd.call_uid, &new_call, nullptr,
			                     cmd.str_arg.c_str(), nullptr, VIDMODE_OFF, nullptr, "");
			if (err == 0 && new_call) {
				std::lock_guard<std::mutex> lock(core->calls_mutex);
				core->calls[cmd.call_uid] = new_call;
				auto &meta = core->call_metas[cmd.call_uid];
				meta.direction = TSIP_CALL_DIR_OUTBOUND;
				if (meta.started_utc_ms == 0)
					meta.started_utc_ms = utc_now_ms();
			} else {
				const uint64_t now = utc_now_ms();
				tsip_event_t ev{};
				ev.type = TSIP_EVENT_CALL_STATE;
				ev.data.call.call_uid = cmd.call_uid;
				ev.data.call.account_id = cmd.account_id;
				ev.data.call.state = TSIP_CALL_CLOSED;
				ev.data.call.direction = TSIP_CALL_DIR_OUTBOUND;
				ev.data.call.disposition = TSIP_CALL_DISP_FAILED;
				ev.data.call.started_utc_ms = now;
				ev.data.call.ended_utc_ms = now;
				std::string msg = "Dial failed (err=" + std::to_string(err) + ")";
				copy_str(ev.data.call.reason, sizeof(ev.data.call.reason), msg.c_str());
				emit_event(core, ev);
			}
		} else {
			const uint64_t now = utc_now_ms();
			tsip_event_t ev{};
			ev.type = TSIP_EVENT_CALL_STATE;
			ev.data.call.call_uid = cmd.call_uid;
			ev.data.call.account_id = cmd.account_id;
			ev.data.call.state = TSIP_CALL_CLOSED;
			ev.data.call.direction = TSIP_CALL_DIR_OUTBOUND;
			ev.data.call.disposition = TSIP_CALL_DISP_FAILED;
			ev.data.call.started_utc_ms = now;
			ev.data.call.ended_utc_ms = now;
			copy_str(ev.data.call.reason, sizeof(ev.data.call.reason), "Dial failed: account unavailable");
			emit_event(core, ev);
		}
		break;
	}

	case CMD_ANSWER: {
		struct call *c = find_call(core, cmd.call_uid);
		if (c) {
			ua_answer(call_get_ua(c), c, nullptr, nullptr, VIDMODE_OFF, nullptr);
		}
		break;
	}

	case CMD_HANGUP: {
		struct call *c = nullptr;
		call_meta meta{};
		{
			std::lock_guard<std::mutex> lock(core->calls_mutex);
			auto it = core->calls.find(cmd.call_uid);
			if (it != core->calls.end()) {
				c = it->second;
				core->calls.erase(it);
			}
			auto mit = core->call_metas.find(cmd.call_uid);
			if (mit != core->call_metas.end()) {
				meta = mit->second;
				core->call_metas.erase(mit);
			}
		}
		if (!c) {
			std::string msg = "[CALL] Local hangup ignored: uid=" + std::to_string(cmd.call_uid) + " already closed";
			emit_log(core, DBG_INFO, msg.c_str());
			break;
		}
		if (core->dtmf_call_uid == cmd.call_uid) {
			tmr_cancel(&core->dtmf_tmr);
			core->dtmf_call_uid = 0;
		}
		struct ua *ua = call_get_ua(c);
		const int acc_id = account_index_for_ua(core, ua);
		const std::string peer = call_peeruri(c) ? call_peeruri(c) : "";
		const std::string peer_disp = call_peername(c) ? call_peername(c) : "";
		const uint16_t scode = static_cast<uint16_t>(cmd.int_arg);
		const std::string reason = !cmd.str_arg.empty()
		                               ? cmd.str_arg
		                               : (scode >= 400 ? "Rejected" : "Local hangup");
		std::string hangupLog = "[CALL] Local hangup signaling uid=" + std::to_string(cmd.call_uid) +
		                        " peer=" + peer +
		                        " code=" + std::to_string(scode) +
		                        " reason=" + reason;
		emit_log(core, DBG_INFO, hangupLog.c_str());

		ua_hangup(ua, c, scode, cmd.str_arg.empty() ? nullptr : cmd.str_arg.c_str());

		const uint64_t now = utc_now_ms();
		tsip_event_t ev{};
		ev.type = TSIP_EVENT_CALL_STATE;
		ev.data.call.call_uid = cmd.call_uid;
		ev.data.call.account_id = acc_id;
		ev.data.call.state = TSIP_CALL_CLOSED;
		ev.data.call.sip_code = scode;
		ev.data.call.direction = meta.direction;
		ev.data.call.disposition = tsip_core_classify_call_outcome_v2(
		    meta.direction, meta.was_offered ? 1 : 0, meta.ever_established ? 1 : 0, 1, scode, reason.c_str());
		ev.data.call.started_utc_ms = (meta.started_utc_ms != 0) ? meta.started_utc_ms : now;
		ev.data.call.connected_utc_ms = meta.connected_utc_ms;
		ev.data.call.ended_utc_ms = now;
		copy_str(ev.data.call.peer, sizeof(ev.data.call.peer), peer.c_str());
		copy_str(ev.data.call.peer_display, sizeof(ev.data.call.peer_display), peer_disp.c_str());
		copy_str(ev.data.call.reason, sizeof(ev.data.call.reason), reason.c_str());
		emit_event(core, ev);

		std::string rmLog = "[CALL] Call removed uid=" + std::to_string(cmd.call_uid) + " (local hangup complete)";
		emit_log(core, DBG_INFO, rmLog.c_str());
		break;
	}

	case CMD_HOLD: {
		struct call *c = find_call(core, cmd.call_uid);
		if (c) {
			call_hold(c, cmd.int_arg != 0);
		}
		break;
	}

	case CMD_TRANSFER_BLIND: {
		struct call *c = find_call(core, cmd.call_uid);
		if (c) {
			int err = call_transfer(c, cmd.str_arg.c_str());
			if (err == 0) {
				emit_transfer_state(core, cmd.call_uid, TSIP_TRANSFER_IN_PROGRESS, 0, "Transfer initiated");
			} else {
				std::string msg = "Transfer failed to start (err=" + std::to_string(err) + ")";
				emit_transfer_state(core, cmd.call_uid, TSIP_TRANSFER_FAILED, 0, msg.c_str());
			}
		}
		break;
	}

	case CMD_TRANSFER_ATTENDED: {
		struct call *c = find_call(core, cmd.call_uid);
		struct call *rc = find_call(core, cmd.replace_call_uid);
		if (c && rc) {
			int err = call_replace_transfer(c, rc);
			if (err == 0) {
				emit_transfer_state(core, cmd.call_uid, TSIP_TRANSFER_IN_PROGRESS, 0, "Attended transfer initiated");
			} else {
				std::string msg = "Attended transfer failed to start (err=" + std::to_string(err) + ")";
				emit_transfer_state(core, cmd.call_uid, TSIP_TRANSFER_FAILED, 0, msg.c_str());
			}
		} else {
			emit_transfer_state(core, cmd.call_uid, TSIP_TRANSFER_FAILED, 0, "Attended transfer unavailable: call not found");
		}
		break;
	}

	case CMD_SEND_DTMF: {
		struct call *c = find_call(core, cmd.call_uid);
		if (c) {
			tmr_cancel(&core->dtmf_tmr);
			if (call_send_digit(c, static_cast<char>(cmd.int_arg)) == 0) {
				core->dtmf_call_uid = cmd.call_uid;
				tmr_start(&core->dtmf_tmr, 120, on_dtmf_release_tmr, core);
			}
		}
		break;
	}

	case CMD_MUTE: {
		struct call *c = find_call(core, cmd.call_uid);
		if (c) {
			struct audio *a = call_audio(c);
			if (a) {
				audio_mute(a, cmd.int_arg != 0);
			}
		}
		break;
	}

	case CMD_SET_AUDIO_DEVICES: {
		if (!cmd.str_arg.empty())
			core->audio_src_mod = cmd.str_arg;
		core->audio_src_dev = cmd.str_arg2;
		if (!cmd.str_arg3.empty())
			core->audio_play_mod = cmd.str_arg3;
		core->audio_play_dev = cmd.str_arg4;

		struct config *cfg = conf_config();
		if (cfg) {
			if (!core->audio_src_mod.empty())
				copy_str(cfg->audio.src_mod, sizeof(cfg->audio.src_mod), core->audio_src_mod.c_str());
			copy_str(cfg->audio.src_dev, sizeof(cfg->audio.src_dev), core->audio_src_dev.c_str());
			if (!core->audio_play_mod.empty())
				copy_str(cfg->audio.play_mod, sizeof(cfg->audio.play_mod), core->audio_play_mod.c_str());
			copy_str(cfg->audio.play_dev, sizeof(cfg->audio.play_dev), core->audio_play_dev.c_str());
		}

		std::vector<std::pair<uint32_t, struct call *>> active;
		{
			std::lock_guard<std::mutex> lock(core->calls_mutex);
			active.assign(core->calls.begin(), core->calls.end());
		}
		for (const auto &kv : active) {
			struct audio *a = call_audio(kv.second);
			if (!a)
				continue;
			const char *smod = cfg ? cfg->audio.src_mod : core->audio_src_mod.c_str();
			const char *sdev = core->audio_src_dev.c_str();
			const char *pmod = cfg ? cfg->audio.play_mod : core->audio_play_mod.c_str();
			const char *pdev = core->audio_play_dev.c_str();

			audio_set_tx_device(a, smod, sdev);
			int tx_err = audio_set_source(a, smod, sdev);
			if (tx_err != 0) {
				std::string msg = "Microphone failed to initialize (" + std::string(smod) + ": err=" + std::to_string(tx_err) + ")";
				emit_audio_error(core, kv.first, tx_err, 1, msg.c_str());
			} else {
				emit_audio_error(core, kv.first, 0, 1, "Microphone active");
			}

			audio_set_rx_device(a, pmod, pdev);
			int rx_err = audio_set_player(a, pmod, pdev);
			if (rx_err != 0) {
				std::string msg = "Speaker failed to initialize (" + std::string(pmod) + ": err=" + std::to_string(rx_err) + ")";
				emit_audio_error(core, kv.first, rx_err, 0, msg.c_str());
			} else {
				emit_audio_error(core, kv.first, 0, 0, "Speaker active");
			}
		}
		break;
	}

	case CMD_SET_SIP_TRACE:
		core->log_sip.store(cmd.int_arg != 0, std::memory_order_release);
		ua_log_messages(cmd.int_arg != 0, false);
		break;

	case CMD_GET_CALL_DIAGNOSTICS: {
		struct call *c = find_call(core, cmd.call_uid);
		if (!c)
			break;
		tsip_event_t ev{};
		ev.type = TSIP_EVENT_CALL_DIAGNOSTICS;
		ev.data.diag.call_uid = cmd.call_uid;

		struct rtp_summary sum{};
		if (call_rtp_summary(c, &sum) == 0) {
			ev.data.diag.tx_packets = sum.tx_packets;
			ev.data.diag.rx_packets = sum.rx_packets;
			ev.data.diag.tx_bytes = sum.tx_bytes;
			ev.data.diag.rx_bytes = sum.rx_bytes;
			ev.data.diag.rtcp_valid = sum.rtcp_valid ? 1 : 0;
			ev.data.diag.rx_lost = sum.rtcp_rx_lost;
			ev.data.diag.tx_lost = sum.rtcp_tx_lost;
			ev.data.diag.rx_jitter_us = sum.rtcp_rx_jitter_us;
			ev.data.diag.tx_jitter_us = sum.rtcp_tx_jitter_us;
			ev.data.diag.jbuf_lost = sum.jbuf_valid ? sum.jbuf_lost : 0;
		}

		struct audio *a = call_audio(c);
		if (a) {
			copy_str(ev.data.diag.tx_codec, sizeof(ev.data.diag.tx_codec), audio_get_tx_aucodec_name(a));
			copy_str(ev.data.diag.rx_codec, sizeof(ev.data.diag.rx_codec), audio_get_rx_aucodec_name(a));
			ev.data.diag.tx_audio_active = audio_has_active_source(a) ? 1 : 0;
			ev.data.diag.rx_audio_active = audio_has_active_player(a) ? 1 : 0;
			struct stream *st = audio_strm(a);
			if (st) {
				format_local_rtp_str(stream_laddr(st), ev.data.diag.local_rtp, sizeof(ev.data.diag.local_rtp));
				struct sdp_media *sdp = stream_sdpmedia(st);
				if (sdp) {
					format_sa_str(sdp_media_raddr(sdp), ev.data.diag.remote_rtp, sizeof(ev.data.diag.remote_rtp));
				}
			}
		}
		emit_event(core, ev);
		break;
	}

	case CMD_SET_MWI_CONFIG: {
		const int acc_id = cmd.account_id;
		if (acc_id >= 0 && static_cast<size_t>(acc_id) < core->uas.size()) {
			core->mwi_enabled[acc_id] = (cmd.int_arg != 0);
			core->mwi_mailbox[acc_id] = cmd.str_arg;
			core->mwi_unsupported[acc_id] = false;
			if (core->mwi_subs[acc_id]) {
				core->mwi_subs[acc_id] = static_cast<struct sipsub *>(mem_deref(core->mwi_subs[acc_id]));
			}
			if (core->mwi_enabled[acc_id] && core->uas[acc_id] && ua_isregistered(core->uas[acc_id])) {
				// Will be subscribed via mwi_subscribe_account below
				extern void tsip_mwi_subscribe_account(tsip_core *c, int id);
				tsip_mwi_subscribe_account(core, acc_id);
			}
		}
		break;
	}

	case CMD_SET_SPEAKER_VOLUME: {
		int vol = cmd.int_arg;
		if (vol < 0) vol = 0;
		if (vol > 100) vol = 100;
		core->speaker_volume.store(vol, std::memory_order_relaxed);
#ifdef _WIN32
		wasapi_set_play_volume(vol);
#endif
		break;
	}
	}
}

struct mwi_sub_ctx {
	tsip_core *core;
	int account_id;
};

static void emit_mwi_info(tsip_core *core, int account_id, const tsip_mwi_info_t &info) {
	tsip_event_t ev{};
	ev.type = TSIP_EVENT_MWI_STATE;
	ev.data.mwi.account_id = account_id;
	ev.data.mwi.supported = info.supported;
	ev.data.mwi.messages_waiting = info.messages_waiting;
	ev.data.mwi.voice_new = info.voice_new;
	ev.data.mwi.voice_old = info.voice_old;
	ev.data.mwi.voice_urgent_new = info.voice_urgent_new;
	ev.data.mwi.voice_urgent_old = info.voice_urgent_old;
	copy_str(ev.data.mwi.account_uri, sizeof(ev.data.mwi.account_uri), info.account_uri);
	copy_str(ev.data.mwi.status_text, sizeof(ev.data.mwi.status_text), info.status_text);
	emit_event(core, ev);
}

static void handle_mwi_notify_msg(tsip_core *core, int account_id, const struct sip_msg *msg) {
	if (!core || !msg)
		return;
	const char *body = nullptr;
	size_t len = 0;
	if (msg->mb && mbuf_get_left(msg->mb) > 0) {
		body = reinterpret_cast<const char *>(mbuf_buf(msg->mb));
		len = mbuf_get_left(msg->mb);
	}
	tsip_mwi_info_t info{};
	if (tsip_core_parse_mwi_body(body, len, &info) == 0) {
		info.account_id = account_id;
		emit_mwi_info(core, account_id, info);
	} else {
		tsip_mwi_info_t unsupported{};
		unsupported.account_id = account_id;
		unsupported.supported = 0;
		copy_str(unsupported.status_text, sizeof(unsupported.status_text), "Malformed or empty MWI NOTIFY body");
		emit_mwi_info(core, account_id, unsupported);
	}
}

extern "C" {

static int mwi_auth_handler(char **username, char **password, const char *realm, void *arg) {
	struct account *acc = static_cast<struct account *>(arg);
	return account_auth(acc, username, password, realm);
}

static void mwi_notify_handler(struct sip *sip, const struct sip_msg *msg, bool termconf, void *arg) {
	(void)termconf;
	mwi_sub_ctx *ctx = static_cast<mwi_sub_ctx *>(arg);
	if (ctx && ctx->core) {
		handle_mwi_notify_msg(ctx->core, ctx->account_id, msg);
	}
	(void)sip_treply(nullptr, sip, msg, 200, "OK");
}

static void mwi_close_handler(int err, const struct sip_msg *msg,
                              const struct sipevent_substate *substate, void *arg) {
	(void)substate;
	mwi_sub_ctx *ctx = static_cast<mwi_sub_ctx *>(arg);
	if (!ctx)
		return;
	tsip_core *core = ctx->core;
	int acc_id = ctx->account_id;
	if (core && acc_id >= 0 && static_cast<size_t>(acc_id) < core->mwi_subs.size()) {
		core->mwi_subs[acc_id] = nullptr;
		int scode = (!err && msg) ? static_cast<int>(msg->scode) : 0;
		if (scode == 405 || scode == 489 || scode == 501 || scode == 403 || scode == 404) {
			core->mwi_unsupported[acc_id] = true;
			tsip_mwi_info_t info{};
			info.account_id = acc_id;
			info.supported = 0;
			std::snprintf(info.status_text, sizeof(info.status_text),
			              "MWI unsupported or rejected by PBX (SIP %d)", scode);
			emit_mwi_info(core, acc_id, info);
		}
	}
	delete ctx;
}

static int mwi_unsolicited_handler(struct sipevent_sock *sock, const struct sip_msg *msg) {
	(void)sock;
	tsip_core *core = g_active_core.load(std::memory_order_acquire);
	if (core && msg) {
		int acc_id = 0;
		for (size_t i = 0; i < core->accounts.size(); ++i) {
			if (!core->accounts[i].user.empty() && msg->to.uri.user.l > 0) {
				if (core->accounts[i].user.size() == msg->to.uri.user.l &&
				    std::strncmp(core->accounts[i].user.c_str(), msg->to.uri.user.p, msg->to.uri.user.l) == 0) {
					acc_id = static_cast<int>(i);
					break;
				}
			}
		}
		handle_mwi_notify_msg(core, acc_id, msg);
	}
	(void)sip_treply(nullptr, uag_sip(), msg, 200, "OK");
	return 0;
}

} // extern "C"

void tsip_mwi_subscribe_account(tsip_core *core, int acc_id) {
	if (!core || acc_id < 0 || static_cast<size_t>(acc_id) >= core->uas.size())
		return;
	if (!core->mwi_enabled[acc_id] || core->mwi_unsupported[acc_id])
		return;
	struct ua *ua = core->uas[acc_id];
	if (!ua)
		return;
	if (core->mwi_subs[acc_id]) {
		core->mwi_subs[acc_id] = static_cast<struct sipsub *>(mem_deref(core->mwi_subs[acc_id]));
	}
	const char *target = ua_aor(ua);
	std::string target_buf;
	if (!core->mwi_mailbox[acc_id].empty()) {
		const std::string &mb = core->mwi_mailbox[acc_id];
		if (mb.find("sip:") == 0 || mb.find("sips:") == 0) {
			target_buf = mb;
		} else {
			target_buf = "sip:" + mb + "@" + core->accounts[acc_id].server +
			             ";transport=" + transport_str(core->accounts[acc_id].transport);
		}
		target = target_buf.c_str();
	}
	const char *routev[1];
	routev[0] = ua_outbound(ua);
	mwi_sub_ctx *ctx = new mwi_sub_ctx{core, acc_id};
	int err = sipevent_subscribe(&core->mwi_subs[acc_id], uag_sipevent_sock(),
	                             target, nullptr, ua_aor(ua), "message-summary",
	                             nullptr, nullptr, 600, ua_cuser(ua),
	                             routev, routev[0] ? 1 : 0,
	                             mwi_auth_handler, ua_prm(ua), true, nullptr,
	                             mwi_notify_handler, mwi_close_handler, ctx,
	                             "Accept: application/simple-message-summary\r\n");
	if (err) {
		delete ctx;
		core->mwi_subs[acc_id] = nullptr;
		tsip_mwi_info_t info{};
		info.account_id = acc_id;
		info.supported = 0;
		std::snprintf(info.status_text, sizeof(info.status_text), "MWI subscribe error (%d)", err);
		emit_mwi_info(core, acc_id, info);
	}
}

extern "C" {

static void on_re_print(int level, const char *p) {
	tsip_core *core = g_active_core.load(std::memory_order_acquire);
	if (core && p && p[0]) {
		std::string msg = redact_sensitive_lines(p, std::strlen(p));
		emit_log(core, level, msg.c_str());
	}
}

static void on_re_dbg(int level, const char *p, size_t len, void *arg) {
	(void)arg;
	tsip_core *core = g_active_core.load(std::memory_order_acquire);
	if (core && p && len > 0) {
		std::string msg = redact_sensitive_lines(p, len);
		emit_log(core, level, msg.c_str());
	}
}

static int blf_priority(enum dialog_info_status s) {
	switch (s) {
	case DIALOG_INFO_EARLY: return 3;
	case DIALOG_INFO_CONFIRMED: return 2;
	case DIALOG_INFO_TERMINATED: return 1;
	default: return 0;
	}
}

static int on_dialog_info(int id, const struct dialog_data *ddata, unsigned int ddata_cnt) {
	tsip_core *core = g_active_core.load(std::memory_order_acquire);
	if (!core || id < 0 || static_cast<size_t>(id) >= core->blf_contacts.size())
		return 0;

	tsip_event_t ev{};
	ev.type = TSIP_EVENT_BLF_STATE;
	ev.data.blf.contact_id = id;
	copy_str(ev.data.blf.extension, sizeof(ev.data.blf.extension), core->blf_contacts[id].extension.c_str());
	ev.data.blf.state = TSIP_BLF_UNKNOWN;
	ev.data.blf.direction = TSIP_BLF_DIR_UNKNOWN;

	if (ddata && ddata_cnt > 0) {
		const struct dialog_data *best = &ddata[0];
		for (unsigned int i = 1; i < ddata_cnt; ++i) {
			if (blf_priority(ddata[i].status) > blf_priority(best->status)) {
				best = &ddata[i];
			}
		}

		switch (best->status) {
		case DIALOG_INFO_TERMINATED:
			ev.data.blf.state = TSIP_BLF_TERMINATED;
			break;
		case DIALOG_INFO_EARLY:
			ev.data.blf.state = TSIP_BLF_EARLY;
			break;
		case DIALOG_INFO_CONFIRMED:
			ev.data.blf.state = TSIP_BLF_CONFIRMED;
			break;
		case DIALOG_INFO_UNKNOWN:
		default:
			ev.data.blf.state = TSIP_BLF_UNKNOWN;
			break;
		}
		if (best->direction == DIALOG_INFO_DIR_INITIATOR)
			ev.data.blf.direction = TSIP_BLF_DIR_INITIATOR;
		else if (best->direction == DIALOG_INFO_DIR_RECIPIENT)
			ev.data.blf.direction = TSIP_BLF_DIR_RECIPIENT;
		copy_str(ev.data.blf.remote_identity, sizeof(ev.data.blf.remote_identity), best->identity);
		copy_str(ev.data.blf.remote_display, sizeof(ev.data.blf.remote_display), best->identity_display);
	}

	{
		std::string coreLog = "[BLF] Core emit id=" + std::to_string(id) +
		                      " ext=" + ev.data.blf.extension +
		                      " cnt=" + std::to_string(ddata_cnt) +
		                      " state=" + std::to_string(static_cast<int>(ev.data.blf.state)) +
		                      " dir=" + std::to_string(static_cast<int>(ev.data.blf.direction));
		emit_log(core, DBG_INFO, coreLog.c_str());
	}
	emit_event(core, ev);
	return 0;
}

static int on_presence(int id, enum presence_status status, const char *note) {
	tsip_core *core = g_active_core.load(std::memory_order_acquire);
	if (!core || id < 0 || static_cast<size_t>(id) >= core->blf_contacts.size())
		return 0;

	tsip_event_t ev{};
	ev.type = TSIP_EVENT_BLF_STATE;
	ev.data.blf.contact_id = id;
	copy_str(ev.data.blf.extension, sizeof(ev.data.blf.extension), core->blf_contacts[id].extension.c_str());
	ev.data.blf.direction = TSIP_BLF_DIR_UNKNOWN;

	switch (status) {
	case PRESENCE_OPEN:
		ev.data.blf.state = TSIP_BLF_TERMINATED;
		break;
	case PRESENCE_BUSY:
		ev.data.blf.state = TSIP_BLF_CONFIRMED;
		break;
	case PRESENCE_CLOSED:
		ev.data.blf.state = TSIP_BLF_OFFLINE;
		break;
	case PRESENCE_UNKNOWN:
	default:
		ev.data.blf.state = TSIP_BLF_UNKNOWN;
		break;
	}

	if (note && note[0]) {
		copy_str(ev.data.blf.remote_display, sizeof(ev.data.blf.remote_display), note);
	}

	emit_event(core, ev);
	return 0;
}

static void on_ua_event(struct ua *ua, enum ua_event ev_type,
                        struct call *call, const char *prm, void *arg) {
	tsip_core *core = static_cast<tsip_core *>(arg);
	if (!core)
		return;

	const int account_id = account_index_for_ua(core, ua);

	switch (ev_type) {
	case UA_EVENT_REGISTERING:
	case UA_EVENT_REGISTER_OK:
	case UA_EVENT_REGISTER_FAIL:
	case UA_EVENT_UNREGISTERING:
	case UA_EVENT_UNREGISTER_OK:
	case UA_EVENT_UNREGISTER_FAIL: {
		tsip_event_t ev{};
		ev.type = TSIP_EVENT_REG_STATE;
		ev.data.reg.account_id = account_id;
		if (ev_type == UA_EVENT_REGISTERING)
			ev.data.reg.state = TSIP_REG_REGISTERING;
		else if (ev_type == UA_EVENT_REGISTER_OK)
			ev.data.reg.state = TSIP_REG_REGISTER_OK;
		else if (ev_type == UA_EVENT_REGISTER_FAIL)
			ev.data.reg.state = TSIP_REG_REGISTER_FAIL;
		else if (ev_type == UA_EVENT_UNREGISTERING)
			ev.data.reg.state = TSIP_REG_UNREGISTERING;
		else if (ev_type == UA_EVENT_UNREGISTER_OK)
			ev.data.reg.state = TSIP_REG_UNREGISTER_OK;
		else
			ev.data.reg.state = TSIP_REG_UNREGISTER_FAIL;
		if (prm && prm[0] >= '0' && prm[0] <= '9') {
			ev.data.reg.sip_code = std::atoi(prm);
		}
		copy_str(ev.data.reg.reason, sizeof(ev.data.reg.reason), prm);
		emit_event(core, ev);

		if (account_id >= 0 && static_cast<size_t>(account_id) < core->had_reg_failure.size()) {
			if (ev_type == UA_EVENT_REGISTER_FAIL) {
				core->had_reg_failure[account_id] = true;
			} else if (ev_type == UA_EVENT_REGISTER_OK) {
				const bool recovered = core->had_reg_failure[account_id];
				if (recovered) {
					core->had_reg_failure[account_id] = false;
					emit_log(core, DBG_INFO, "[BLF] Resubscribing contacts (registration recovered)");
					dialog_info_subscriber_resubscribe();
				}
				if (static_cast<size_t>(account_id) < core->mwi_enabled.size() &&
				    core->mwi_enabled[account_id] && (recovered || !core->mwi_subs[account_id])) {
					core->mwi_unsupported[account_id] = false;
					tsip_mwi_subscribe_account(core, account_id);
				}
			}
		}
		break;
	}

	case UA_EVENT_AUDIO_ERROR: {
		uint32_t call_uid = call ? call_get_uid(call) : 0;
		if (call_uid == 0)
			call_uid = uid_for_call(core, call);
		int err_code = 0;
		const char *msg = prm ? prm : "Audio error";
		if (prm) {
			const char *comma = std::strchr(prm, ',');
			err_code = std::atoi(prm);
			if (comma && comma[1])
				msg = comma + 1;
		}
		int is_cap = (err_code == E_AUDIO_SOURCE_DEV_OPEN_ERROR ||
		              std::strstr(msg, "capture") != nullptr ||
		              std::strstr(msg, "source") != nullptr) ? 1 : 0;
		emit_audio_error(core, call_uid, err_code, is_cap, msg);
		break;
	}

	case UA_EVENT_CALL_TRANSFER_FAILED: {
		uint32_t call_uid = call ? call_get_uid(call) : 0;
		if (call_uid == 0)
			call_uid = uid_for_call(core, call);
		int sip_code = (prm && prm[0] >= '0' && prm[0] <= '9') ? std::atoi(prm) : 0;
		emit_transfer_state(core, call_uid, TSIP_TRANSFER_FAILED, sip_code, prm ? prm : "Transfer failed");
		break;
	}

	case UA_EVENT_CALL_INCOMING:
	case UA_EVENT_CALL_OUTGOING:
	case UA_EVENT_CALL_TRYING:
	case UA_EVENT_CALL_RINGING:
	case UA_EVENT_CALL_PROGRESS:
	case UA_EVENT_CALL_ESTABLISHED:
	case UA_EVENT_CALL_CLOSED:
	case UA_EVENT_CALL_TRANSFER:
	case UA_EVENT_CALL_TRANSFER_OOD: {
		uint32_t call_uid = call ? call_get_uid(call) : 0;
		if (call_uid == 0) {
			call_uid = uid_for_call(core, call);
		}
		if (call_uid == 0 && (ev_type == UA_EVENT_CALL_INCOMING || ev_type == UA_EVENT_CALL_OUTGOING) && call != nullptr) {
			call_uid = core->next_call_uid.fetch_add(1);
			call_set_uid(call, call_uid);
		}
		if (call_uid == 0)
			break;
		call_meta meta{};
		if (call != nullptr && ev_type != UA_EVENT_CALL_CLOSED) {
			std::lock_guard<std::mutex> lock(core->calls_mutex);
			core->calls[call_uid] = call;
			auto &m = core->call_metas[call_uid];
			if (m.direction == TSIP_CALL_DIR_UNKNOWN) {
				if (ev_type == UA_EVENT_CALL_INCOMING)
					m.direction = TSIP_CALL_DIR_INBOUND;
				else if (ev_type == UA_EVENT_CALL_OUTGOING)
					m.direction = TSIP_CALL_DIR_OUTBOUND;
			}
			if (ev_type == UA_EVENT_CALL_INCOMING) {
				m.was_offered = true;
			} else if (ev_type == UA_EVENT_CALL_RINGING && m.direction == TSIP_CALL_DIR_INBOUND) {
				m.was_offered = true;
			}
			if (m.started_utc_ms == 0) {
				m.started_utc_ms = utc_now_ms();
			}
			if (ev_type == UA_EVENT_CALL_ESTABLISHED) {
				m.ever_established = true;
				if (m.connected_utc_ms == 0) {
					m.connected_utc_ms = utc_now_ms();
				}
			}
			meta = m;
		}

		if (ev_type == UA_EVENT_CALL_CLOSED && prm && std::strstr(prm, "Call transfered") != nullptr) {
			emit_transfer_state(core, call_uid, TSIP_TRANSFER_SUCCEEDED, 200, prm);
		}

		tsip_event_t ev{};
		ev.type = TSIP_EVENT_CALL_STATE;
		ev.data.call.call_uid = call_uid;
		ev.data.call.account_id = account_id;
		ev.data.call.sip_code = call ? call_scode(call) : 0;
		ev.data.call.direction = meta.direction;
		ev.data.call.started_utc_ms = meta.started_utc_ms;
		ev.data.call.connected_utc_ms = meta.connected_utc_ms;
		copy_str(ev.data.call.peer, sizeof(ev.data.call.peer), call ? call_peeruri(call) : "");
		copy_str(ev.data.call.peer_display, sizeof(ev.data.call.peer_display), call ? call_peername(call) : "");
		copy_str(ev.data.call.reason, sizeof(ev.data.call.reason), prm);

		switch (ev_type) {
		case UA_EVENT_CALL_INCOMING:
			ev.data.call.state = TSIP_CALL_INCOMING;
			break;
		case UA_EVENT_CALL_OUTGOING:
			ev.data.call.state = TSIP_CALL_OUTGOING;
			break;
		case UA_EVENT_CALL_TRYING:
			ev.data.call.state = TSIP_CALL_TRYING;
			break;
		case UA_EVENT_CALL_RINGING:
			ev.data.call.state = TSIP_CALL_RINGING;
			break;
		case UA_EVENT_CALL_PROGRESS:
			ev.data.call.state = TSIP_CALL_PROGRESS;
			break;
		case UA_EVENT_CALL_ESTABLISHED:
			ev.data.call.state = TSIP_CALL_ESTABLISHED;
			break;
		case UA_EVENT_CALL_TRANSFER:
			ev.data.call.state = TSIP_CALL_TRANSFER;
			break;
		case UA_EVENT_CALL_TRANSFER_OOD:
			ev.data.call.state = TSIP_CALL_TRANSFER_OOD;
			break;
		case UA_EVENT_CALL_CLOSED:
		default: {
			ev.data.call.state = TSIP_CALL_CLOSED;
			if (core->dtmf_call_uid == call_uid) {
				tmr_cancel(&core->dtmf_tmr);
				core->dtmf_call_uid = 0;
			}
			size_t erased = 0;
			{
				std::lock_guard<std::mutex> lock(core->calls_mutex);
				erased = core->calls.erase(call_uid);
				auto mit = core->call_metas.find(call_uid);
				if (mit != core->call_metas.end()) {
					meta = mit->second;
					core->call_metas.erase(mit);
				}
			}
			if (erased == 0) {
				return;
			}
			const uint64_t now = utc_now_ms();
			ev.data.call.direction = meta.direction;
			ev.data.call.started_utc_ms = (meta.started_utc_ms != 0) ? meta.started_utc_ms : now;
			ev.data.call.connected_utc_ms = meta.connected_utc_ms;
			ev.data.call.ended_utc_ms = now;
			ev.data.call.disposition = tsip_core_classify_call_outcome_v2(
			    meta.direction, meta.was_offered ? 1 : 0, meta.ever_established ? 1 : 0, 0, ev.data.call.sip_code, prm);
			{
				std::string rmLog = "[CALL] Call removed uid=" + std::to_string(call_uid) +
				                    " (remote/protocol close, reason=" + (prm ? prm : "") + ")";
				emit_log(core, DBG_INFO, rmLog.c_str());
			}
			break;
		}
		}
		emit_event(core, ev);
		break;
	}

	default:
		break;
	}
}

static void on_mqueue_cmd(int id, void *data, void *arg) {
	(void)id;
	(void)data;
	tsip_core *core = static_cast<tsip_core *>(arg);
	if (!core)
		return;

	for (;;) {
		core_cmd cmd{};
		{
			std::lock_guard<std::mutex> lock(core->cmd_mutex);
			if (core->cmd_queue.empty())
				break;
			cmd = std::move(core->cmd_queue.front());
			core->cmd_queue.pop_front();
		}
		process_cmd(core, cmd);
	}
}

static void on_re_signal(int sig) {
	(void)sig;
	ua_stop_all(true);
}

} // extern "C"

static int build_aor(const owned_account &acc, std::string &out_aor) {
	if (acc.server.empty() || acc.user.empty())
		return EINVAL;
#if !(defined(TSIP_HAS_TLS_SRTP) && TSIP_HAS_TLS_SRTP)
	if (acc.transport == TSIP_TRANSPORT_TLS || acc.media_enc != TSIP_MEDIA_ENC_NONE)
		return ENOTSUP;
#endif

	out_aor.clear();
	if (!acc.display_name.empty()) {
		out_aor += "\"";
		out_aor += acc.display_name;
		out_aor += "\" ";
	}
	out_aor += "<sip:";
	out_aor += acc.user;
	out_aor += "@";
	out_aor += acc.server;
	out_aor += ";transport=";
	out_aor += transport_str(acc.transport);
	out_aor += ">";

	if (!acc.auth_user.empty() && acc.auth_user != acc.user) {
		out_aor += ";auth_user=";
		out_aor += acc.auth_user;
	}
	if (!acc.outbound_proxy.empty()) {
		out_aor += ";outbound=\"";
		if (acc.outbound_proxy.find("sip:") == std::string::npos) {
			out_aor += "sip:";
		}
		out_aor += acc.outbound_proxy;
		if (acc.outbound_proxy.find("transport=") == std::string::npos) {
			out_aor += ";transport=";
			out_aor += transport_str(acc.transport);
		}
		out_aor += "\"";
	}
	if (acc.reg_expires >= 0) {
		out_aor += ";regint=";
		out_aor += std::to_string(acc.reg_expires);
	}
	if (acc.media_enc == TSIP_MEDIA_ENC_SRTP_OPTIONAL) {
		out_aor += ";mediaenc=srtp";
	} else if (acc.media_enc == TSIP_MEDIA_ENC_SRTP_MANDATORY) {
		out_aor += ";mediaenc=srtp-mand";
	}
	return 0;
}

static void worker_main(tsip_core *core) {
	int err = libre_init();
	if (err) {
		emit_app_state(core, TSIP_APP_INIT_FAILED, err);
		core->running = false;
		return;
	}

	print_handler_set(on_re_print);
	dbg_init(DBG_INFO, DBG_NONE);
	dbg_handler_set(on_re_dbg, nullptr);

	struct config *cfg = conf_config();
	cfg->sip.local[0] = '\0';
	cfg->audio.src_dev[0] = '\0';
	cfg->audio.play_dev[0] = '\0';

	std::string effective_bind = core->bind_addr;
	if (effective_bind.empty() && !core->accounts.empty() && !core->accounts[0].server.empty()) {
		std::string auto_ip = resolve_default_route_ip(core->accounts[0].server);
		if (!auto_ip.empty()) {
			effective_bind = auto_ip + ":0";
		}
	}
	if (!effective_bind.empty()) {
		copy_str(cfg->sip.local, sizeof(cfg->sip.local), effective_bind.c_str());
	}
#ifdef _WIN32
	const char *default_play = "wasapi";
	const char *default_src = "wasapi";
#else
	const char *default_play = "nullaudio";
	const char *default_src = "nullaudio";
#endif
	const char *src_mod = core->audio_src_mod.empty() ? default_src : core->audio_src_mod.c_str();
	const char *play_mod = core->audio_play_mod.empty() ? default_play : core->audio_play_mod.c_str();
	copy_str(cfg->audio.src_mod, sizeof(cfg->audio.src_mod), src_mod);
	copy_str(cfg->audio.play_mod, sizeof(cfg->audio.play_mod), play_mod);
	copy_str(cfg->audio.src_dev, sizeof(cfg->audio.src_dev), core->audio_src_dev.c_str());
	copy_str(cfg->audio.play_dev, sizeof(cfg->audio.play_dev), core->audio_play_dev.c_str());

	tmr_init(&core->dtmf_tmr);

#if defined(TSIP_HAS_TLS_SRTP) && TSIP_HAS_TLS_SRTP
	cfg->sip.verify_server = true;
	cfg->sip.use_windows_root_ca_store = true;
	cfg->sip.cafile[0] = '\0';
	for (const auto &acc : core->accounts) {
		if (!acc.tls_ca_file.empty()) {
			copy_str(cfg->sip.cafile, sizeof(cfg->sip.cafile), acc.tls_ca_file.c_str());
			break;
		}
	}
	const bool enable_tls = true;
#else
	const bool enable_tls = false;
#endif

	err = ua_init(core->user_agent.c_str(), true, true, enable_tls, false, false);
	if (err) {
		print_handler_set(nullptr);
		dbg_handler_set(nullptr, nullptr);
		emit_app_state(core, TSIP_APP_INIT_FAILED, err);
		libre_close();
		core->running = false;
		return;
	}
	ua_log_messages(core->log_sip.load(std::memory_order_acquire), false);

	uag_event_register(on_ua_event, core);

	{
		std::lock_guard<std::mutex> lock(core->cmd_mutex);
		err = mqueue_alloc(&core->mq, on_mqueue_cmd, core);
	}
	if (err) {
		print_handler_set(nullptr);
		dbg_handler_set(nullptr, nullptr);
		emit_app_state(core, TSIP_APP_INIT_FAILED, err);
		ua_close();
		libre_close();
		core->running = false;
		return;
	}

	for (const struct mod_export **mp = mod_table; *mp != nullptr; ++mp) {
		struct pl modname;
		pl_set_str(&modname, (*mp)->name);
		if (std::strcmp((*mp)->name, "dialog-info") != 0 &&
		    std::strcmp((*mp)->name, "presence") != 0) {
			load_module2(nullptr, &modname);
		}
	}

	core->uas.assign(core->accounts.size(), nullptr);
	core->had_reg_failure.assign(core->accounts.size(), false);
	core->mwi_enabled.assign(core->accounts.size(), false);
	core->mwi_mailbox.assign(core->accounts.size(), "");
	core->mwi_unsupported.assign(core->accounts.size(), false);
	core->mwi_subs.assign(core->accounts.size(), nullptr);
	sipevent_register_unsolicited_handler("message-summary", mwi_unsolicited_handler);
	for (size_t i = 0; i < core->accounts.size(); ++i) {
		std::string aor;
		int aor_err = build_aor(core->accounts[i], aor);
		if (aor_err == ENOTSUP) {
			emit_log(core, DBG_ERR, "TLS/SRTP is not enabled in this build (OpenSSL 3.x+ required)");
			continue;
		}
		if (aor_err != 0)
			continue;
		struct ua *ua = nullptr;
		core->current_alloc_account_id = static_cast<int>(i);
		err = ua_alloc(&ua, aor.c_str(), core->accounts[i].password.c_str(), nullptr);
		core->current_alloc_account_id = -1;
		if (err == 0 && ua) {
			core->uas[i] = ua;
		} else {
			emit_log(core, DBG_ERR, "ua_alloc failed");
		}
	}

	list_flush(contact_list());
	std::string blfSubList;
	size_t blfSubCount = 0;
	for (size_t i = 0; i < core->blf_contacts.size(); ++i) {
		const owned_blf &b = core->blf_contacts[i];
		if (b.account_id < 0 || static_cast<size_t>(b.account_id) >= core->uas.size())
			continue;
		struct ua *ua = core->uas[b.account_id];
		if (!ua || b.extension.empty())
			continue;

		const owned_account &acc = core->accounts[b.account_id];
		std::string addr;
		if (b.extension.find("sip:") != std::string::npos) {
			addr = "<" + b.extension + ">";
		} else {
			addr = "<sip:" + b.extension + "@" + acc.server +
			       ";transport=" + transport_str(acc.transport) + ">";
		}
		int exp = (b.expires > 0) ? b.expires : 3600;
		addr += ";dlginfo=p2p;dlginfo_expires=" + std::to_string(exp);

		struct pl pl_addr;
		pl_set_str(&pl_addr, addr.c_str());
		struct contact *c = nullptr;
		if (contact_add(&c, &pl_addr, static_cast<int>(i), on_dialog_info, on_presence) == 0 && c) {
			contact_set_ua(c, ua);
			if (!blfSubList.empty())
				blfSubList += ",";
			blfSubList += b.extension;
			++blfSubCount;
		}
	}
	if (blfSubCount > 0) {
		std::string blfLog = "[BLF] Subscribing " + std::to_string(blfSubCount) + " contact(s): " + blfSubList;
		emit_log(core, DBG_INFO, blfLog.c_str());
	}

	struct pl modname;
	pl_set_str(&modname, "dialog-info");
	load_module2(nullptr, &modname);

	emit_app_state(core, TSIP_APP_STARTED, 0);

	if (!core->stop_requested.load()) {
		re_main(on_re_signal, nullptr);
	}

	tmr_cancel(&core->dtmf_tmr);
	core->dtmf_call_uid = 0;
	for (size_t i = 0; i < core->mwi_subs.size(); ++i) {
		if (core->mwi_subs[i]) {
			core->mwi_subs[i] = static_cast<struct sipsub *>(mem_deref(core->mwi_subs[i]));
		}
	}
	core->mwi_subs.clear();
	core->mwi_enabled.clear();
	core->mwi_mailbox.clear();
	core->mwi_unsupported.clear();
	sipevent_reset_unsolicited_handlers();
	dialog_info_subscriber_close();
	presence_subscriber_close();
	{
		std::lock_guard<std::mutex> lock(core->cmd_mutex);
		core->mq = static_cast<struct mqueue *>(mem_deref(core->mq));
		core->cmd_queue.clear();
	}
	{
		std::lock_guard<std::mutex> lock(core->calls_mutex);
		core->calls.clear();
		core->call_metas.clear();
	}
	core->uas.clear();
	core->had_reg_failure.clear();
	list_flush(contact_list());
	ua_close();
	mod_close();
	libre_close();
	print_handler_set(nullptr);
	dbg_handler_set(nullptr, nullptr);

	{
		std::lock_guard<std::mutex> lock(core->state_mutex);
		core->running = false;
	}
	core->state_cv.notify_all();
	emit_app_state(core, TSIP_APP_STOPPED, 0);
}

static int enqueue_cmd(tsip_core *core, core_cmd cmd) {
	if (!core)
		return EINVAL;
	std::lock_guard<std::mutex> lock(core->cmd_mutex);
	if (!core->mq)
		return ENOTCONN;
	core->cmd_queue.push_back(std::move(cmd));
	int err = mqueue_push(core->mq, static_cast<int>(cmd.id), nullptr);
	if (err) {
		core->cmd_queue.pop_back();
	}
	return err;
}

extern "C" {

tsip_core_t *tsip_core_create(const tsip_core_config_t *cfg) {
	if (!cfg || cfg->api_version != TSIP_CORE_API_VERSION)
		return nullptr;
	if (cfg->account_count > 0 && !cfg->accounts)
		return nullptr;
	if (cfg->blf_count > 0 && !cfg->blf_contacts)
		return nullptr;

	auto *core = new tsip_core();
	core->user_agent = (cfg->user_agent && cfg->user_agent[0]) ? cfg->user_agent : "tSIP-Core/0.1";
	if (cfg->bind_addr && cfg->bind_addr[0])
		core->bind_addr = cfg->bind_addr;
	if (cfg->audio_src_mod && cfg->audio_src_mod[0])
		core->audio_src_mod = cfg->audio_src_mod;
	if (cfg->audio_play_mod && cfg->audio_play_mod[0])
		core->audio_play_mod = cfg->audio_play_mod;
	if (cfg->audio_src_dev && cfg->audio_src_dev[0])
		core->audio_src_dev = cfg->audio_src_dev;
	if (cfg->audio_play_dev && cfg->audio_play_dev[0])
		core->audio_play_dev = cfg->audio_play_dev;
	core->log_sip.store(cfg->log_sip != 0, std::memory_order_release);
	core->on_event = cfg->on_event;
	core->user_data = cfg->user_data;

	if (cfg->accounts && cfg->account_count > 0) {
		core->accounts.reserve(cfg->account_count);
		for (uint32_t i = 0; i < cfg->account_count; ++i) {
			const tsip_account_config_t &src = cfg->accounts[i];
			owned_account dst{};
			dst.server = src.server ? src.server : "";
			dst.outbound_proxy = src.outbound_proxy ? src.outbound_proxy : "";
			dst.user = src.user ? src.user : "";
			dst.auth_user = src.auth_user ? src.auth_user : "";
			dst.password = src.password ? src.password : "";
			dst.display_name = src.display_name ? src.display_name : "";
			dst.transport = src.transport;
			dst.reg_expires = src.reg_expires;
			dst.media_enc = src.media_enc;
			dst.tls_ca_file = src.tls_ca_file ? src.tls_ca_file : "";
			core->accounts.push_back(std::move(dst));
		}
	}

	if (cfg->blf_contacts && cfg->blf_count > 0) {
		core->blf_contacts.reserve(cfg->blf_count);
		for (uint32_t i = 0; i < cfg->blf_count; ++i) {
			const tsip_blf_config_t &src = cfg->blf_contacts[i];
			owned_blf dst{};
			dst.account_id = src.account_id;
			dst.extension = src.extension ? src.extension : "";
			dst.expires = src.expires;
			core->blf_contacts.push_back(std::move(dst));
		}
	}

	return core;
}

void tsip_core_destroy(tsip_core_t *core) {
	if (!core)
		return;
	tsip_core_stop(core);
	for (auto &acc : core->accounts) {
		if (!acc.password.empty()) {
			volatile char *p = &acc.password[0];
			for (size_t i = 0; i < acc.password.size(); ++i)
				p[i] = '\0';
			acc.password.clear();
		}
	}
	{
		std::lock_guard<std::mutex> lock(g_core_mutex);
		tsip_core *expected = core;
		g_active_core.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
	}
	delete core;
}

int tsip_core_start(tsip_core_t *core) {
	if (!core)
		return EINVAL;
	{
		std::lock_guard<std::mutex> lock(g_core_mutex);
		tsip_core *cur = g_active_core.load(std::memory_order_acquire);
		if (cur != nullptr && cur != core)
			return EBUSY;
		if (core->running.load())
			return EALREADY;
		g_active_core.store(core, std::memory_order_release);
	}
	core->stop_requested = false;
	core->running = true;
	core->worker = std::thread(worker_main, core);
	return 0;
}

void tsip_core_stop(tsip_core_t *core) {
	if (!core)
		return;
	core->stop_requested = true;
	if (core->running.load()) {
		core_cmd cmd{};
		cmd.id = CMD_STOP;
		enqueue_cmd(core, std::move(cmd));

		std::unique_lock<std::mutex> lock(core->state_mutex);
		if (!core->state_cv.wait_for(lock, std::chrono::milliseconds(1500), [&] {
			    return !core->running.load();
		    })) {
			lock.unlock();
			core_cmd force_cmd{};
			force_cmd.id = CMD_FORCE_STOP;
			enqueue_cmd(core, std::move(force_cmd));
		}
	}
	if (core->worker.joinable()) {
		core->worker.join();
	}
}

int tsip_core_register(tsip_core_t *core, int account_id) {
	if (!core || account_id < 0 || static_cast<size_t>(account_id) >= core->accounts.size())
		return EINVAL;
	core_cmd cmd{};
	cmd.id = CMD_REGISTER;
	cmd.account_id = account_id;
	return enqueue_cmd(core, std::move(cmd));
}

int tsip_core_unregister(tsip_core_t *core, int account_id) {
	if (!core || account_id < 0 || static_cast<size_t>(account_id) >= core->accounts.size())
		return EINVAL;
	core_cmd cmd{};
	cmd.id = CMD_UNREGISTER;
	cmd.account_id = account_id;
	return enqueue_cmd(core, std::move(cmd));
}

int tsip_core_reset_transport(tsip_core_t *core) {
	if (!core)
		return EINVAL;
	core_cmd cmd{};
	cmd.id = CMD_RESET_TRANSPORT;
	return enqueue_cmd(core, std::move(cmd));
}

int tsip_core_dial(tsip_core_t *core, int account_id, const char *target, uint32_t *out_call_uid) {
	if (!core || account_id < 0 || static_cast<size_t>(account_id) >= core->accounts.size() ||
	    !target || !target[0])
		return EINVAL;
	uint32_t uid = core->next_call_uid.fetch_add(1);
	if (out_call_uid)
		*out_call_uid = uid;
	core_cmd cmd{};
	cmd.id = CMD_DIAL;
	cmd.account_id = account_id;
	cmd.call_uid = uid;
	cmd.str_arg = target;
	return enqueue_cmd(core, std::move(cmd));
}

int tsip_core_answer(tsip_core_t *core, uint32_t call_uid) {
	if (!core || call_uid == 0)
		return EINVAL;
	core_cmd cmd{};
	cmd.id = CMD_ANSWER;
	cmd.call_uid = call_uid;
	return enqueue_cmd(core, std::move(cmd));
}

int tsip_core_hangup(tsip_core_t *core, uint32_t call_uid, int sip_code, const char *reason) {
	if (!core || call_uid == 0)
		return EINVAL;
	core_cmd cmd{};
	cmd.id = CMD_HANGUP;
	cmd.call_uid = call_uid;
	cmd.int_arg = sip_code;
	cmd.str_arg = reason ? reason : "";
	return enqueue_cmd(core, std::move(cmd));
}

int tsip_core_hold(tsip_core_t *core, uint32_t call_uid, int hold) {
	if (!core || call_uid == 0)
		return EINVAL;
	core_cmd cmd{};
	cmd.id = CMD_HOLD;
	cmd.call_uid = call_uid;
	cmd.int_arg = hold ? 1 : 0;
	return enqueue_cmd(core, std::move(cmd));
}

int tsip_core_mute(tsip_core_t *core, uint32_t call_uid, int muted) {
	if (!core || call_uid == 0)
		return EINVAL;
	core_cmd cmd{};
	cmd.id = CMD_MUTE;
	cmd.call_uid = call_uid;
	cmd.int_arg = muted ? 1 : 0;
	return enqueue_cmd(core, std::move(cmd));
}

int tsip_core_transfer_blind(tsip_core_t *core, uint32_t call_uid, const char *target) {
	if (!core || call_uid == 0 || !target || !target[0])
		return EINVAL;
	core_cmd cmd{};
	cmd.id = CMD_TRANSFER_BLIND;
	cmd.call_uid = call_uid;
	cmd.str_arg = target;
	return enqueue_cmd(core, std::move(cmd));
}

int tsip_core_transfer_attended(tsip_core_t *core, uint32_t call_uid, uint32_t replace_call_uid) {
	if (!core || call_uid == 0 || replace_call_uid == 0 || call_uid == replace_call_uid)
		return EINVAL;
	core_cmd cmd{};
	cmd.id = CMD_TRANSFER_ATTENDED;
	cmd.call_uid = call_uid;
	cmd.replace_call_uid = replace_call_uid;
	return enqueue_cmd(core, std::move(cmd));
}

int tsip_core_send_dtmf(tsip_core_t *core, uint32_t call_uid, char digit) {
	if (!core || call_uid == 0)
		return EINVAL;
	if (digit >= 'a' && digit <= 'd')
		digit = static_cast<char>(digit - 'a' + 'A');
	const bool valid = (digit >= '0' && digit <= '9') || digit == '*' || digit == '#' ||
	                   (digit >= 'A' && digit <= 'D');
	if (!valid)
		return EINVAL;
	core_cmd cmd{};
	cmd.id = CMD_SEND_DTMF;
	cmd.call_uid = call_uid;
	cmd.int_arg = static_cast<int>(digit);
	return enqueue_cmd(core, std::move(cmd));
}

int tsip_core_set_audio_devices(tsip_core_t *core,
                                const char *src_mod, const char *src_dev,
                                const char *play_mod, const char *play_dev) {
	if (!core)
		return EINVAL;
	core_cmd cmd{};
	cmd.id = CMD_SET_AUDIO_DEVICES;
	cmd.str_arg = src_mod ? src_mod : "";
	cmd.str_arg2 = src_dev ? src_dev : "";
	cmd.str_arg3 = play_mod ? play_mod : "";
	cmd.str_arg4 = play_dev ? play_dev : "";
	return enqueue_cmd(core, std::move(cmd));
}

int tsip_core_set_sip_trace(tsip_core_t *core, int enabled) {
	if (!core)
		return EINVAL;
	core_cmd cmd{};
	cmd.id = CMD_SET_SIP_TRACE;
	cmd.int_arg = enabled ? 1 : 0;
	return enqueue_cmd(core, std::move(cmd));
}

int tsip_core_request_call_diagnostics(tsip_core_t *core, uint32_t call_uid) {
	if (!core || call_uid == 0)
		return EINVAL;
	core_cmd cmd{};
	cmd.id = CMD_GET_CALL_DIAGNOSTICS;
	cmd.call_uid = call_uid;
	return enqueue_cmd(core, std::move(cmd));
}

int tsip_core_has_tls_srtp(void) {
#if defined(TSIP_HAS_TLS_SRTP) && TSIP_HAS_TLS_SRTP
	return 1;
#else
	return 0;
#endif
}

tsip_call_disposition_t tsip_core_classify_call_outcome_v2(tsip_call_direction_t dir,
                                                            int was_offered,
                                                            int ever_established,
                                                            int local_hangup,
                                                            int sip_code,
                                                            const char *reason) {
	if (ever_established != 0)
		return TSIP_CALL_DISP_ANSWERED;

	if (contains_ci(reason, "completed elsewhere") || contains_ci(reason, "answered elsewhere"))
		return TSIP_CALL_DISP_ANSWERED_ELSEWHERE;

	if (local_hangup != 0) {
		if (dir == TSIP_CALL_DIR_INBOUND)
			return TSIP_CALL_DISP_DECLINED;
		if (dir == TSIP_CALL_DIR_OUTBOUND)
			return TSIP_CALL_DISP_OUTBOUND_CANCELED;
		return TSIP_CALL_DISP_UNKNOWN;
	}

	if (dir == TSIP_CALL_DIR_INBOUND) {
		if (was_offered == 0) {
			if (sip_code >= 400 && sip_code != 487)
				return TSIP_CALL_DISP_FAILED;
			return TSIP_CALL_DISP_UNKNOWN;
		}
		const bool empty_reason = (!reason || !reason[0]);
		if (sip_code == 487 || sip_code == 408 || sip_code == 480 ||
		    contains_ci(reason, "cancel") || contains_ci(reason, "terminated") ||
		    contains_ci(reason, "timeout") || contains_ci(reason, "no answer") ||
		    contains_ci(reason, "missed") ||
		    (sip_code == 0 && (empty_reason || contains_ci(reason, "unknown error")))) {
			return TSIP_CALL_DISP_MISSED;
		}
		if (sip_code >= 400)
			return TSIP_CALL_DISP_FAILED;
		return TSIP_CALL_DISP_UNKNOWN;
	}

	if (dir == TSIP_CALL_DIR_OUTBOUND) {
		if (sip_code >= 400 || contains_ci(reason, "failed") || contains_ci(reason, "timeout") ||
		    contains_ci(reason, "rejected") || contains_ci(reason, "busy") || contains_ci(reason, "error"))
			return TSIP_CALL_DISP_FAILED;
		return TSIP_CALL_DISP_UNKNOWN;
	}

	return TSIP_CALL_DISP_UNKNOWN;
}

tsip_call_disposition_t tsip_core_classify_call_outcome(tsip_call_direction_t dir,
                                                         int ever_established,
                                                         int local_hangup,
                                                         int sip_code,
                                                         const char *reason) {
	return tsip_core_classify_call_outcome_v2(
	    dir, (dir == TSIP_CALL_DIR_INBOUND) ? 1 : 0, ever_established, local_hangup, sip_code, reason);
}

int tsip_core_parse_mwi_body(const char *body, size_t len, tsip_mwi_info_t *out) {
	if (!out)
		return EINVAL;
	std::memset(out, 0, sizeof(*out));
	if (!body || len == 0)
		return EINVAL;

	bool saw_messages_waiting = false;
	std::string text(body, len);
	size_t pos = 0;
	while (pos < text.size()) {
		size_t eol = text.find('\n', pos);
		if (eol == std::string::npos)
			eol = text.size();
		std::string line = text.substr(pos, eol - pos);
		pos = eol + 1;

		while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
			line.pop_back();
		size_t lead = 0;
		while (lead < line.size() && (line[lead] == ' ' || line[lead] == '\t'))
			++lead;
		if (lead > 0)
			line.erase(0, lead);
		if (line.empty())
			continue;

		size_t colon = line.find(':');
		if (colon == std::string::npos)
			continue;
		std::string key = line.substr(0, colon);
		std::string val = line.substr(colon + 1);
		for (char &ch : key)
			ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
		size_t vlead = 0;
		while (vlead < val.size() && (val[vlead] == ' ' || val[vlead] == '\t'))
			++vlead;
		if (vlead > 0)
			val.erase(0, vlead);

		if (key == "messages-waiting") {
			std::string vlow = val;
			for (char &ch : vlow)
				ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
			if (vlow.rfind("yes", 0) == 0) {
				out->messages_waiting = 1;
				saw_messages_waiting = true;
			} else if (vlow.rfind("no", 0) == 0) {
				out->messages_waiting = 0;
				saw_messages_waiting = true;
			}
		} else if (key == "message-account") {
			copy_str(out->account_uri, sizeof(out->account_uri), val.c_str());
		} else if (key == "voice-message") {
			int n = 0, o = 0, un = 0, uo = 0;
			int parsed = std::sscanf(val.c_str(), "%d/%d (%d/%d)", &n, &o, &un, &uo);
			if (parsed >= 2) {
				out->voice_new = (n >= 0) ? n : 0;
				out->voice_old = (o >= 0) ? o : 0;
				if (parsed >= 3) out->voice_urgent_new = (un >= 0) ? un : 0;
				if (parsed >= 4) out->voice_urgent_old = (uo >= 0) ? uo : 0;
			}
		}
	}

	if (!saw_messages_waiting)
		return EBADMSG;

	out->supported = 1;
	if (out->voice_new > 0) {
		std::snprintf(out->status_text, sizeof(out->status_text),
		              "%d new, %d saved", out->voice_new, out->voice_old);
	} else {
		std::snprintf(out->status_text, sizeof(out->status_text),
		              "No new messages (%d saved)", out->voice_old);
	}
	return 0;
}

int tsip_core_set_mwi_config(tsip_core_t *core, int account_id, int enabled, const char *mailbox_uri) {
	if (!core || account_id < 0)
		return EINVAL;
	core_cmd cmd{};
	cmd.id = CMD_SET_MWI_CONFIG;
	cmd.account_id = account_id;
	cmd.int_arg = enabled ? 1 : 0;
	cmd.str_arg = mailbox_uri ? mailbox_uri : "";
	return enqueue_cmd(core, std::move(cmd));
}

int tsip_core_set_speaker_volume(tsip_core_t *core, int percent) {
	if (percent < 0) percent = 0;
	if (percent > 100) percent = 100;
#ifdef _WIN32
	wasapi_set_play_volume(percent);
#endif
	if (!core)
		return 0;
	core->speaker_volume.store(percent, std::memory_order_relaxed);
	core_cmd cmd{};
	cmd.id = CMD_SET_SPEAKER_VOLUME;
	cmd.int_arg = percent;
	return enqueue_cmd(core, std::move(cmd));
}

void tsip_core_scale_pcm16(int16_t *samples, size_t count, int percent) {
	if (!samples || count == 0)
		return;
	if (percent <= 0) {
		std::memset(samples, 0, count * sizeof(int16_t));
		return;
	}
	if (percent >= 100)
		return;
	for (size_t i = 0; i < count; ++i) {
		int32_t scaled = (static_cast<int32_t>(samples[i]) * percent) / 100;
		if (scaled > 32767) scaled = 32767;
		else if (scaled < -32768) scaled = -32768;
		samples[i] = static_cast<int16_t>(scaled);
	}
}

} // extern "C"
