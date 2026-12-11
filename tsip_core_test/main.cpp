#include "tsip_core.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <termios.h>
#include <unistd.h>
#endif

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

namespace {

struct TestState {
	std::mutex mtx;
	std::condition_variable cv;
	bool started = false;
	bool init_failed = false;
	bool stopped = false;
	tsip_reg_state_t last_reg_state = TSIP_REG_UNREGISTER_OK;
};

std::string trim(const std::string &s) {
	size_t start = s.find_first_not_of(" \t\r\n");
	if (start == std::string::npos)
		return "";
	size_t end = s.find_last_not_of(" \t\r\n");
	return s.substr(start, end - start + 1);
}

std::string prompt_line(const char *label, const char *def_val = nullptr) {
	if (def_val && def_val[0]) {
		std::printf("%s [%s]: ", label, def_val);
	} else {
		std::printf("%s: ", label);
	}
	std::fflush(stdout);
	std::string val;
	std::getline(std::cin, val);
	val = trim(val);
	if (val.empty() && def_val) {
		return std::string(def_val);
	}
	return val;
}

std::string read_password_masked() {
	if (const char *env_pw = std::getenv("TSIP_TEST_PASSWORD")) {
		return std::string(env_pw);
	}
	std::printf("Enter SIP password (hidden): ");
	std::fflush(stdout);
	std::string pwd;
#ifdef _WIN32
	HANDLE hStdin = GetStdHandle(STD_INPUT_HANDLE);
	DWORD mode = 0;
	bool changed = false;
	if (hStdin != INVALID_HANDLE_VALUE && GetConsoleMode(hStdin, &mode)) {
		SetConsoleMode(hStdin, mode & ~ENABLE_ECHO_INPUT);
		changed = true;
	}
	std::getline(std::cin, pwd);
	if (changed) {
		SetConsoleMode(hStdin, mode);
	}
#else
	struct termios oldt{}, newt{};
	bool changed = false;
	if (tcgetattr(STDIN_FILENO, &oldt) == 0) {
		newt = oldt;
		newt.c_lflag &= ~static_cast<tcflag_t>(ECHO);
		tcsetattr(STDIN_FILENO, TCSANOW, &newt);
		changed = true;
	}
	std::getline(std::cin, pwd);
	if (changed) {
		tcsetattr(STDIN_FILENO, TCSANOW, &oldt);
	}
#endif
	std::printf("\n");
	return pwd;
}

const char *reg_state_str(tsip_reg_state_t s) {
	switch (s) {
	case TSIP_REG_UNREGISTER_OK: return "UNREGISTER_OK";
	case TSIP_REG_REGISTERING: return "REGISTERING";
	case TSIP_REG_REGISTER_OK: return "REGISTER_OK";
	case TSIP_REG_REGISTER_FAIL: return "REGISTER_FAIL";
	case TSIP_REG_UNREGISTERING: return "UNREGISTERING";
	case TSIP_REG_UNREGISTER_FAIL: return "UNREGISTER_FAIL";
	default: return "UNKNOWN";
	}
}

const char *blf_state_str(tsip_blf_state_t s) {
	switch (s) {
	case TSIP_BLF_UNKNOWN: return "UNAVAILABLE/UNKNOWN";
	case TSIP_BLF_TERMINATED: return "AVAILABLE/IDLE";
	case TSIP_BLF_EARLY: return "RINGING";
	case TSIP_BLF_CONFIRMED: return "BUSY";
	default: return "?";
	}
}

const char *call_state_str(tsip_call_state_t s) {
	switch (s) {
	case TSIP_CALL_CLOSED: return "CLOSED";
	case TSIP_CALL_INCOMING: return "INCOMING";
	case TSIP_CALL_OUTGOING: return "OUTGOING";
	case TSIP_CALL_TRYING: return "TRYING";
	case TSIP_CALL_RINGING: return "RINGING";
	case TSIP_CALL_PROGRESS: return "PROGRESS";
	case TSIP_CALL_ESTABLISHED: return "ESTABLISHED";
	case TSIP_CALL_TRANSFER: return "TRANSFER";
	case TSIP_CALL_TRANSFER_OOD: return "TRANSFER_OOD";
	default: return "?";
	}
}

void on_core_event(const tsip_event_t *ev, void *user_data) {
	auto *st = static_cast<TestState *>(user_data);
	if (!ev || !st)
		return;

	switch (ev->type) {
	case TSIP_EVENT_APP_STATE:
		std::printf("[APP] state=%d err=%d\n", static_cast<int>(ev->data.app.state), ev->data.app.err_code);
		{
			std::lock_guard<std::mutex> lock(st->mtx);
			if (ev->data.app.state == TSIP_APP_STARTED)
				st->started = true;
			else if (ev->data.app.state == TSIP_APP_INIT_FAILED || ev->data.app.state == TSIP_APP_START_FAILED)
				st->init_failed = true;
			else if (ev->data.app.state == TSIP_APP_STOPPED)
				st->stopped = true;
		}
		st->cv.notify_all();
		break;

	case TSIP_EVENT_REG_STATE:
		std::printf("[REG] acc=%d state=%s code=%d reason=%s\n",
		            ev->data.reg.account_id,
		            reg_state_str(ev->data.reg.state),
		            ev->data.reg.sip_code,
		            ev->data.reg.reason);
		{
			std::lock_guard<std::mutex> lock(st->mtx);
			st->last_reg_state = ev->data.reg.state;
		}
		st->cv.notify_all();
		break;

	case TSIP_EVENT_BLF_STATE:
		std::printf("[BLF] contact=%d state=%s dir=%d remote=%s (%s)\n",
		            ev->data.blf.contact_id,
		            blf_state_str(ev->data.blf.state),
		            static_cast<int>(ev->data.blf.direction),
		            ev->data.blf.remote_identity,
		            ev->data.blf.remote_display);
		break;

	case TSIP_EVENT_CALL_STATE:
		std::printf("[CALL] uid=%u acc=%d state=%s code=%d peer=%s (%s) reason=%s\n",
		            ev->data.call.call_uid,
		            ev->data.call.account_id,
		            call_state_str(ev->data.call.state),
		            ev->data.call.sip_code,
		            ev->data.call.peer,
		            ev->data.call.peer_display,
		            ev->data.call.reason);
		break;

	case TSIP_EVENT_LOG:
		std::printf("[RE] %s", ev->data.log.message);
		if (ev->data.log.message[0] &&
		    ev->data.log.message[std::strlen(ev->data.log.message) - 1] != '\n') {
			std::printf("\n");
		}
		break;
	}
	std::fflush(stdout);
}

void print_usage(const char *exe) {
	std::printf(
	    "Usage:\n"
	    "  %s --smoke\n"
	    "  %s [--server <host>] [--port <5060>] [--transport udp|tcp|tls] [--proxy <host[:port]>] [--bind <ip[:port]>] [--user <ext>] [--auth-user <user>] [--blf <ext>]... [--log-sip]\n"
	    "If required fields are omitted, interactive setup prompts for them.\n"
	    "SIP password is always read securely (hidden console input or TSIP_TEST_PASSWORD); --pass is disallowed.\n",
	    exe, exe);
}

} // namespace

int main(int argc, char **argv) {
	bool smoke = false;
	bool log_sip = false;
	std::string server;
	int port = 5060;
	bool port_set = false;
	std::string proxy;
	std::string bind_addr;
	std::string user;
	std::string auth_user;
	std::vector<std::string> blf_exts;
	tsip_transport_t transport = TSIP_TRANSPORT_UDP;
	bool transport_set = false;

	for (int i = 1; i < argc; ++i) {
		std::string arg = argv[i];
		if (arg == "--smoke") {
			smoke = true;
		} else if (arg == "--server" && i + 1 < argc) {
			server = argv[++i];
		} else if (arg == "--port" && i + 1 < argc) {
			port = std::atoi(argv[++i]);
			port_set = true;
		} else if (arg == "--proxy" && i + 1 < argc) {
			proxy = argv[++i];
		} else if (arg == "--bind" && i + 1 < argc) {
			bind_addr = argv[++i];
		} else if (arg == "--log-sip") {
			log_sip = true;
		} else if (arg == "--user" && i + 1 < argc) {
			user = argv[++i];
		} else if (arg == "--auth-user" && i + 1 < argc) {
			auth_user = argv[++i];
		} else if (arg == "--blf" && i + 1 < argc) {
			blf_exts.emplace_back(argv[++i]);
		} else if (arg == "--transport" && i + 1 < argc) {
			std::string t = argv[++i];
			transport_set = true;
			if (t == "tcp" || t == "TCP")
				transport = TSIP_TRANSPORT_TCP;
			else if (t == "tls" || t == "TLS")
				transport = TSIP_TRANSPORT_TLS;
			else
				transport = TSIP_TRANSPORT_UDP;
		} else if (arg == "--pass") {
			std::fprintf(stderr, "Error: --pass is disallowed on command line for security. Use interactive prompt or TSIP_TEST_PASSWORD.\n");
			return 1;
		} else if (arg == "--help" || arg == "-h") {
			print_usage(argv[0]);
			return 0;
		}
	}

	std::string pass;
	std::string server_with_port;
	if (!smoke) {
		if (server.empty() || user.empty()) {
			std::printf("=== tSIP Core Interactive SIP Setup ===\n");
		}
		if (server.empty()) {
			server = prompt_line("SIP Server address (IP or hostname)");
		}
		if (!transport_set) {
			std::string t = prompt_line("SIP Transport (udp/tcp/tls)", "udp");
			if (t == "tcp" || t == "TCP")
				transport = TSIP_TRANSPORT_TCP;
			else if (t == "tls" || t == "TLS")
				transport = TSIP_TRANSPORT_TLS;
			else
				transport = TSIP_TRANSPORT_UDP;
		}
		if (transport == TSIP_TRANSPORT_TLS) {
			std::fprintf(stderr,
			             "Unsupported: TLS transport is not enabled in Milestone 1 (OpenSSL 1.1 EOL; OpenSSL 3.x upgrade pending).\n"
			             "Please test using UDP or TCP on an approved test server.\n");
			return 1;
		}
		if (!port_set && server.find(':') == std::string::npos) {
			std::string p_str = prompt_line("SIP Port", "5060");
			port = std::atoi(p_str.c_str());
			if (port <= 0 || port > 65535) {
				std::fprintf(stderr, "Invalid SIP port.\n");
				return 1;
			}
		}
		if (proxy.empty() && argc == 1) {
			proxy = prompt_line("Outbound proxy (optional, Enter for none)", "");
		}
		if (user.empty()) {
			user = prompt_line("SIP Extension / Username");
		}
		if (auth_user.empty() && argc == 1) {
			auth_user = prompt_line("Auth Username (optional, Enter = same as extension)", "");
		}
		if (blf_exts.empty() && argc == 1) {
			std::string blf_line = prompt_line("BLF Extensions to monitor (comma-separated, Enter for none)", "");
			std::stringstream ss(blf_line);
			std::string item;
			while (std::getline(ss, item, ',')) {
				item = trim(item);
				if (!item.empty())
					blf_exts.push_back(item);
			}
		}
		if (server.empty() || user.empty()) {
			std::fprintf(stderr, "Error: SIP server and extension/username are required.\n");
			return 1;
		}
		server_with_port = server;
		if (server_with_port.find(':') == std::string::npos && port > 0) {
			server_with_port += ":" + std::to_string(port);
		}
		pass = read_password_masked();
	}

	TestState state;

	tsip_account_config_t acc{};
	if (smoke) {
		acc.server = "127.0.0.1:5060";
		acc.user = "1000";
		acc.password = "";
		acc.reg_expires = 0;
	} else {
		acc.server = server_with_port.c_str();
		acc.outbound_proxy = proxy.empty() ? nullptr : proxy.c_str();
		acc.user = user.c_str();
		acc.auth_user = auth_user.empty() ? nullptr : auth_user.c_str();
		acc.password = pass.c_str();
		acc.transport = transport;
		acc.reg_expires = 60;
	}

	std::vector<tsip_blf_config_t> blfs;
	blfs.reserve(blf_exts.size());
	for (const auto &ext : blf_exts) {
		tsip_blf_config_t b{};
		b.account_id = 0;
		b.extension = ext.c_str();
		b.expires = 60;
		blfs.push_back(b);
	}

	tsip_core_config_t cfg{};
	cfg.api_version = TSIP_CORE_API_VERSION;
	cfg.user_agent = "tSIP-Core-Test/0.1";
	cfg.bind_addr = smoke ? "127.0.0.1:0" : (bind_addr.empty() ? nullptr : bind_addr.c_str());
	cfg.audio_src_mod = smoke ? "nullaudio" : nullptr;
	cfg.audio_play_mod = smoke ? "nullaudio" : nullptr;
	cfg.log_sip = log_sip ? 1 : 0;
	cfg.accounts = &acc;
	cfg.account_count = 1;
	cfg.blf_contacts = blfs.empty() ? nullptr : blfs.data();
	cfg.blf_count = static_cast<uint32_t>(blfs.size());
	cfg.on_event = on_core_event;
	cfg.user_data = &state;

	tsip_core_t *core = tsip_core_create(&cfg);
	if (!core) {
		std::fprintf(stderr, "tsip_core_create failed\n");
		return 2;
	}

	if (tsip_core_start(core) != 0) {
		std::fprintf(stderr, "tsip_core_start failed\n");
		tsip_core_destroy(core);
		return 3;
	}

	{
		std::unique_lock<std::mutex> lock(state.mtx);
		state.cv.wait_for(lock, std::chrono::seconds(5), [&] {
			return state.started || state.init_failed;
		});
		if (!state.started) {
			std::fprintf(stderr, "SIP core failed to start\n");
			tsip_core_destroy(core);
			return 4;
		}
	}

	if (smoke) {
		std::printf("Smoke test: SIP core started cleanly without VCL; stopping...\n");
		tsip_core_stop(core);
		tsip_core_destroy(core);
		std::printf("Smoke test: clean shutdown complete.\n");
		return 0;
	}

	std::printf(
	    "\nInteractive commands:\n"
	    "  reg                       - re-register account\n"
	    "  unreg                     - unregister account\n"
	    "  reset-net                 - reset SIP transport & re-register\n"
	    "  dial <ext_or_sip_uri>     - place outbound call (nullaudio in M1)\n"
	    "  answer <uid>              - answer inbound call\n"
	    "  hangup <uid>              - hang up / reject call\n"
	    "  hold <uid> | unhold <uid> - hold or resume call\n"
	    "  transfer <uid> <target>   - blind transfer (SIP REFER)\n"
	    "  attended <uid1> <uid2>    - attended transfer (SIP REFER Replaces)\n"
	    "  quit                      - deregister and shut down\n\n");

	std::string line;
	while (std::getline(std::cin, line)) {
		std::istringstream iss(line);
		std::string cmd;
		iss >> cmd;
		if (cmd.empty())
			continue;
		if (cmd == "quit" || cmd == "exit") {
			break;
		} else if (cmd == "reg") {
			int err = tsip_core_register(core, 0);
			if (err) std::printf("reg failed: err=%d\n", err);
		} else if (cmd == "unreg") {
			int err = tsip_core_unregister(core, 0);
			if (err) std::printf("unreg failed: err=%d\n", err);
		} else if (cmd == "reset-net") {
			int err = tsip_core_reset_transport(core);
			if (err) std::printf("reset-net failed: err=%d\n", err);
		} else if (cmd == "dial") {
			std::string target;
			iss >> target;
			if (target.empty()) {
				std::printf("Usage: dial <ext_or_sip_uri>\n");
				continue;
			}
			uint32_t uid = 0;
			int err = tsip_core_dial(core, 0, target.c_str(), &uid);
			if (err)
				std::printf("dial failed: err=%d\n", err);
			else
				std::printf("dial queued: uid=%u\n", uid);
		} else if (cmd == "answer") {
			uint32_t uid = 0;
			if (!(iss >> uid) || uid == 0) {
				std::printf("Usage: answer <uid>\n");
				continue;
			}
			int err = tsip_core_answer(core, uid);
			if (err) std::printf("answer failed: err=%d\n", err);
		} else if (cmd == "hangup") {
			uint32_t uid = 0;
			if (!(iss >> uid) || uid == 0) {
				std::printf("Usage: hangup <uid>\n");
				continue;
			}
			int err = tsip_core_hangup(core, uid, 0, nullptr);
			if (err) std::printf("hangup failed: err=%d\n", err);
		} else if (cmd == "hold") {
			uint32_t uid = 0;
			if (!(iss >> uid) || uid == 0) {
				std::printf("Usage: hold <uid>\n");
				continue;
			}
			int err = tsip_core_hold(core, uid, 1);
			if (err) std::printf("hold failed: err=%d\n", err);
		} else if (cmd == "unhold") {
			uint32_t uid = 0;
			if (!(iss >> uid) || uid == 0) {
				std::printf("Usage: unhold <uid>\n");
				continue;
			}
			int err = tsip_core_hold(core, uid, 0);
			if (err) std::printf("unhold failed: err=%d\n", err);
		} else if (cmd == "transfer") {
			uint32_t uid = 0;
			std::string target;
			if (!(iss >> uid >> target) || uid == 0 || target.empty()) {
				std::printf("Usage: transfer <uid> <target>\n");
				continue;
			}
			int err = tsip_core_transfer_blind(core, uid, target.c_str());
			if (err) std::printf("transfer failed: err=%d\n", err);
		} else if (cmd == "attended") {
			uint32_t uid1 = 0, uid2 = 0;
			if (!(iss >> uid1 >> uid2) || uid1 == 0 || uid2 == 0 || uid1 == uid2) {
				std::printf("Usage: attended <uid1> <uid2>\n");
				continue;
			}
			int err = tsip_core_transfer_attended(core, uid1, uid2);
			if (err) std::printf("attended transfer failed: err=%d\n", err);
		} else {
			std::printf("Unknown command '%s'.\n", cmd.c_str());
		}
	}

	tsip_core_stop(core);
	tsip_core_destroy(core);
	return 0;
}
