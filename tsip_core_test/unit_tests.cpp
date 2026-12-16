#include "tsip_core.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#pragma comment(lib, "ws2_32.lib")
typedef SOCKET sock_t;
static void close_sock(sock_t s) { closesocket(s); }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int sock_t;
#define INVALID_SOCKET (-1)
static void close_sock(sock_t s) { close(s); }
#endif

#include <atomic>
#if defined(TSIP_HAS_TLS_SRTP) && TSIP_HAS_TLS_SRTP
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>
#endif
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace {

#define CHECK(cond) \
	do { \
		if (!(cond)) { \
			std::fprintf(stderr, "FAIL: %s (%s:%d)\n", #cond, __FILE__, __LINE__); \
			return 1; \
		} \
	} while (0)

struct RecordedEvents {
	std::mutex mtx;
	std::condition_variable cv;
	bool started = false;
	bool init_failed = false;
	bool stopped = false;
	std::atomic<bool> accept_events{true};
	std::atomic<int> stale_after_destroy{0};
	std::vector<tsip_reg_state_t> reg_states;
	std::vector<tsip_event_t> blf_events;
	std::vector<tsip_event_t> call_events;
	std::vector<tsip_event_t> audio_errors;
	std::vector<tsip_event_t> transfer_events;
	std::vector<tsip_event_t> diag_events;
	std::vector<std::string> logs;
};

struct CoreGuard {
	tsip_core_t *core = nullptr;
	explicit CoreGuard(tsip_core_t *c = nullptr) : core(c) {}
	~CoreGuard() {
		reset();
	}
	void reset() {
		if (core) {
			tsip_core_stop(core);
			tsip_core_destroy(core);
			core = nullptr;
		}
	}
	CoreGuard(const CoreGuard &) = delete;
	CoreGuard &operator=(const CoreGuard &) = delete;
};

void on_test_event(const tsip_event_t *ev, void *user_data) {
	auto *rec = static_cast<RecordedEvents *>(user_data);
	if (!ev || !rec)
		return;
	if (!rec->accept_events.load(std::memory_order_acquire)) {
		rec->stale_after_destroy.fetch_add(1, std::memory_order_relaxed);
		return;
	}
	std::lock_guard<std::mutex> lock(rec->mtx);
	if (ev->type == TSIP_EVENT_APP_STATE) {
		if (ev->data.app.state == TSIP_APP_STARTED)
			rec->started = true;
		else if (ev->data.app.state == TSIP_APP_INIT_FAILED || ev->data.app.state == TSIP_APP_START_FAILED)
			rec->init_failed = true;
		else if (ev->data.app.state == TSIP_APP_STOPPED)
			rec->stopped = true;
	} else if (ev->type == TSIP_EVENT_REG_STATE) {
		rec->reg_states.push_back(ev->data.reg.state);
	} else if (ev->type == TSIP_EVENT_BLF_STATE) {
		rec->blf_events.push_back(*ev);
	} else if (ev->type == TSIP_EVENT_CALL_STATE) {
		rec->call_events.push_back(*ev);
	} else if (ev->type == TSIP_EVENT_AUDIO_ERROR) {
		rec->audio_errors.push_back(*ev);
	} else if (ev->type == TSIP_EVENT_TRANSFER_STATE) {
		rec->transfer_events.push_back(*ev);
	} else if (ev->type == TSIP_EVENT_CALL_DIAGNOSTICS) {
		rec->diag_events.push_back(*ev);
	} else if (ev->type == TSIP_EVENT_LOG) {
		rec->logs.emplace_back(ev->data.log.message);
	}
	rec->cv.notify_all();
}

std::string extract_header(const std::string &msg, const std::string &name) {
	std::string needle = "\n" + name + ":";
	size_t pos = msg.find(needle);
	if (pos == std::string::npos) {
		needle = "\n" + name + " :";
		pos = msg.find(needle);
	}
	if (pos == std::string::npos)
		return "";
	pos = msg.find(':', pos) + 1;
	while (pos < msg.size() && (msg[pos] == ' ' || msg[pos] == '\t'))
		++pos;
	size_t end = msg.find("\r\n", pos);
	if (end == std::string::npos)
		end = msg.find('\n', pos);
	return (end == std::string::npos) ? msg.substr(pos) : msg.substr(pos, end - pos);
}

std::string extract_request_uri(const std::string &msg) {
	size_t sp1 = msg.find(' ');
	if (sp1 == std::string::npos)
		return "";
	size_t sp2 = msg.find(' ', sp1 + 1);
	if (sp2 == std::string::npos)
		return "";
	return msg.substr(sp1 + 1, sp2 - sp1 - 1);
}

std::string strip_angle_brackets(const std::string &uri, const std::string &fallback) {
	size_t lt = uri.find('<');
	size_t gt = uri.find('>');
	if (lt != std::string::npos && gt != std::string::npos && gt > lt)
		return uri.substr(lt + 1, gt - lt - 1);
	return uri.empty() ? fallback : uri;
}

int test_api_argument_validation() {
	std::printf("Running test_api_argument_validation...\n");
	CHECK(TSIP_CORE_API_VERSION == 4);
	CHECK(tsip_core_create(nullptr) == nullptr);

	tsip_core_config_t bad_ver{};
	bad_ver.api_version = 999;
	CHECK(tsip_core_create(&bad_ver) == nullptr);

	tsip_core_config_t bad_acc{};
	bad_acc.api_version = TSIP_CORE_API_VERSION;
	bad_acc.account_count = 1;
	bad_acc.accounts = nullptr;
	CHECK(tsip_core_create(&bad_acc) == nullptr);

	tsip_core_config_t bad_blf{};
	bad_blf.api_version = TSIP_CORE_API_VERSION;
	bad_blf.blf_count = 1;
	bad_blf.blf_contacts = nullptr;
	CHECK(tsip_core_create(&bad_blf) == nullptr);

	tsip_account_config_t acc{};
	acc.server = "127.0.0.1:5060";
	acc.user = "1000";
	acc.password = "";
	tsip_core_config_t valid_cfg{};
	valid_cfg.api_version = TSIP_CORE_API_VERSION;
	valid_cfg.accounts = &acc;
	valid_cfg.account_count = 1;

	tsip_core_t *core = tsip_core_create(&valid_cfg);
	CHECK(core != nullptr);

	CHECK(tsip_core_register(nullptr, 0) != 0);
	CHECK(tsip_core_register(core, -1) != 0);
	CHECK(tsip_core_register(core, 1) != 0);
	CHECK(tsip_core_unregister(core, 1) != 0);
	CHECK(tsip_core_dial(core, 0, nullptr, nullptr) != 0);
	CHECK(tsip_core_dial(core, 0, "", nullptr) != 0);
	CHECK(tsip_core_dial(core, 1, "1001", nullptr) != 0);
	CHECK(tsip_core_answer(core, 0) != 0);
	CHECK(tsip_core_hangup(core, 0, 486, "Busy") != 0);
	CHECK(tsip_core_hold(core, 0, 1) != 0);
	CHECK(tsip_core_mute(nullptr, 1, 1) != 0);
	CHECK(tsip_core_mute(core, 0, 1) != 0);
	CHECK(tsip_core_transfer_blind(core, 0, "1001") != 0);
	CHECK(tsip_core_transfer_blind(core, 1, "") != 0);
	CHECK(tsip_core_transfer_attended(core, 0, 1) != 0);
	CHECK(tsip_core_transfer_attended(core, 1, 0) != 0);
	CHECK(tsip_core_transfer_attended(core, 1, 1) != 0);
	CHECK(tsip_core_send_dtmf(nullptr, 1, '5') != 0);
	CHECK(tsip_core_send_dtmf(core, 0, '5') != 0);
	CHECK(tsip_core_send_dtmf(core, 1, 'Z') != 0);
	CHECK(tsip_core_set_audio_devices(nullptr, "wasapi", "default", "wasapi", "default") != 0);
	CHECK(tsip_core_set_sip_trace(nullptr, 1) != 0);
	CHECK(tsip_core_request_call_diagnostics(nullptr, 1) != 0);
	CHECK(tsip_core_request_call_diagnostics(core, 0) != 0);

	tsip_core_destroy(core);
	tsip_core_destroy(nullptr);
	return 0;
}

int test_invalid_config_handling() {
	std::printf("Running test_invalid_config_handling...\n");
	RecordedEvents rec;
	tsip_core_config_t cfg{};
	cfg.api_version = TSIP_CORE_API_VERSION;
	cfg.bind_addr = "999.999.999.999:99999";
	cfg.on_event = on_test_event;
	cfg.user_data = &rec;

	CoreGuard guard(tsip_core_create(&cfg));
	tsip_core_t *core = guard.core;
	CHECK(core != nullptr);
	CHECK(tsip_core_start(core) == 0);

	{
		std::unique_lock<std::mutex> lock(rec.mtx);
		bool done = rec.cv.wait_for(lock, std::chrono::seconds(5), [&] {
			return rec.init_failed || rec.started;
		});
		CHECK(done);
		CHECK(rec.init_failed);
	}

	guard.reset();
	return 0;
}

int test_repeated_start_stop_cycles() {
	std::printf("Running test_repeated_start_stop_cycles...\n");
	for (int i = 0; i < 3; ++i) {
		RecordedEvents rec;
		tsip_core_config_t cfg{};
		cfg.api_version = TSIP_CORE_API_VERSION;
		cfg.bind_addr = "127.0.0.1:0";
		cfg.audio_src_mod = "nullaudio";
		cfg.audio_play_mod = "nullaudio";
		cfg.on_event = on_test_event;
		cfg.user_data = &rec;

		CoreGuard guard(tsip_core_create(&cfg));
		tsip_core_t *core = guard.core;
		CHECK(core != nullptr);
		CHECK(tsip_core_start(core) == 0);

		{
			std::unique_lock<std::mutex> lock(rec.mtx);
			bool ok = rec.cv.wait_for(lock, std::chrono::seconds(5), [&] {
				return rec.started;
			});
			CHECK(ok && rec.started);
		}

		guard.reset();
		CHECK(rec.stopped);
	}
	return 0;
}

class MockSipServer {
public:
	~MockSipServer() { shutdown(); }

	sock_t sock = INVALID_SOCKET;
	uint16_t port = 0;
	std::atomic<bool> stop{false};
	std::atomic<bool> reject_register{false};
	std::atomic<bool> send_blf_sequence{false};
	std::atomic<bool> send_malformed_blf{false};
	std::atomic<bool> answer_invites{false};
	std::atomic<bool> ring_only{false};
	std::atomic<bool> reject_invite{false};
	std::atomic<bool> remote_bye_on_ack{false};
	std::atomic<bool> refer_fail{false};
	std::atomic<bool> verbose{false};

	std::atomic<int> register_count{0};
	std::atomic<int> subscribe_count{0};
	std::atomic<int> invite_count{0};
	std::atomic<int> cancel_count{0};
	std::atomic<int> refer_count{0};
	std::atomic<int> bye_count{0};
	std::atomic<int> notify_branch_seq{0};

	std::thread thread;

	struct ActiveSub {
		bool valid{false};
		sockaddr_in peer{};
		int peer_len{0};
		std::string req_uri;
		std::string contact;
		std::string call_id;
		std::string from;
		std::string to_tagged;
	};
	std::mutex sub_mtx;
	ActiveSub last_sub;

	bool send_delayed_blf_notify(int cseq_num, const std::string &sub_state, const std::string &xml_body) {
		ActiveSub sub;
		{
			std::lock_guard<std::mutex> lock(sub_mtx);
			if (!last_sub.valid)
				return false;
			sub = last_sub;
		}
		send_dialog_notify(sub.peer, sub.peer_len, sub.req_uri, sub.contact,
		                   sub.call_id, sub.from, sub.to_tagged, cseq_num, sub_state, xml_body);
		return true;
	}

	int start() {
		sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		if (sock == INVALID_SOCKET)
			return -1;
		sockaddr_in addr{};
		addr.sin_family = AF_INET;
		addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		addr.sin_port = 0;
		if (bind(sock, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0)
			return -1;
		int len = sizeof(addr);
		getsockname(sock, reinterpret_cast<sockaddr *>(&addr), &len);
		port = ntohs(addr.sin_port);

#ifdef _WIN32
		DWORD tv = 50;
		setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&tv), sizeof(tv));
#endif
		thread = std::thread(&MockSipServer::run, this);
		return 0;
	}

	void shutdown() {
		stop = true;
		if (thread.joinable())
			thread.join();
		if (sock != INVALID_SOCKET) {
			close_sock(sock);
			sock = INVALID_SOCKET;
		}
	}

private:
	void send_raw(const sockaddr_in &peer, int peer_len, const std::string &pkt) {
		sendto(sock, pkt.data(), static_cast<int>(pkt.size()), 0,
		       reinterpret_cast<const sockaddr *>(&peer), peer_len);
	}

	void send_dialog_notify(const sockaddr_in &peer, int peer_len,
	                        const std::string &sub_req_uri,
	                        const std::string &sub_contact,
	                        const std::string &call_id,
	                        const std::string &from_hdr,
	                        const std::string &to_hdr,
	                        int cseq_num,
	                        const std::string &sub_state,
	                        const std::string &xml_body) {
		std::string target = strip_angle_brackets(sub_contact, sub_req_uri);
		int branch_seq = ++notify_branch_seq;
		std::string notify =
		    "NOTIFY " + target + " SIP/2.0\r\n"
		    "Via: SIP/2.0/UDP 127.0.0.1:" + std::to_string(port) + ";branch=z9hG4bKmock" + std::to_string(branch_seq) + "\r\n"
		    "From: " + to_hdr + "\r\n"
		    "To: " + from_hdr + "\r\n"
		    "Call-ID: " + call_id + "\r\n"
		    "CSeq: " + std::to_string(cseq_num) + " NOTIFY\r\n"
		    "Event: dialog\r\n"
		    "Subscription-State: " + sub_state + "\r\n";

		if (!xml_body.empty()) {
			notify += "Content-Type: application/dialog-info+xml\r\n";
			notify += "Content-Length: " + std::to_string(xml_body.size()) + "\r\n\r\n";
			notify += xml_body;
		} else {
			notify += "Content-Length: 0\r\n\r\n";
		}

		send_raw(peer, peer_len, notify);
	}

	void run() {
		char buf[4096];
		bool blf_sent = false;
		int refer_cseq = 50;
		int unsub_notify_cseq = 900;
		std::set<std::string> seen_sub_call_ids;
		std::string last_inv_via, last_inv_from, last_inv_to, last_inv_call_id, last_inv_cseq, last_inv_contact;
		std::string last_200_call_id, last_200_contact;
		sockaddr_in last_inv_peer{};
		int last_inv_peer_len = 0;
		while (!stop.load()) {
			sockaddr_in peer{};
			int peer_len = sizeof(peer);
			int n = recvfrom(sock, buf, sizeof(buf) - 1, 0,
			                 reinterpret_cast<sockaddr *>(&peer), &peer_len);
			if (n <= 0)
				continue;
			buf[n] = '\0';
			std::string msg(buf, n);
			if (verbose.load()) {
				size_t eol = msg.find("\r\n");
				std::printf("  [MockSip] rx: %s\n", (eol == std::string::npos ? msg : msg.substr(0, eol)).c_str());
				std::fflush(stdout);
			}

			if (msg.rfind("REGISTER ", 0) == 0) {
				register_count.fetch_add(1);
				std::string via = extract_header(msg, "Via");
				std::string from = extract_header(msg, "From");
				std::string to = extract_header(msg, "To");
				std::string call_id = extract_header(msg, "Call-ID");
				std::string cseq = extract_header(msg, "CSeq");
				std::string contact = extract_header(msg, "Contact");
				std::string expires = extract_header(msg, "Expires");

				std::string resp;
				if (reject_register) {
					resp = "SIP/2.0 403 Forbidden\r\n"
					       "Via: " + via + "\r\n"
					       "From: " + from + "\r\n"
					       "To: " + to + ";tag=mockreg\r\n"
					       "Call-ID: " + call_id + "\r\n"
					       "CSeq: " + cseq + "\r\n"
					       "Content-Length: 0\r\n\r\n";
				} else {
					resp = "SIP/2.0 200 OK\r\n"
					       "Via: " + via + "\r\n"
					       "From: " + from + "\r\n"
					       "To: " + to + ";tag=mockreg\r\n"
					       "Call-ID: " + call_id + "\r\n"
					       "CSeq: " + cseq + "\r\n";
					if (!contact.empty()) {
						resp += "Contact: " + contact + "\r\n";
					}
					resp += "Expires: " + (expires.empty() ? "60" : expires) + "\r\n"
					        "Content-Length: 0\r\n\r\n";
				}
				send_raw(peer, peer_len, resp);
			} else if (msg.rfind("SUBSCRIBE ", 0) == 0) {
				std::string expires_hdr = extract_header(msg, "Expires");
				std::string via = extract_header(msg, "Via");
				std::string from = extract_header(msg, "From");
				std::string to = extract_header(msg, "To");
				std::string call_id = extract_header(msg, "Call-ID");
				std::string cseq = extract_header(msg, "CSeq");
				std::string contact = extract_header(msg, "Contact");
				std::string to_tagged = (to.find(";tag=") == std::string::npos) ? (to + ";tag=mocksub") : to;
				bool is_unsub = (expires_hdr == "0");
				if (!is_unsub && seen_sub_call_ids.insert(call_id).second) {
					subscribe_count.fetch_add(1);
				}

				std::string resp =
				    "SIP/2.0 200 OK\r\n"
				    "Via: " + via + "\r\n"
				    "From: " + from + "\r\n"
				    "To: " + to_tagged + "\r\n"
				    "Call-ID: " + call_id + "\r\n"
				    "CSeq: " + cseq + "\r\n"
				    "Contact: <sip:102@127.0.0.1:" + std::to_string(port) + ">\r\n"
				    "Expires: " + std::string(is_unsub ? "0" : "60") + "\r\n"
				    "Content-Length: 0\r\n\r\n";
				send_raw(peer, peer_len, resp);

				if (!is_unsub) {
					std::lock_guard<std::mutex> lock(sub_mtx);
					last_sub.valid = true;
					last_sub.peer = peer;
					last_sub.peer_len = peer_len;
					last_sub.req_uri = extract_request_uri(msg);
					last_sub.contact = contact;
					last_sub.call_id = call_id;
					last_sub.from = from;
					last_sub.to_tagged = to_tagged;
				}

				if (is_unsub) {
					std::string req_uri = extract_request_uri(msg);
					send_dialog_notify(peer, peer_len, req_uri, contact, call_id, from, to_tagged,
					                   ++unsub_notify_cseq, "terminated;reason=noresource", "");
				} else if (send_malformed_blf && !blf_sent) {
					blf_sent = true;
					std::string req_uri = extract_request_uri(msg);
					std::this_thread::sleep_for(std::chrono::milliseconds(30));
					send_dialog_notify(peer, peer_len, req_uri, contact, call_id, from, to_tagged, 1, "active;expires=60",
					                   "<dialog-info><broken");
					std::this_thread::sleep_for(std::chrono::milliseconds(30));
					send_dialog_notify(peer, peer_len, req_uri, contact, call_id, from, to_tagged, 2, "active;expires=60",
					    "<?xml version=\"1.0\"?>\r\n"
					    "<dialog-info xmlns=\"urn:ietf:params:xml:ns:dialog-info\" version=\"1\" state=\"full\" entity=\"sip:102@127.0.0.1\">\r\n"
					    "  <dialog id=\"1\" direction=\"recipient\"><state>terminated</state></dialog>\r\n"
					    "</dialog-info>\r\n");
					std::this_thread::sleep_for(std::chrono::milliseconds(30));
					send_dialog_notify(peer, peer_len, req_uri, contact, call_id, from, to_tagged, 3, "active;expires=60",
					    "<?xml version=\"1.0\"?>\r\n"
					    "<dialog-info xmlns=\"urn:ietf:params:xml:ns:dialog-info\" version=\"2\" state=\"full\" entity=\"sip:102@127.0.0.1\">\r\n"
					    "  <dialog id=\"1\" direction=\"recipient\"><state>early</state></dialog>\r\n"
					    "</dialog-info>\r\n");
					std::this_thread::sleep_for(std::chrono::milliseconds(30));
					send_dialog_notify(peer, peer_len, req_uri, contact, call_id, from, to_tagged, 4, "active;expires=60",
					    "<?xml version=\"1.0\"?>\r\n"
					    "<dialog-info xmlns=\"urn:ietf:params:xml:ns:dialog-info\" version=\"3\" state=\"full\" entity=\"sip:102@127.0.0.1\">\r\n"
					    "  <dialog id=\"1\" direction=\"initiator\"><state>confirmed</state></dialog>\r\n"
					    "</dialog-info>\r\n");
					std::this_thread::sleep_for(std::chrono::milliseconds(30));
					send_dialog_notify(peer, peer_len, req_uri, contact, call_id, from, to_tagged, 5, "terminated;reason=timeout", "");
				} else if (send_blf_sequence && !blf_sent) {
					blf_sent = true;
					std::string req_uri = extract_request_uri(msg);
					std::this_thread::sleep_for(std::chrono::milliseconds(40));

					send_dialog_notify(peer, peer_len, req_uri, contact, call_id, from, to_tagged, 1, "active;expires=60",
					    "<?xml version=\"1.0\"?>\r\n"
					    "<dialog-info xmlns=\"urn:ietf:params:xml:ns:dialog-info\" version=\"0\" state=\"full\" entity=\"sip:102@127.0.0.1\">\r\n"
					    "  <dialog id=\"1\" direction=\"recipient\"><state>terminated</state></dialog>\r\n"
					    "</dialog-info>\r\n");

					std::this_thread::sleep_for(std::chrono::milliseconds(40));
					send_dialog_notify(peer, peer_len, req_uri, contact, call_id, from, to_tagged, 2, "active;expires=60",
					    "<?xml version=\"1.0\"?>\r\n"
					    "<dialog-info xmlns=\"urn:ietf:params:xml:ns:dialog-info\" version=\"1\" state=\"full\" entity=\"sip:102@127.0.0.1\">\r\n"
					    "  <dialog id=\"1\" direction=\"recipient\"><state>early</state>"
					    "    <remote><identity display=\"Alice\">sip:101@127.0.0.1</identity></remote>"
					    "  </dialog>\r\n"
					    "</dialog-info>\r\n");

					std::this_thread::sleep_for(std::chrono::milliseconds(40));
					send_dialog_notify(peer, peer_len, req_uri, contact, call_id, from, to_tagged, 3, "active;expires=60",
					    "<?xml version=\"1.0\"?>\r\n"
					    "<dialog-info xmlns=\"urn:ietf:params:xml:ns:dialog-info\" version=\"2\" state=\"full\" entity=\"sip:102@127.0.0.1\">\r\n"
					    "  <dialog id=\"1\" direction=\"initiator\"><state>confirmed</state></dialog>\r\n"
					    "</dialog-info>\r\n");

					std::this_thread::sleep_for(std::chrono::milliseconds(40));
					send_dialog_notify(peer, peer_len, req_uri, contact, call_id, from, to_tagged, 4, "terminated;reason=noresource", "");
				}
			} else if (msg.rfind("INVITE ", 0) == 0 && (answer_invites || ring_only || reject_invite)) {
				invite_count.fetch_add(1);
				std::string via = extract_header(msg, "Via");
				std::string from = extract_header(msg, "From");
				std::string to = extract_header(msg, "To");
				std::string call_id = extract_header(msg, "Call-ID");
				std::string cseq = extract_header(msg, "CSeq");
				std::string contact = extract_header(msg, "Contact");
				std::string to_tagged = (to.find(";tag=") == std::string::npos) ? (to + ";tag=mockcall") : to;
				last_inv_via = via;
				last_inv_from = from;
				last_inv_to = to_tagged;
				last_inv_call_id = call_id;
				last_inv_cseq = cseq;
				last_inv_contact = contact;
				last_inv_peer = peer;
				last_inv_peer_len = peer_len;

				std::string trying =
				    "SIP/2.0 100 Trying\r\n"
				    "Via: " + via + "\r\n"
				    "From: " + from + "\r\n"
				    "To: " + to + "\r\n"
				    "Call-ID: " + call_id + "\r\n"
				    "CSeq: " + cseq + "\r\n"
				    "Content-Length: 0\r\n\r\n";
				send_raw(peer, peer_len, trying);

				if (reject_invite) {
					std::string busy =
					    "SIP/2.0 486 Busy Here\r\n"
					    "Via: " + via + "\r\n"
					    "From: " + from + "\r\n"
					    "To: " + to_tagged + "\r\n"
					    "Call-ID: " + call_id + "\r\n"
					    "CSeq: " + cseq + "\r\n"
					    "Content-Length: 0\r\n\r\n";
					send_raw(peer, peer_len, busy);
				} else if (ring_only) {
					std::string ringing =
					    "SIP/2.0 180 Ringing\r\n"
					    "Via: " + via + "\r\n"
					    "From: " + from + "\r\n"
					    "To: " + to_tagged + "\r\n"
					    "Call-ID: " + call_id + "\r\n"
					    "CSeq: " + cseq + "\r\n"
					    "Contact: <sip:102@127.0.0.1:" + std::to_string(port) + ">\r\n"
					    "Content-Length: 0\r\n\r\n";
					send_raw(peer, peer_len, ringing);
				} else {
					std::string sdp =
					    "v=0\r\n"
					    "o=mock 1 1 IN IP4 127.0.0.1\r\n"
					    "s=-\r\n"
					    "c=IN IP4 127.0.0.1\r\n"
					    "t=0 0\r\n"
					    "m=audio 49998 RTP/AVP 0 101\r\n"
					    "a=rtpmap:0 PCMU/8000\r\n"
					    "a=rtpmap:101 telephone-event/8000\r\n"
					    "a=fmtp:101 0-15\r\n"
					    "a=sendrecv\r\n";

					std::string ok =
					    "SIP/2.0 200 OK\r\n"
					    "Via: " + via + "\r\n"
					    "From: " + from + "\r\n"
					    "To: " + to_tagged + "\r\n"
					    "Call-ID: " + call_id + "\r\n"
					    "CSeq: " + cseq + "\r\n"
					    "Contact: <sip:102@127.0.0.1:" + std::to_string(port) + ">\r\n"
					    "Content-Type: application/sdp\r\n"
					    "Content-Length: " + std::to_string(sdp.size()) + "\r\n\r\n" +
					    sdp;
					last_200_call_id = call_id;
					last_200_contact = contact;
					send_raw(peer, peer_len, ok);
				}
			} else if (msg.rfind("CANCEL ", 0) == 0) {
				cancel_count.fetch_add(1);
				std::string via = extract_header(msg, "Via");
				std::string from = extract_header(msg, "From");
				std::string to = extract_header(msg, "To");
				std::string call_id = extract_header(msg, "Call-ID");
				std::string cseq = extract_header(msg, "CSeq");
				std::string ok =
				    "SIP/2.0 200 OK\r\n"
				    "Via: " + via + "\r\n"
				    "From: " + from + "\r\n"
				    "To: " + (last_inv_to.empty() ? to : last_inv_to) + "\r\n"
				    "Call-ID: " + call_id + "\r\n"
				    "CSeq: " + cseq + "\r\n"
				    "Content-Length: 0\r\n\r\n";
				send_raw(peer, peer_len, ok);
				if (!last_inv_call_id.empty() && last_inv_call_id == call_id) {
					std::string term =
					    "SIP/2.0 487 Request Terminated\r\n"
					    "Via: " + last_inv_via + "\r\n"
					    "From: " + last_inv_from + "\r\n"
					    "To: " + last_inv_to + "\r\n"
					    "Call-ID: " + last_inv_call_id + "\r\n"
					    "CSeq: " + last_inv_cseq + "\r\n"
					    "Content-Length: 0\r\n\r\n";
					send_raw(last_inv_peer, last_inv_peer_len, term);
				}
			} else if (msg.rfind("ACK ", 0) == 0 && remote_bye_on_ack) {
				std::string call_id = extract_header(msg, "Call-ID");
				std::string to = extract_header(msg, "To");
				if (!last_200_call_id.empty() && call_id == last_200_call_id &&
				    to.find(";tag=") != std::string::npos) {
					remote_bye_on_ack = false;
					last_200_call_id.clear();
					std::string from = extract_header(msg, "From");
					std::string target = strip_angle_brackets(last_200_contact,
					                                          "sip:100@127.0.0.1:" + std::to_string(ntohs(peer.sin_port)));
					std::this_thread::sleep_for(std::chrono::milliseconds(30));
					std::string bye =
					    "BYE " + target + " SIP/2.0\r\n"
					    "Via: SIP/2.0/UDP 127.0.0.1:" + std::to_string(port) + ";branch=z9hG4bKrbye" + std::to_string(++refer_cseq) + "\r\n"
					    "From: " + to + "\r\n"
					    "To: " + from + "\r\n"
					    "Call-ID: " + call_id + "\r\n"
					    "CSeq: " + std::to_string(refer_cseq) + " BYE\r\n"
					    "Content-Length: 0\r\n\r\n";
					send_raw(peer, peer_len, bye);
				}
			} else if (msg.rfind("REFER ", 0) == 0) {
				refer_count.fetch_add(1);
				std::string via = extract_header(msg, "Via");
				std::string from = extract_header(msg, "From");
				std::string to = extract_header(msg, "To");
				std::string call_id = extract_header(msg, "Call-ID");
				std::string cseq = extract_header(msg, "CSeq");
				std::string contact = extract_header(msg, "Contact");

				std::string acc_resp =
				    "SIP/2.0 202 Accepted\r\n"
				    "Via: " + via + "\r\n"
				    "From: " + from + "\r\n"
				    "To: " + to + "\r\n"
				    "Call-ID: " + call_id + "\r\n"
				    "CSeq: " + cseq + "\r\n"
				    "Contact: <sip:102@127.0.0.1:" + std::to_string(port) + ">\r\n"
				    "Content-Length: 0\r\n\r\n";
				send_raw(peer, peer_len, acc_resp);

				std::this_thread::sleep_for(std::chrono::milliseconds(30));
				std::string target = strip_angle_brackets(contact, "sip:100@127.0.0.1:" + std::to_string(ntohs(peer.sin_port)));
				std::string sipfrag = refer_fail.load() ? "SIP/2.0 503 Service Unavailable\r\n" : "SIP/2.0 200 OK\r\n";
				std::string notify =
				    "NOTIFY " + target + " SIP/2.0\r\n"
				    "Via: SIP/2.0/UDP 127.0.0.1:" + std::to_string(port) + ";branch=z9hG4bKref" + std::to_string(++refer_cseq) + "\r\n"
				    "From: " + to + "\r\n"
				    "To: " + from + "\r\n"
				    "Call-ID: " + call_id + "\r\n"
				    "CSeq: " + std::to_string(refer_cseq) + " NOTIFY\r\n"
				    "Event: refer\r\n"
				    "Subscription-State: terminated;reason=noresource\r\n"
				    "Content-Type: message/sipfrag\r\n"
				    "Content-Length: " + std::to_string(sipfrag.size()) + "\r\n\r\n" +
				    sipfrag;
				send_raw(peer, peer_len, notify);

				if (!refer_fail.load()) {
					std::this_thread::sleep_for(std::chrono::milliseconds(30));
					std::string bye =
					    "BYE " + target + " SIP/2.0\r\n"
					    "Via: SIP/2.0/UDP 127.0.0.1:" + std::to_string(port) + ";branch=z9hG4bKbye" + std::to_string(++refer_cseq) + "\r\n"
					    "From: " + to + "\r\n"
					    "To: " + from + "\r\n"
					    "Call-ID: " + call_id + "\r\n"
					    "CSeq: " + std::to_string(refer_cseq) + " BYE\r\n"
					    "Content-Length: 0\r\n\r\n";
					send_raw(peer, peer_len, bye);
				}
			} else if (msg.rfind("BYE ", 0) == 0) {
				bye_count.fetch_add(1);
				std::string via = extract_header(msg, "Via");
				std::string from = extract_header(msg, "From");
				std::string to = extract_header(msg, "To");
				std::string call_id = extract_header(msg, "Call-ID");
				std::string cseq = extract_header(msg, "CSeq");
				std::string ok =
				    "SIP/2.0 200 OK\r\n"
				    "Via: " + via + "\r\n"
				    "From: " + from + "\r\n"
				    "To: " + to + "\r\n"
				    "Call-ID: " + call_id + "\r\n"
				    "CSeq: " + cseq + "\r\n"
				    "Content-Length: 0\r\n\r\n";
				send_raw(peer, peer_len, ok);
			}
		}
	}
};

int test_registration_and_blf_loopback() {
	std::printf("Running test_registration_and_blf_loopback...\n");
	MockSipServer srv;
	srv.send_blf_sequence = true;
	CHECK(srv.start() == 0);

	std::string server_str = "127.0.0.1:" + std::to_string(srv.port);
	RecordedEvents rec;

	tsip_account_config_t acc{};
	acc.server = server_str.c_str();
	acc.user = "100";
	acc.password = "";
	acc.transport = TSIP_TRANSPORT_UDP;
	acc.reg_expires = 60;

	tsip_blf_config_t blf{};
	blf.account_id = 0;
	blf.extension = "102";
	blf.expires = 60;

	tsip_core_config_t cfg{};
	cfg.api_version = TSIP_CORE_API_VERSION;
	cfg.bind_addr = "127.0.0.1:0";
	cfg.audio_src_mod = "nullaudio";
	cfg.audio_play_mod = "nullaudio";
	cfg.accounts = &acc;
	cfg.account_count = 1;
	cfg.blf_contacts = &blf;
	cfg.blf_count = 1;
	cfg.on_event = on_test_event;
	cfg.user_data = &rec;

	CoreGuard guard(tsip_core_create(&cfg));
	tsip_core_t *core = guard.core;
	CHECK(core != nullptr);
	CHECK(tsip_core_start(core) == 0);

	{
		std::unique_lock<std::mutex> lock(rec.mtx);
		bool ok = rec.cv.wait_for(lock, std::chrono::seconds(5), [&] {
			bool has_reg_ok = false;
			for (auto s : rec.reg_states) {
				if (s == TSIP_REG_REGISTER_OK)
					has_reg_ok = true;
			}
			return has_reg_ok && rec.blf_events.size() >= 4;
		});
		CHECK(ok);
		CHECK(rec.blf_events[0].data.blf.state == TSIP_BLF_TERMINATED);
		CHECK(std::string(rec.blf_events[0].data.blf.extension) == "102");
		CHECK(rec.blf_events[1].data.blf.state == TSIP_BLF_EARLY);
		CHECK(std::string(rec.blf_events[1].data.blf.remote_display) == "Alice");
		CHECK(rec.blf_events[2].data.blf.state == TSIP_BLF_CONFIRMED);
		CHECK(rec.blf_events[3].data.blf.state == TSIP_BLF_UNKNOWN);
	}

	CHECK(tsip_core_unregister(core, 0) == 0);
	{
		std::unique_lock<std::mutex> lock(rec.mtx);
		bool unreg_ok = rec.cv.wait_for(lock, std::chrono::seconds(5), [&] {
			for (auto s : rec.reg_states) {
				if (s == TSIP_REG_UNREGISTER_OK)
					return true;
			}
			return false;
		});
		CHECK(unreg_ok);
	}

	guard.reset();
	srv.shutdown();
	return 0;
}

int test_blf_malformed_xml_and_resubscribe() {
	std::printf("Running test_blf_malformed_xml_and_resubscribe...\n");
	MockSipServer srv;
	srv.send_malformed_blf = true;
	CHECK(srv.start() == 0);

	std::string server_str = "127.0.0.1:" + std::to_string(srv.port);
	RecordedEvents rec;

	tsip_account_config_t acc{};
	acc.server = server_str.c_str();
	acc.user = "100";
	acc.password = "";
	acc.transport = TSIP_TRANSPORT_UDP;
	acc.reg_expires = 60;

	tsip_blf_config_t blf{};
	blf.account_id = 0;
	blf.extension = "102";
	blf.expires = 60;

	tsip_core_config_t cfg{};
	cfg.api_version = TSIP_CORE_API_VERSION;
	cfg.bind_addr = "127.0.0.1:0";
	cfg.audio_src_mod = "nullaudio";
	cfg.audio_play_mod = "nullaudio";
	cfg.accounts = &acc;
	cfg.account_count = 1;
	cfg.blf_contacts = &blf;
	cfg.blf_count = 1;
	cfg.on_event = on_test_event;
	cfg.user_data = &rec;

	CoreGuard guard(tsip_core_create(&cfg));
	tsip_core_t *core = guard.core;
	CHECK(core != nullptr);
	CHECK(tsip_core_start(core) == 0);

	{
		std::unique_lock<std::mutex> lock(rec.mtx);
		bool ok = rec.cv.wait_for(lock, std::chrono::seconds(5), [&] {
			return rec.blf_events.size() >= 5;
		});
		CHECK(ok);
		CHECK(rec.blf_events[0].data.blf.state == TSIP_BLF_UNKNOWN);
		CHECK(rec.blf_events[1].data.blf.state == TSIP_BLF_TERMINATED);
		CHECK(rec.blf_events[2].data.blf.state == TSIP_BLF_EARLY);
		CHECK(rec.blf_events[3].data.blf.state == TSIP_BLF_CONFIRMED);
		CHECK(rec.blf_events[4].data.blf.state == TSIP_BLF_UNKNOWN);
	}

	int sub_before = srv.subscribe_count.load();
	CHECK(sub_before == 1);
	CHECK(tsip_core_reset_transport(core) == 0);

	auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
	while (srv.subscribe_count.load() < 2 && std::chrono::steady_clock::now() < deadline) {
		std::this_thread::sleep_for(std::chrono::milliseconds(30));
	}
	CHECK(srv.subscribe_count.load() == 2);

	// 2nd SUBSCRIBE gets 200 OK without an initial NOTIFY from MockSipServer:
	// verify the extension stays TSIP_BLF_UNKNOWN (never fabricating Available),
	// then recovers when delayed authoritative NOTIFYs arrive.
	{
		std::unique_lock<std::mutex> lock(rec.mtx);
		bool fallback_ok = rec.cv.wait_for(lock, std::chrono::seconds(4), [&] {
			return rec.blf_events.size() >= 6;
		});
		CHECK(fallback_ok);
		CHECK(rec.blf_events[5].data.blf.state == TSIP_BLF_UNKNOWN);
	}
	std::this_thread::sleep_for(std::chrono::milliseconds(300));
	{
		std::lock_guard<std::mutex> lock(rec.mtx);
		CHECK(rec.blf_events.size() == 6);
	}

	CHECK(srv.send_delayed_blf_notify(
	    1, "active;expires=60",
	    "<?xml version=\"1.0\"?>\r\n"
	    "<dialog-info xmlns=\"urn:ietf:params:xml:ns:dialog-info\" version=\"1\" state=\"full\" entity=\"sip:102@127.0.0.1\">\r\n"
	    "  <dialog id=\"2\" direction=\"recipient\"><state>early</state></dialog>\r\n"
	    "</dialog-info>\r\n"));
	{
		std::unique_lock<std::mutex> lock(rec.mtx);
		bool delayed_early_ok = rec.cv.wait_for(lock, std::chrono::seconds(4), [&] {
			return rec.blf_events.size() >= 7;
		});
		CHECK(delayed_early_ok);
		CHECK(rec.blf_events[6].data.blf.state == TSIP_BLF_EARLY);
	}

	CHECK(srv.send_delayed_blf_notify(
	    2, "active;expires=60",
	    "<?xml version=\"1.0\"?>\r\n"
	    "<dialog-info xmlns=\"urn:ietf:params:xml:ns:dialog-info\" version=\"2\" state=\"full\" entity=\"sip:102@127.0.0.1\">\r\n"
	    "  <dialog id=\"2\" direction=\"recipient\"><state>terminated</state></dialog>\r\n"
	    "</dialog-info>\r\n"));
	{
		std::unique_lock<std::mutex> lock(rec.mtx);
		bool delayed_term_ok = rec.cv.wait_for(lock, std::chrono::seconds(4), [&] {
			return rec.blf_events.size() >= 8;
		});
		CHECK(delayed_term_ok);
		CHECK(rec.blf_events[7].data.blf.state == TSIP_BLF_TERMINATED);
	}

	guard.reset();
	srv.shutdown();
	return 0;
}

int test_outbound_dial_loopback() {
	std::printf("Running test_outbound_dial_loopback...\n");
	MockSipServer srv;
	CHECK(srv.start() == 0);

	std::string server_str = "127.0.0.1:" + std::to_string(srv.port);
	RecordedEvents rec;

	tsip_account_config_t acc{};
	acc.server = server_str.c_str();
	acc.user = "100";
	acc.password = "";
	acc.transport = TSIP_TRANSPORT_UDP;
	acc.reg_expires = 60;

	tsip_core_config_t cfg{};
	cfg.api_version = TSIP_CORE_API_VERSION;
	cfg.bind_addr = "127.0.0.1:0";
	cfg.audio_src_mod = "nullaudio";
	cfg.audio_play_mod = "nullaudio";
	cfg.accounts = &acc;
	cfg.account_count = 1;
	cfg.on_event = on_test_event;
	cfg.user_data = &rec;

	CoreGuard guard(tsip_core_create(&cfg));
	tsip_core_t *core = guard.core;
	CHECK(core != nullptr);
	CHECK(tsip_core_start(core) == 0);

	{
		std::unique_lock<std::mutex> lock(rec.mtx);
		bool ok = rec.cv.wait_for(lock, std::chrono::seconds(5), [&] { return rec.started; });
		CHECK(ok);
	}

	uint32_t uid = 0;
	CHECK(tsip_core_dial(core, 0, "102", &uid) == 0);
	std::this_thread::sleep_for(std::chrono::milliseconds(200));

	guard.reset();
	srv.shutdown();
	return 0;
}

int test_registration_failure_loopback() {
	std::printf("Running test_registration_failure_loopback...\n");
	MockSipServer srv;
	srv.reject_register = true;
	CHECK(srv.start() == 0);

	std::string server_str = "127.0.0.1:" + std::to_string(srv.port);
	RecordedEvents rec;

	tsip_account_config_t acc{};
	acc.server = server_str.c_str();
	acc.user = "100";
	acc.password = "";
	acc.transport = TSIP_TRANSPORT_UDP;
	acc.reg_expires = 60;

	tsip_core_config_t cfg{};
	cfg.api_version = TSIP_CORE_API_VERSION;
	cfg.bind_addr = "127.0.0.1:0";
	cfg.audio_src_mod = "nullaudio";
	cfg.audio_play_mod = "nullaudio";
	cfg.accounts = &acc;
	cfg.account_count = 1;
	cfg.on_event = on_test_event;
	cfg.user_data = &rec;

	CoreGuard guard(tsip_core_create(&cfg));
	tsip_core_t *core = guard.core;
	CHECK(core != nullptr);
	CHECK(tsip_core_start(core) == 0);

	{
		std::unique_lock<std::mutex> lock(rec.mtx);
		bool reg_fail = rec.cv.wait_for(lock, std::chrono::seconds(5), [&] {
			for (auto s : rec.reg_states) {
				if (s == TSIP_REG_REGISTER_FAIL)
					return true;
			}
			return false;
		});
		CHECK(reg_fail);
	}

	guard.reset();
	srv.shutdown();
	return 0;
}

#ifdef _WIN32
int test_audio_failure_handling_and_nullaudio_opt_in() {
	std::printf("Running test_audio_failure_handling_and_nullaudio_opt_in...\n");
	MockSipServer srv;
	srv.answer_invites = true;
	CHECK(srv.start() == 0);
	std::string server_str = "127.0.0.1:" + std::to_string(srv.port);

	// Subcase A: Invalid/missing WASAPI device ID must report audio error and NOT silently substitute nullaudio.
	{
		RecordedEvents rec;
		tsip_account_config_t acc{};
		acc.server = server_str.c_str();
		acc.user = "100";
		acc.password = "";
		acc.transport = TSIP_TRANSPORT_UDP;
		acc.reg_expires = 60;

		tsip_core_config_t cfg{};
		cfg.api_version = TSIP_CORE_API_VERSION;
		cfg.bind_addr = "127.0.0.1:0";
		cfg.audio_src_mod = "wasapi";
		cfg.audio_src_dev = "id:nonexistent-test-mic-endpoint";
		cfg.audio_play_mod = "nullaudio";
		cfg.accounts = &acc;
		cfg.account_count = 1;
		cfg.on_event = on_test_event;
		cfg.user_data = &rec;

		CoreGuard guard(tsip_core_create(&cfg));
		tsip_core_t *core = guard.core;
		CHECK(core != nullptr);
		CHECK(tsip_core_start(core) == 0);
		{
			std::unique_lock<std::mutex> lock(rec.mtx);
			CHECK(rec.cv.wait_for(lock, std::chrono::seconds(5), [&] { return rec.started; }));
		}

		uint32_t uid = 0;
		CHECK(tsip_core_dial(core, 0, "102", &uid) == 0);
		{
			std::unique_lock<std::mutex> lock(rec.mtx);
			bool got = rec.cv.wait_for(lock, std::chrono::seconds(5), [&] {
				bool est = false;
				for (const auto &c : rec.call_events) {
					if (c.data.call.call_uid == uid && c.data.call.state == TSIP_CALL_ESTABLISHED)
						est = true;
				}
				return est && !rec.audio_errors.empty();
			});
			CHECK(got);
			bool found_cap_err = false;
			for (const auto &ae : rec.audio_errors) {
				if (ae.data.audio_err.is_capture == 1 && ae.data.audio_err.err_code != 0)
					found_cap_err = true;
			}
			CHECK(found_cap_err);
		}

		CHECK(tsip_core_request_call_diagnostics(core, uid) == 0);
		{
			std::unique_lock<std::mutex> lock(rec.mtx);
			bool got_diag = rec.cv.wait_for(lock, std::chrono::seconds(5), [&] {
				return !rec.diag_events.empty();
			});
			CHECK(got_diag);
			CHECK(rec.diag_events.back().data.diag.tx_audio_active == 0);
			CHECK(rec.diag_events.back().data.diag.rx_audio_active == 1);
		}

		size_t prev_err_cnt = 0;
		size_t prev_diag_cnt = 0;
		{
			std::unique_lock<std::mutex> lock(rec.mtx);
			prev_err_cnt = rec.audio_errors.size();
			prev_diag_cnt = rec.diag_events.size();
		}
		CHECK(tsip_core_set_audio_devices(core, "nullaudio", "", "nullaudio", "") == 0);
		{
			std::unique_lock<std::mutex> lock(rec.mtx);
			bool recovered = rec.cv.wait_for(lock, std::chrono::seconds(5), [&] {
				for (size_t i = prev_err_cnt; i < rec.audio_errors.size(); ++i) {
					if (rec.audio_errors[i].data.audio_err.is_capture == 1 &&
					    rec.audio_errors[i].data.audio_err.err_code == 0)
						return true;
				}
				return false;
			});
			CHECK(recovered);
		}
		CHECK(tsip_core_request_call_diagnostics(core, uid) == 0);
		{
			std::unique_lock<std::mutex> lock(rec.mtx);
			bool got_diag2 = rec.cv.wait_for(lock, std::chrono::seconds(5), [&] {
				return rec.diag_events.size() > prev_diag_cnt;
			});
			CHECK(got_diag2);
			CHECK(rec.diag_events.back().data.diag.tx_audio_active == 1);
		}

		tsip_core_hangup(core, uid, 0, nullptr);
		std::this_thread::sleep_for(std::chrono::milliseconds(80));
		guard.reset();
	}

	// Subcase B: Explicit Receive-Only mode (nullaudio) establishes cleanly without audio errors.
	{
		RecordedEvents rec;
		tsip_account_config_t acc{};
		acc.server = server_str.c_str();
		acc.user = "100";
		acc.password = "";
		acc.transport = TSIP_TRANSPORT_UDP;
		acc.reg_expires = 60;

		tsip_core_config_t cfg{};
		cfg.api_version = TSIP_CORE_API_VERSION;
		cfg.bind_addr = "127.0.0.1:0";
		cfg.audio_src_mod = "nullaudio";
		cfg.audio_play_mod = "nullaudio";
		cfg.accounts = &acc;
		cfg.account_count = 1;
		cfg.on_event = on_test_event;
		cfg.user_data = &rec;

		CoreGuard guard(tsip_core_create(&cfg));
		tsip_core_t *core = guard.core;
		CHECK(core != nullptr);
		CHECK(tsip_core_start(core) == 0);
		{
			std::unique_lock<std::mutex> lock(rec.mtx);
			CHECK(rec.cv.wait_for(lock, std::chrono::seconds(5), [&] { return rec.started; }));
		}

		uint32_t uid = 0;
		CHECK(tsip_core_dial(core, 0, "102", &uid) == 0);
		{
			std::unique_lock<std::mutex> lock(rec.mtx);
			bool est = rec.cv.wait_for(lock, std::chrono::seconds(5), [&] {
				for (const auto &c : rec.call_events) {
					if (c.data.call.call_uid == uid && c.data.call.state == TSIP_CALL_ESTABLISHED)
						return true;
				}
				return false;
			});
			CHECK(est);
			CHECK(rec.audio_errors.empty());
		}

		CHECK(tsip_core_request_call_diagnostics(core, uid) == 0);
		{
			std::unique_lock<std::mutex> lock(rec.mtx);
			CHECK(rec.cv.wait_for(lock, std::chrono::seconds(5), [&] { return !rec.diag_events.empty(); }));
			CHECK(std::string(rec.diag_events.back().data.diag.tx_codec) == "PCMU");
			CHECK(std::string(rec.diag_events.back().data.diag.rx_codec) == "PCMU");
			CHECK(rec.diag_events.back().data.diag.tx_audio_active == 1);
			CHECK(rec.diag_events.back().data.diag.rx_audio_active == 1);
		}

		tsip_core_hangup(core, uid, 0, nullptr);
		std::this_thread::sleep_for(std::chrono::milliseconds(80));
		guard.reset();
	}

	srv.shutdown();
	return 0;
}
#endif

int test_call_dtmf_hold_mute_diagnostics_and_transfer() {
	std::printf("Running test_call_dtmf_hold_mute_diagnostics_and_transfer...\n");
	MockSipServer srv;
	srv.answer_invites = true;
	srv.refer_fail = true;
	CHECK(srv.start() == 0);

	std::string server_str = "127.0.0.1:" + std::to_string(srv.port);
	RecordedEvents rec;

	tsip_account_config_t acc{};
	acc.server = server_str.c_str();
	acc.user = "100";
	acc.password = "";
	acc.transport = TSIP_TRANSPORT_UDP;
	acc.reg_expires = 60;

	tsip_core_config_t cfg{};
	cfg.api_version = TSIP_CORE_API_VERSION;
	cfg.bind_addr = "127.0.0.1:0";
	cfg.audio_src_mod = "nullaudio";
	cfg.audio_play_mod = "nullaudio";
	cfg.accounts = &acc;
	cfg.account_count = 1;
	cfg.on_event = on_test_event;
	cfg.user_data = &rec;

	CoreGuard guard(tsip_core_create(&cfg));
	tsip_core_t *core = guard.core;
	CHECK(core != nullptr);
	CHECK(tsip_core_start(core) == 0);

	{
		std::unique_lock<std::mutex> lock(rec.mtx);
		CHECK(rec.cv.wait_for(lock, std::chrono::seconds(5), [&] { return rec.started; }));
	}

	uint32_t uid = 0;
	CHECK(tsip_core_dial(core, 0, "102", &uid) == 0);
	{
		std::unique_lock<std::mutex> lock(rec.mtx);
		bool est = rec.cv.wait_for(lock, std::chrono::seconds(5), [&] {
			for (const auto &c : rec.call_events) {
				if (c.data.call.call_uid == uid && c.data.call.state == TSIP_CALL_ESTABLISHED)
					return true;
			}
			return false;
		});
		CHECK(est);
	}

	CHECK(tsip_core_mute(core, uid, 1) == 0);
	CHECK(tsip_core_mute(core, uid, 0) == 0);
	CHECK(tsip_core_hold(core, uid, 1) == 0);
	std::this_thread::sleep_for(std::chrono::milliseconds(50));
	CHECK(tsip_core_hold(core, uid, 0) == 0);
	std::this_thread::sleep_for(std::chrono::milliseconds(50));
	CHECK(tsip_core_send_dtmf(core, uid, '5') == 0);
	std::this_thread::sleep_for(std::chrono::milliseconds(180));

	CHECK(tsip_core_request_call_diagnostics(core, uid) == 0);
	{
		std::unique_lock<std::mutex> lock(rec.mtx);
		CHECK(rec.cv.wait_for(lock, std::chrono::seconds(5), [&] { return !rec.diag_events.empty(); }));
		const auto &d = rec.diag_events.back().data.diag;
		CHECK(std::string(d.tx_codec) == "PCMU");
		CHECK(std::string(d.rx_codec) == "PCMU");
		CHECK(d.local_rtp[0] != '\0');
		CHECK(std::string(d.remote_rtp) == "127.0.0.1:49998");
	}

	// Failed transfer must emit TSIP_TRANSFER_FAILED and keep original call open
	CHECK(tsip_core_transfer_blind(core, uid, "103") == 0);
	{
		std::unique_lock<std::mutex> lock(rec.mtx);
		bool got_fail = rec.cv.wait_for(lock, std::chrono::seconds(5), [&] {
			for (const auto &t : rec.transfer_events) {
				if (t.data.transfer.state == TSIP_TRANSFER_FAILED)
					return true;
			}
			return false;
		});
		CHECK(got_fail);
		bool closed = false;
		for (const auto &c : rec.call_events) {
			if (c.data.call.state == TSIP_CALL_CLOSED)
				closed = true;
		}
		CHECK(!closed);
	}

	// Successful transfer emits TSIP_TRANSFER_SUCCEEDED and closes call
	srv.refer_fail = false;
	CHECK(tsip_core_transfer_blind(core, uid, "104") == 0);
	{
		std::unique_lock<std::mutex> lock(rec.mtx);
		bool got_ok = rec.cv.wait_for(lock, std::chrono::seconds(5), [&] {
			bool xfer_ok = false;
			bool call_closed = false;
			for (const auto &t : rec.transfer_events) {
				if (t.data.transfer.state == TSIP_TRANSFER_SUCCEEDED)
					xfer_ok = true;
			}
			for (const auto &c : rec.call_events) {
				if (c.data.call.state == TSIP_CALL_CLOSED)
					call_closed = true;
			}
			return xfer_ok && call_closed;
		});
		CHECK(got_ok);
	}

	guard.reset();
	srv.shutdown();
	return 0;
}

#ifdef _WIN32
struct ProcMetrics {
	SIZE_T working_set_kb{0};
	SIZE_T private_kb{0};
	DWORD handle_count{0};
	DWORD thread_count{0};
};

ProcMetrics capture_proc_metrics() {
	ProcMetrics m{};
	PROCESS_MEMORY_COUNTERS_EX pmc{};
	if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&pmc), sizeof(pmc))) {
		m.working_set_kb = pmc.WorkingSetSize / 1024;
		m.private_kb = pmc.PrivateUsage / 1024;
	}
	GetProcessHandleCount(GetCurrentProcess(), &m.handle_count);
	DWORD pid = GetCurrentProcessId();
	HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
	if (snap != INVALID_HANDLE_VALUE) {
		THREADENTRY32 te{};
		te.dwSize = sizeof(te);
		if (Thread32First(snap, &te)) {
			do {
				if (te.th32OwnerProcessID == pid)
					++m.thread_count;
			} while (Thread32Next(snap, &te));
		}
		CloseHandle(snap);
	}
	return m;
}
#endif

int test_reconnection_stress_25_cycles() {
	std::printf("Running test_reconnection_stress_25_cycles (25 cycles)...\n");
	MockSipServer srv;
	CHECK(srv.start() == 0);
	std::string server_str = "127.0.0.1:" + std::to_string(srv.port);

#ifdef _WIN32
	ProcMetrics m_base = capture_proc_metrics();
	ProcMetrics m_cycle1{};
	ProcMetrics m_cycle25{};
	std::printf("  [Stress Baseline] WS=%zu KB Private=%zu KB Handles=%lu Threads=%lu\n",
	            m_base.working_set_kb, m_base.private_kb, m_base.handle_count, m_base.thread_count);
#endif

	for (int i = 0; i < 25; ++i) {
		int reg_before = srv.register_count.load();
		int sub_before = srv.subscribe_count.load();

		RecordedEvents rec;
		tsip_account_config_t acc{};
		acc.server = server_str.c_str();
		acc.user = "100";
		acc.password = "";
		acc.transport = TSIP_TRANSPORT_UDP;
		acc.reg_expires = 60;

		tsip_blf_config_t blfs[3]{};
		blfs[0] = {0, "101", 60};
		blfs[1] = {0, "102", 60};
		blfs[2] = {0, "103", 60};

		tsip_core_config_t cfg{};
		cfg.api_version = TSIP_CORE_API_VERSION;
		cfg.bind_addr = "127.0.0.1:0";
		cfg.audio_src_mod = "nullaudio";
		cfg.audio_play_mod = "nullaudio";
		cfg.accounts = &acc;
		cfg.account_count = 1;
		cfg.blf_contacts = blfs;
		cfg.blf_count = 3;
		cfg.on_event = on_test_event;
		cfg.user_data = &rec;

		CoreGuard guard(tsip_core_create(&cfg));
		tsip_core_t *core = guard.core;
		CHECK(core != nullptr);
		CHECK(tsip_core_start(core) == 0);

		{
			std::unique_lock<std::mutex> lock(rec.mtx);
			bool ok = rec.cv.wait_for(lock, std::chrono::seconds(5), [&] {
				for (auto s : rec.reg_states) {
					if (s == TSIP_REG_REGISTER_OK)
						return true;
				}
				return false;
			});
			CHECK(ok);
		}

		// Wait for all 3 BLF SUBSCRIBEs to hit MockSipServer
		auto sub_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
		while (srv.subscribe_count.load() - sub_before < 3 && std::chrono::steady_clock::now() < sub_deadline) {
			std::this_thread::sleep_for(std::chrono::milliseconds(20));
		}
		int sub_diff = srv.subscribe_count.load() - sub_before;
		if (sub_diff != 3) {
			std::fprintf(stderr, "  [Stress cycle=%d] unexpected sub_diff=%d\n", i, sub_diff);
		}
		CHECK(sub_diff == 3);
		CHECK(srv.register_count.load() - reg_before >= 1);

		guard.reset();
		CHECK(rec.stopped);

		rec.accept_events.store(false, std::memory_order_release);
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
		CHECK(rec.stale_after_destroy.load() == 0);

#ifdef _WIN32
		if (i == 0)
			m_cycle1 = capture_proc_metrics();
		else if (i == 24)
			m_cycle25 = capture_proc_metrics();
#endif
	}

#ifdef _WIN32
	std::printf("  [Stress Cycle  1] WS=%zu KB Private=%zu KB Handles=%lu Threads=%lu\n",
	            m_cycle1.working_set_kb, m_cycle1.private_kb, m_cycle1.handle_count, m_cycle1.thread_count);
	std::printf("  [Stress Cycle 25] WS=%zu KB Private=%zu KB Handles=%lu Threads=%lu\n",
	            m_cycle25.working_set_kb, m_cycle25.private_kb, m_cycle25.handle_count, m_cycle25.thread_count);
	std::fflush(stdout);
	CHECK(m_cycle25.handle_count <= m_cycle1.handle_count + 50);
	CHECK(m_cycle25.thread_count <= m_cycle1.thread_count + 4);
#endif

	srv.shutdown();
	return 0;
}

int test_local_hangup_remote_hangup_cancel_reject_and_redial() {
	std::printf("Running test_local_hangup_remote_hangup_cancel_reject_and_redial...\n");
	MockSipServer srv;
	srv.answer_invites = true;
	CHECK(srv.start() == 0);
	std::string server_str = "127.0.0.1:" + std::to_string(srv.port);

	RecordedEvents rec;
	tsip_account_config_t acc{};
	acc.server = server_str.c_str();
	acc.user = "100";
	acc.password = "";
	acc.transport = TSIP_TRANSPORT_UDP;
	acc.reg_expires = 60;

	tsip_core_config_t cfg{};
	cfg.api_version = TSIP_CORE_API_VERSION;
	cfg.bind_addr = "127.0.0.1:0";
	cfg.audio_src_mod = "nullaudio";
	cfg.audio_play_mod = "nullaudio";
	cfg.accounts = &acc;
	cfg.account_count = 1;
	cfg.on_event = on_test_event;
	cfg.user_data = &rec;

	CoreGuard guard(tsip_core_create(&cfg));
	tsip_core_t *core = guard.core;
	CHECK(core != nullptr);
	CHECK(tsip_core_start(core) == 0);
	{
		std::unique_lock<std::mutex> lock(rec.mtx);
		bool reg_ok = rec.cv.wait_for(lock, std::chrono::seconds(5), [&] {
			for (auto s : rec.reg_states) {
				if (s == TSIP_REG_REGISTER_OK)
					return true;
			}
			return false;
		});
		CHECK(reg_ok);
	}

	auto wait_call_state = [&](uint32_t uid, tsip_call_state_t target, int *out_code = nullptr) -> bool {
		std::unique_lock<std::mutex> lock(rec.mtx);
		return rec.cv.wait_for(lock, std::chrono::seconds(5), [&] {
			for (const auto &c : rec.call_events) {
				if (c.data.call.call_uid == uid && c.data.call.state == target) {
					if (out_code)
						*out_code = c.data.call.sip_code;
					return true;
				}
			}
			return false;
		});
	};

	// 1. Local hangup on established call emits TSIP_CALL_CLOSED, sends BYE, and resists duplicate hangup
	uint32_t uid1 = 0;
	int bye_before = srv.bye_count.load();
	CHECK(tsip_core_dial(core, 0, "102", &uid1) == 0);
	CHECK(wait_call_state(uid1, TSIP_CALL_ESTABLISHED));
	CHECK(tsip_core_hangup(core, uid1, 0, nullptr) == 0);
	CHECK(wait_call_state(uid1, TSIP_CALL_CLOSED));
	auto bye_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
	while (srv.bye_count.load() == bye_before && std::chrono::steady_clock::now() < bye_deadline) {
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
	}
	CHECK(srv.bye_count.load() > bye_before);
	// Second hangup on already-closed call must not crash or fail
	CHECK(tsip_core_hangup(core, uid1, 0, nullptr) == 0);
	std::this_thread::sleep_for(std::chrono::milliseconds(40));

	// 2. Local cancel while ringing (180 Ringing -> hangup -> CANCEL -> TSIP_CALL_CLOSED -> redial)
	srv.ring_only = true;
	uint32_t uid2 = 0;
	int cancel_before = srv.cancel_count.load();
	CHECK(tsip_core_dial(core, 0, "105", &uid2) == 0);
	CHECK(wait_call_state(uid2, TSIP_CALL_RINGING));
	CHECK(tsip_core_hangup(core, uid2, 0, nullptr) == 0);
	CHECK(wait_call_state(uid2, TSIP_CALL_CLOSED));
	auto cancel_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
	while (srv.cancel_count.load() == cancel_before && std::chrono::steady_clock::now() < cancel_deadline) {
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
	}
	CHECK(srv.cancel_count.load() > cancel_before);

	// 3. Immediate redial + remote hangup (BYE from PBX)
	srv.ring_only = false;
	srv.remote_bye_on_ack = true;
	uint32_t uid3 = 0;
	CHECK(tsip_core_dial(core, 0, "102", &uid3) == 0);
	CHECK(wait_call_state(uid3, TSIP_CALL_ESTABLISHED));
	CHECK(wait_call_state(uid3, TSIP_CALL_CLOSED));

	// 4. Remote rejection (486 Busy Here) + recovery call
	srv.reject_invite = true;
	uint32_t uid4 = 0;
	int scode4 = 0;
	CHECK(tsip_core_dial(core, 0, "102", &uid4) == 0);
	CHECK(wait_call_state(uid4, TSIP_CALL_CLOSED, &scode4));
	CHECK(scode4 == 486);

	srv.reject_invite = false;
	uint32_t uid5 = 0;
	CHECK(tsip_core_dial(core, 0, "102", &uid5) == 0);
	CHECK(wait_call_state(uid5, TSIP_CALL_ESTABLISHED));
	CHECK(tsip_core_hangup(core, uid5, 0, nullptr) == 0);
	CHECK(wait_call_state(uid5, TSIP_CALL_CLOSED));

	guard.reset();
	srv.shutdown();
	return 0;
}

int test_blf_add_remove_reconnect_and_call_sequence() {
	std::printf("Running test_blf_add_remove_reconnect_and_call_sequence...\n");
	MockSipServer srv;
	srv.answer_invites = true;
	CHECK(srv.start() == 0);
	std::string server_str = "127.0.0.1:" + std::to_string(srv.port);

	auto run_session = [&](const std::vector<std::string> &exts, int calls_to_place) -> int {
		int sub_before = srv.subscribe_count.load();
		RecordedEvents rec;

		tsip_account_config_t acc{};
		acc.server = server_str.c_str();
		acc.user = "100";
		acc.password = "";
		acc.transport = TSIP_TRANSPORT_UDP;
		acc.reg_expires = 60;

		std::vector<tsip_blf_config_t> blfs;
		blfs.reserve(exts.size());
		for (const auto &e : exts) {
			blfs.push_back({0, e.c_str(), 60});
		}

		tsip_core_config_t cfg{};
		cfg.api_version = TSIP_CORE_API_VERSION;
		cfg.bind_addr = "127.0.0.1:0";
		cfg.audio_src_mod = "nullaudio";
		cfg.audio_play_mod = "nullaudio";
		cfg.accounts = &acc;
		cfg.account_count = 1;
		cfg.blf_contacts = blfs.empty() ? nullptr : blfs.data();
		cfg.blf_count = static_cast<uint32_t>(blfs.size());
		cfg.on_event = on_test_event;
		cfg.user_data = &rec;

		CoreGuard guard(tsip_core_create(&cfg));
		tsip_core_t *core = guard.core;
		CHECK(core != nullptr);
		CHECK(tsip_core_start(core) == 0);
		{
			std::unique_lock<std::mutex> lock(rec.mtx);
			bool ok = rec.cv.wait_for(lock, std::chrono::seconds(5), [&] {
				for (auto s : rec.reg_states) {
					if (s == TSIP_REG_REGISTER_OK)
						return true;
				}
				return false;
			});
			CHECK(ok);
		}

		auto sub_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
		while (srv.subscribe_count.load() - sub_before < static_cast<int>(exts.size()) &&
		       std::chrono::steady_clock::now() < sub_deadline) {
			std::this_thread::sleep_for(std::chrono::milliseconds(20));
		}
		CHECK(srv.subscribe_count.load() - sub_before == static_cast<int>(exts.size()));

		for (int c = 0; c < calls_to_place; ++c) {
			uint32_t uid = 0;
			CHECK(tsip_core_dial(core, 0, "102", &uid) == 0);
			{
				std::unique_lock<std::mutex> lock(rec.mtx);
				bool est = rec.cv.wait_for(lock, std::chrono::seconds(5), [&] {
					for (const auto &ev : rec.call_events) {
						if (ev.data.call.call_uid == uid && ev.data.call.state == TSIP_CALL_ESTABLISHED)
							return true;
					}
					return false;
				});
				CHECK(est);
			}
			CHECK(tsip_core_hangup(core, uid, 0, nullptr) == 0);
			{
				std::unique_lock<std::mutex> lock(rec.mtx);
				bool closed = rec.cv.wait_for(lock, std::chrono::seconds(5), [&] {
					for (const auto &ev : rec.call_events) {
						if (ev.data.call.call_uid == uid && ev.data.call.state == TSIP_CALL_CLOSED)
							return true;
					}
					return false;
				});
				CHECK(closed);
			}
		}

		guard.reset();
		CHECK(rec.stopped);
		return 0;
	};

	// Repeat add BLF -> remove BLF -> reconnect -> place multiple calls -> hang up -> redial
	CHECK(run_session({"101"}, 1) == 0);
	CHECK(run_session({"101", "102", "105"}, 2) == 0);
	CHECK(run_session({"101", "105"}, 2) == 0);

	srv.shutdown();
	return 0;
}

static int test_m3b_duplicate_hangup_and_rapid_cycles() {
	MockSipServer srv;
	srv.answer_invites = true;
	CHECK(srv.start() == 0);

	RecordedEvents rec;
	std::string server_str = "127.0.0.1:" + std::to_string(srv.port);
	tsip_account_config_t acc{};
	acc.server = server_str.c_str();
	acc.user = "100";
	acc.password = "";
	acc.transport = TSIP_TRANSPORT_UDP;
	acc.reg_expires = 60;

	tsip_core_config_t cfg{};
	cfg.api_version = TSIP_CORE_API_VERSION;
	cfg.bind_addr = "127.0.0.1:0";
	cfg.audio_src_mod = "nullaudio";
	cfg.audio_play_mod = "nullaudio";
	cfg.accounts = &acc;
	cfg.account_count = 1;
	cfg.on_event = on_test_event;
	cfg.user_data = &rec;

	CoreGuard guard(tsip_core_create(&cfg));
	CHECK(guard.core != nullptr);
	CHECK(tsip_core_start(guard.core) == 0);
	{
		std::unique_lock<std::mutex> lock(rec.mtx);
		CHECK(rec.cv.wait_for(lock, std::chrono::seconds(5), [&] { return rec.started; }));
	}

	for (int i = 0; i < 4; ++i) {
		uint32_t uid = 0;
		CHECK(tsip_core_dial(guard.core, 0, "102", &uid) == 0);
		{
			std::unique_lock<std::mutex> lock(rec.mtx);
			CHECK(rec.cv.wait_for(lock, std::chrono::seconds(5), [&] {
				for (const auto &ev : rec.call_events) {
					if (ev.data.call.call_uid == uid && ev.data.call.state == TSIP_CALL_ESTABLISHED)
						return true;
				}
				return false;
			}));
		}
		// Rapid double hangup must not crash or emit duplicate TSIP_CALL_CLOSED
		CHECK(tsip_core_hangup(guard.core, uid, 0, nullptr) == 0);
		CHECK(tsip_core_hangup(guard.core, uid, 0, nullptr) == 0);
		{
			std::unique_lock<std::mutex> lock(rec.mtx);
			CHECK(rec.cv.wait_for(lock, std::chrono::seconds(5), [&] {
				for (const auto &ev : rec.call_events) {
					if (ev.data.call.call_uid == uid && ev.data.call.state == TSIP_CALL_CLOSED)
						return true;
				}
				return false;
			}));
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(40));
		{
			std::lock_guard<std::mutex> lock(rec.mtx);
			int closed_cnt = 0;
			for (const auto &ev : rec.call_events) {
				if (ev.data.call.call_uid == uid && ev.data.call.state == TSIP_CALL_CLOSED)
					++closed_cnt;
			}
			CHECK(closed_cnt == 1);
		}
	}

	guard.reset();
	srv.shutdown();
	return 0;
}

#if defined(TSIP_HAS_TLS_SRTP) && TSIP_HAS_TLS_SRTP
static int test_m3b_tls_cert_validation_and_srtp_policy() {
	CHECK(tsip_core_has_tls_srtp() == 1);

	// 1. Real OpenSSL X509 chain + hostname/SAN validation test
	EVP_PKEY *ca_key = EVP_RSA_gen(2048);
	EVP_PKEY *srv_key = EVP_RSA_gen(2048);
	CHECK(ca_key != nullptr && srv_key != nullptr);

	X509 *ca_cert = X509_new();
	X509_set_version(ca_cert, 2);
	ASN1_INTEGER_set(X509_get_serialNumber(ca_cert), 1);
	X509_gmtime_adj(X509_getm_notBefore(ca_cert), -3600);
	X509_gmtime_adj(X509_getm_notAfter(ca_cert), 86400);
	X509_set_pubkey(ca_cert, ca_key);
	X509_NAME *ca_name = X509_NAME_new();
	X509_NAME_add_entry_by_txt(ca_name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char *>("tSIP-Test-CA"), -1, -1, 0);
	X509_set_subject_name(ca_cert, ca_name);
	X509_set_issuer_name(ca_cert, ca_name);
	X509V3_CTX v3ctx;
	X509V3_set_ctx_nodb(&v3ctx);
	X509V3_set_ctx(&v3ctx, ca_cert, ca_cert, nullptr, nullptr, 0);
	X509_EXTENSION *bc = X509V3_EXT_conf_nid(nullptr, &v3ctx, NID_basic_constraints, const_cast<char *>("critical,CA:TRUE"));
	X509_add_ext(ca_cert, bc, -1);
	X509_EXTENSION_free(bc);
	X509_sign(ca_cert, ca_key, EVP_sha256());

	X509 *srv_cert = X509_new();
	X509_set_version(srv_cert, 2);
	ASN1_INTEGER_set(X509_get_serialNumber(srv_cert), 2);
	X509_gmtime_adj(X509_getm_notBefore(srv_cert), -3600);
	X509_gmtime_adj(X509_getm_notAfter(srv_cert), 86400);
	X509_set_pubkey(srv_cert, srv_key);
	X509_NAME *srv_name = X509_NAME_new();
	X509_NAME_add_entry_by_txt(srv_name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char *>("pbx.test.local"), -1, -1, 0);
	X509_set_subject_name(srv_cert, srv_name);
	X509_set_issuer_name(srv_cert, ca_name);
	X509_NAME_free(srv_name);
	X509_NAME_free(ca_name);
	X509V3_set_ctx(&v3ctx, ca_cert, srv_cert, nullptr, nullptr, 0);
	X509_EXTENSION *san = X509V3_EXT_conf_nid(nullptr, &v3ctx, NID_subject_alt_name, const_cast<char *>("DNS:pbx.test.local,IP:127.0.0.1"));
	X509_add_ext(srv_cert, san, -1);
	X509_EXTENSION_free(san);
	X509_sign(srv_cert, ca_key, EVP_sha256());

	// 1a. Untrusted store must reject srv_cert
	{
		X509_STORE *empty_store = X509_STORE_new();
		X509_STORE_CTX *sctx = X509_STORE_CTX_new();
		X509_STORE_CTX_init(sctx, empty_store, srv_cert, nullptr);
		CHECK(X509_verify_cert(sctx) == 0);
		X509_STORE_CTX_free(sctx);
		X509_STORE_free(empty_store);
	}
	// 1b. Trusted CA store + matching SAN accepts pbx.test.local, rejects wrong.test.local
	{
		X509_STORE *trusted = X509_STORE_new();
		X509_STORE_add_cert(trusted, ca_cert);

		X509_STORE_CTX *ok_ctx = X509_STORE_CTX_new();
		X509_STORE_CTX_init(ok_ctx, trusted, srv_cert, nullptr);
		X509_VERIFY_PARAM_set1_host(X509_STORE_CTX_get0_param(ok_ctx), "pbx.test.local", 0);
		CHECK(X509_verify_cert(ok_ctx) == 1);
		X509_STORE_CTX_free(ok_ctx);

		X509_STORE_CTX *bad_host = X509_STORE_CTX_new();
		X509_STORE_CTX_init(bad_host, trusted, srv_cert, nullptr);
		X509_VERIFY_PARAM_set1_host(X509_STORE_CTX_get0_param(bad_host), "wrong.test.local", 0);
		CHECK(X509_verify_cert(bad_host) == 0);
		X509_STORE_CTX_free(bad_host);

		X509_STORE_free(trusted);
	}

	X509_free(srv_cert);
	X509_free(ca_cert);
	EVP_PKEY_free(srv_key);
	EVP_PKEY_free(ca_key);

	// 2. Mandatory SRTP policy must reject plaintext RTP/AVP response from MockSipServer
	{
		MockSipServer srv;
		srv.answer_invites = true;
		CHECK(srv.start() == 0);
		std::string server_str = "127.0.0.1:" + std::to_string(srv.port);

		RecordedEvents rec;
		tsip_account_config_t acc{};
		acc.server = server_str.c_str();
		acc.user = "100";
		acc.password = "";
		acc.transport = TSIP_TRANSPORT_UDP;
		acc.reg_expires = 60;
		acc.media_enc = TSIP_MEDIA_ENC_SRTP_MANDATORY;

		tsip_core_config_t cfg{};
		cfg.api_version = TSIP_CORE_API_VERSION;
		cfg.bind_addr = "127.0.0.1:0";
		cfg.audio_src_mod = "nullaudio";
		cfg.audio_play_mod = "nullaudio";
		cfg.log_sip = 1;
		cfg.accounts = &acc;
		cfg.account_count = 1;
		cfg.on_event = on_test_event;
		cfg.user_data = &rec;

		CoreGuard guard(tsip_core_create(&cfg));
		CHECK(guard.core != nullptr);
		CHECK(tsip_core_start(guard.core) == 0);
		{
			std::unique_lock<std::mutex> lock(rec.mtx);
			CHECK(rec.cv.wait_for(lock, std::chrono::seconds(5), [&] { return rec.started; }));
		}

		uint32_t uid = 0;
		CHECK(tsip_core_dial(guard.core, 0, "102", &uid) == 0);
		{
			std::unique_lock<std::mutex> lock(rec.mtx);
			bool saw_close = rec.cv.wait_for(lock, std::chrono::seconds(5), [&] {
				for (const auto &ev : rec.call_events) {
					if (ev.data.call.call_uid == uid && ev.data.call.state == TSIP_CALL_CLOSED)
						return true;
				}
				return false;
			});
			CHECK(saw_close);
		}
		{
			std::lock_guard<std::mutex> lock(rec.mtx);
			for (const auto &l : rec.logs) {
				if (l.find("inline:") != std::string::npos) {
					CHECK(l.find("inline:[REDACTED]") != std::string::npos);
				}
			}
		}
		guard.reset();
		srv.shutdown();
	}

	return 0;
}
#endif

static int test_m4_call_outcome_classification_and_metadata() {
	// Direct deterministic outcome classification matrix (v2 with offered state)
	CHECK(tsip_core_classify_call_outcome_v2(TSIP_CALL_DIR_INBOUND, 1, 1, 0, 200, "Normal") == TSIP_CALL_DISP_ANSWERED);
	CHECK(tsip_core_classify_call_outcome_v2(TSIP_CALL_DIR_OUTBOUND, 0, 1, 1, 200, "Local hangup") == TSIP_CALL_DISP_ANSWERED);
	CHECK(tsip_core_classify_call_outcome_v2(TSIP_CALL_DIR_INBOUND, 1, 0, 1, 486, "Declined") == TSIP_CALL_DISP_DECLINED);
	CHECK(tsip_core_classify_call_outcome_v2(TSIP_CALL_DIR_OUTBOUND, 0, 0, 1, 0, "Local hangup") == TSIP_CALL_DISP_OUTBOUND_CANCELED);
	// Offered inbound call terminated by CANCEL (487 / "End of call (CANCEL received)" / "Unknown error") -> Missed
	CHECK(tsip_core_classify_call_outcome_v2(TSIP_CALL_DIR_INBOUND, 1, 0, 0, 487, "Request Terminated") == TSIP_CALL_DISP_MISSED);
	CHECK(tsip_core_classify_call_outcome_v2(TSIP_CALL_DIR_INBOUND, 1, 0, 0, 0, "End of call (CANCEL received)") == TSIP_CALL_DISP_MISSED);
	CHECK(tsip_core_classify_call_outcome_v2(TSIP_CALL_DIR_INBOUND, 1, 0, 0, 0, "Unknown error") == TSIP_CALL_DISP_MISSED);
	CHECK(tsip_core_classify_call_outcome_v2(TSIP_CALL_DIR_INBOUND, 1, 0, 0, 480, "Temporarily Unavailable") == TSIP_CALL_DISP_MISSED);
	// Inbound call NOT offered to user must NOT be marked Missed
	CHECK(tsip_core_classify_call_outcome_v2(TSIP_CALL_DIR_INBOUND, 0, 0, 0, 487, "Request Terminated") == TSIP_CALL_DISP_UNKNOWN);
	CHECK(tsip_core_classify_call_outcome_v2(TSIP_CALL_DIR_INBOUND, 1, 0, 0, 487, "Call completed elsewhere") == TSIP_CALL_DISP_ANSWERED_ELSEWHERE);
	CHECK(tsip_core_classify_call_outcome_v2(TSIP_CALL_DIR_OUTBOUND, 0, 0, 0, 486, "Busy Here") == TSIP_CALL_DISP_FAILED);
	CHECK(tsip_core_classify_call_outcome_v2(TSIP_CALL_DIR_UNKNOWN, 0, 0, 0, 0, "") == TSIP_CALL_DISP_UNKNOWN);

	// Loopback call metadata verification (direction, disposition, UTC timestamps)
	MockSipServer srv;
	srv.answer_invites = true;
	CHECK(srv.start() == 0);

	RecordedEvents rec;
	std::string server_str = "127.0.0.1:" + std::to_string(srv.port);
	tsip_account_config_t acc{};
	acc.server = server_str.c_str();
	acc.user = "100";
	acc.password = "";
	acc.transport = TSIP_TRANSPORT_UDP;
	acc.reg_expires = 60;

	tsip_core_config_t cfg{};
	cfg.api_version = TSIP_CORE_API_VERSION;
	cfg.bind_addr = "127.0.0.1:0";
	cfg.audio_src_mod = "nullaudio";
	cfg.audio_play_mod = "nullaudio";
	cfg.accounts = &acc;
	cfg.account_count = 1;
	cfg.on_event = on_test_event;
	cfg.user_data = &rec;

	CoreGuard guard(tsip_core_create(&cfg));
	CHECK(guard.core != nullptr);
	CHECK(tsip_core_start(guard.core) == 0);
	{
		std::unique_lock<std::mutex> lock(rec.mtx);
		CHECK(rec.cv.wait_for(lock, std::chrono::seconds(5), [&] { return rec.started; }));
	}

	uint32_t uid = 0;
	CHECK(tsip_core_dial(guard.core, 0, "102", &uid) == 0);
	{
		std::unique_lock<std::mutex> lock(rec.mtx);
		CHECK(rec.cv.wait_for(lock, std::chrono::seconds(5), [&] {
			for (const auto &ev : rec.call_events) {
				if (ev.data.call.call_uid == uid && ev.data.call.state == TSIP_CALL_ESTABLISHED)
					return true;
			}
			return false;
		}));
	}
	CHECK(tsip_core_hangup(guard.core, uid, 0, nullptr) == 0);
	{
		std::unique_lock<std::mutex> lock(rec.mtx);
		tsip_event_t closed_ev{};
		bool found = rec.cv.wait_for(lock, std::chrono::seconds(5), [&] {
			for (const auto &ev : rec.call_events) {
				if (ev.data.call.call_uid == uid && ev.data.call.state == TSIP_CALL_CLOSED) {
					closed_ev = ev;
					return true;
				}
			}
			return false;
		});
		CHECK(found);
		CHECK(closed_ev.data.call.direction == TSIP_CALL_DIR_OUTBOUND);
		CHECK(closed_ev.data.call.disposition == TSIP_CALL_DISP_ANSWERED);
		CHECK(closed_ev.data.call.started_utc_ms > 0);
		CHECK(closed_ev.data.call.connected_utc_ms >= closed_ev.data.call.started_utc_ms);
		CHECK(closed_ev.data.call.ended_utc_ms >= closed_ev.data.call.connected_utc_ms);
	}

	guard.reset();
	srv.shutdown();
	return 0;
}

int test_v050_mwi_parser_and_pcm16_volume() {
	std::printf("[TEST] v0.5.0 MWI RFC 3842 parser & PCM16 speaker volume scaling\n");

	tsip_mwi_info_t info{};
	const char *body1 =
	    "Messages-Waiting: yes\r\n"
	    "Message-Account: sip:*97@192.168.16.10\r\n"
	    "Voice-Message: 3/5 (1/0)\r\n";
	if (tsip_core_parse_mwi_body(body1, std::strlen(body1), &info) != 0)
		return 1;
	if (info.supported != 1 || info.messages_waiting != 1 ||
	    info.voice_new != 3 || info.voice_old != 5 ||
	    info.voice_urgent_new != 1 || info.voice_urgent_old != 0)
		return 1;

	const char *body27 = "Messages-Waiting: yes\r\nVoice-Message: 2/7\r\n";
	if (tsip_core_parse_mwi_body(body27, std::strlen(body27), &info) != 0)
		return 1;
	if (info.supported != 1 || info.messages_waiting != 1 || info.voice_new != 2 || info.voice_old != 7)
		return 1;

	const char *body2 = "messages-waiting: NO\nvoice-message: 0/2\n";
	if (tsip_core_parse_mwi_body(body2, std::strlen(body2), &info) != 0)
		return 1;
	if (info.supported != 1 || info.messages_waiting != 0 || info.voice_new != 0 || info.voice_old != 2)
		return 1;

	if (tsip_core_parse_mwi_body("", 0, &info) == 0)
		return 1;
	if (tsip_core_parse_mwi_body("Voice-Message: 1/0\n", 19, &info) == 0)
		return 1;

	int16_t pcm[4] = {INT16_MAX, INT16_MIN, 1000, -1000};
	tsip_core_scale_pcm16(pcm, 4, 100);
	if (pcm[0] != INT16_MAX || pcm[1] != INT16_MIN || pcm[2] != 1000 || pcm[3] != -1000)
		return 1;

	tsip_core_scale_pcm16(pcm, 4, 50);
	if (pcm[2] != 500 || pcm[3] != -500)
		return 1;

	tsip_core_scale_pcm16(pcm, 4, 0);
	if (pcm[0] != 0 || pcm[1] != 0 || pcm[2] != 0 || pcm[3] != 0)
		return 1;

	if (tsip_core_set_speaker_volume(nullptr, 75) != 0)
		return 1;

	return 0;
}

} // namespace

int main() {
#ifdef _WIN32
	WSADATA wsa{};
	WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
	int rc = 0;
	rc |= test_api_argument_validation();
	rc |= test_invalid_config_handling();
	rc |= test_repeated_start_stop_cycles();
	rc |= test_registration_and_blf_loopback();
	rc |= test_blf_malformed_xml_and_resubscribe();
	rc |= test_registration_failure_loopback();
	rc |= test_outbound_dial_loopback();
#ifdef _WIN32
	rc |= test_audio_failure_handling_and_nullaudio_opt_in();
#endif
	rc |= test_call_dtmf_hold_mute_diagnostics_and_transfer();
	rc |= test_local_hangup_remote_hangup_cancel_reject_and_redial();
	rc |= test_blf_add_remove_reconnect_and_call_sequence();
	rc |= test_reconnection_stress_25_cycles();
	rc |= test_m3b_duplicate_hangup_and_rapid_cycles();
#if defined(TSIP_HAS_TLS_SRTP) && TSIP_HAS_TLS_SRTP
	rc |= test_m3b_tls_cert_validation_and_srtp_policy();
#endif
	rc |= test_m4_call_outcome_classification_and_metadata();
	rc |= test_v050_mwi_parser_and_pcm16_volume();

	if (rc == 0) {
		std::printf("ALL UNIT TESTS PASSED\n");
	}
#ifdef _WIN32
	WSACleanup();
#endif
	return rc;
}
