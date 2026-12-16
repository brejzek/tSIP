#include "pch.h"
#include "SipCoreController.h"
#include "LogRedactor.h"

#include <cerrno>
#include <filesystem>
#include <fstream>

namespace {

std::filesystem::path resolve_controller_log_path() {
	DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", nullptr, 0);
	if (len > 0) {
		std::wstring buf(len, L'\0');
		DWORD written = GetEnvironmentVariableW(L"LOCALAPPDATA", buf.data(), len);
		if (written > 0) {
			buf.resize(written);
			return std::filesystem::path(buf) / L"tSIP" / L"tsip_winui.log";
		}
	}
	return std::filesystem::current_path() / L"tsip_winui.log";
}

} // namespace

namespace winrt::tsip_winui::implementation {

struct SipCoreController::EventSink {
	winrt::Microsoft::UI::Dispatching::DispatcherQueue dispatcher{nullptr};
	std::shared_ptr<std::atomic<bool>> alive;
	uint64_t generation{0};
	std::atomic<uint64_t> *current_gen{nullptr};
	EventHandler handler;
};

struct SipCoreController::CallbackContext {
	std::weak_ptr<EventSink> sink;
};

SipCoreController::SipCoreController() = default;

SipCoreController::~SipCoreController() {
	Shutdown();
}

void SipCoreController::Initialize(winrt::Microsoft::UI::Dispatching::DispatcherQueue const &dispatcher,
                                   EventHandler handler) {
	m_dispatcher = dispatcher;
	m_handler = std::move(handler);
	m_alive = std::make_shared<std::atomic<bool>>(true);

	std::lock_guard<std::mutex> lock(m_log_mutex);
	if (!m_log_thread.joinable()) {
		m_stop_log = false;
		m_log_thread = std::thread(&SipCoreController::LogLoop, this);
	}
}

void SipCoreController::Shutdown() {
	if (m_alive) {
		m_alive->store(false, std::memory_order_release);
	}
	m_generation.fetch_add(1, std::memory_order_acq_rel);
	m_active_or_starting.store(false, std::memory_order_release);

	{
		std::lock_guard<std::mutex> lock(m_task_mutex);
		m_stop_lifecycle = true;
		m_tasks.clear();
	}
	m_task_cv.notify_all();

	if (m_lifecycle_thread.joinable()) {
		m_lifecycle_thread.join();
	}

	StopAndDestroyCurrentCore();

	{
		std::lock_guard<std::mutex> lock(m_log_mutex);
		m_stop_log = true;
	}
	m_log_cv.notify_all();
	if (m_log_thread.joinable()) {
		m_log_thread.join();
	}
}

void SipCoreController::LogLoop() {
	static constexpr std::uintmax_t kMaxLogBytes = 2u * 1024u * 1024u;
	std::filesystem::path logPath = resolve_controller_log_path();
	std::error_code ec;
	std::filesystem::create_directories(logPath.parent_path(), ec);
	std::ofstream ofs(logPath, std::ios::binary | std::ios::app);
	std::uintmax_t currentSize = std::filesystem::exists(logPath, ec) ? std::filesystem::file_size(logPath, ec) : 0;

	for (;;) {
		std::deque<std::string> batch;
		{
			std::unique_lock<std::mutex> lock(m_log_mutex);
			m_log_cv.wait(lock, [&] {
				return m_stop_log || !m_log_queue.empty();
			});
			if (m_stop_log && m_log_queue.empty())
				break;
			batch.swap(m_log_queue);
		}
		if (ofs) {
			for (const auto &line : batch) {
				ofs.write(line.data(), static_cast<std::streamsize>(line.size()));
				currentSize += line.size();
				if (line.empty() || line.back() != '\n') {
					ofs.put('\n');
					++currentSize;
				}
			}
			ofs.flush();
			if (currentSize >= kMaxLogBytes) {
				ofs.close();
				std::filesystem::path rot2 = logPath;
				rot2 += L".2";
				std::filesystem::path rot1 = logPath;
				rot1 += L".1";
				std::filesystem::remove(rot2, ec);
				if (std::filesystem::exists(rot1, ec)) {
					std::filesystem::rename(rot1, rot2, ec);
				}
				std::filesystem::rename(logPath, rot1, ec);
				ofs.open(logPath, std::ios::binary | std::ios::trunc);
				currentSize = 0;
			}
		}
	}
}

void SipCoreController::LogFileAsync(const std::string &line) {
	if (line.empty())
		return;
	std::string redacted = tsip_winui_sec::RedactSensitiveLogText(line);
	{
		std::lock_guard<std::mutex> lock(m_log_mutex);
		if (m_stop_log)
			return;
		if (m_log_queue.size() < 4096) {
			m_log_queue.push_back(std::move(redacted));
		}
	}
	m_log_cv.notify_one();
}

void SipCoreController::EnsureLifecycleThread() {
	if (!m_lifecycle_thread.joinable()) {
		m_stop_lifecycle = false;
		m_lifecycle_thread = std::thread(&SipCoreController::LifecycleLoop, this);
	}
}

void SipCoreController::LifecycleLoop() {
	for (;;) {
		std::function<void()> task;
		{
			std::unique_lock<std::mutex> lock(m_task_mutex);
			m_task_cv.wait(lock, [&] {
				return m_stop_lifecycle || !m_tasks.empty();
			});
			if (m_stop_lifecycle && m_tasks.empty())
				break;
			task = std::move(m_tasks.front());
			m_tasks.pop_front();
		}
		if (task) {
			task();
		}
	}
}

void SipCoreController::StopAndDestroyCurrentCore() {
	tsip_core_t *old_core = nullptr;
	std::shared_ptr<EventSink> old_sink;
	std::unique_ptr<CallbackContext> old_ctx;
	{
		std::lock_guard<std::mutex> lock(m_core_mutex);
		old_core = m_core;
		m_core = nullptr;
		old_sink = std::move(m_active_sink);
		old_ctx = std::move(m_active_ctx);
	}
	if (old_core) {
		tsip_core_stop(old_core);
		tsip_core_destroy(old_core);
	}
	old_sink.reset();
	old_ctx.reset();
}

void SipCoreController::ConnectAsync(const SipAccountConfig &acc,
                                     const std::vector<BlfTargetConfig> &blfs,
                                     const std::string &password) {
	if (!m_alive)
		return;

	const uint64_t gen = m_generation.fetch_add(1, std::memory_order_acq_rel) + 1;
	const bool has_valid_account = !acc.server.empty() && !acc.user.empty();
	m_active_or_starting.store(has_valid_account, std::memory_order_release);
	LogFileAsync("[CTRL] ConnectAsync gen=" + std::to_string(gen) +
	             " server=" + acc.server +
	             " user=" + acc.user +
	             " blfs=" + std::to_string(blfs.size()));

	auto sink = std::make_shared<EventSink>();
	sink->dispatcher = m_dispatcher;
	sink->alive = m_alive;
	sink->generation = gen;
	sink->current_gen = &m_generation;
	sink->handler = m_handler;

	{
		std::lock_guard<std::mutex> lock(m_task_mutex);
		EnsureLifecycleThread();
		m_tasks.push_back([this, gen, acc, blfs, pwd = password, sink]() mutable {
			auto clearPwd = [&pwd]() {
				if (!pwd.empty()) {
					SecureZeroMemory(&pwd[0], pwd.size());
					pwd.clear();
				}
			};
			StopAndDestroyCurrentCore();

			if (!m_alive->load(std::memory_order_acquire) ||
			    gen != m_generation.load(std::memory_order_acquire) ||
			    acc.server.empty() || acc.user.empty()) {
				clearPwd();
				return;
			}

			std::string server_port = acc.server;
			if (server_port.find(':') == std::string::npos) {
				const int defPort = (acc.transport == TSIP_TRANSPORT_TLS) ? 5061 : 5060;
				server_port += ":" + std::to_string(acc.port > 0 ? acc.port : defPort);
			}

			tsip_account_config_t c_acc{};
			c_acc.server = server_port.c_str();
			c_acc.outbound_proxy = acc.proxy.empty() ? nullptr : acc.proxy.c_str();
			c_acc.user = acc.user.c_str();
			c_acc.auth_user = acc.auth_user.empty() ? nullptr : acc.auth_user.c_str();
			c_acc.password = pwd.c_str();
			c_acc.display_name = acc.display_name.empty() ? nullptr : acc.display_name.c_str();
			c_acc.transport = acc.transport;
			c_acc.reg_expires = acc.reg_expires;
			c_acc.media_enc = acc.media_enc;
			c_acc.tls_ca_file = acc.tls_ca_file.empty() ? nullptr : acc.tls_ca_file.c_str();

			std::vector<tsip_blf_config_t> blf_cfgs;
			blf_cfgs.reserve(blfs.size());
			for (const auto &b : blfs) {
				tsip_blf_config_t bc{};
				bc.account_id = 0;
				bc.extension = b.extension.c_str();
				bc.expires = b.expires;
				blf_cfgs.push_back(bc);
			}

			auto ctx = std::make_unique<CallbackContext>();
			ctx->sink = sink;

			tsip_core_config_t cfg{};
			cfg.api_version = TSIP_CORE_API_VERSION;
			cfg.user_agent = "CWS-Softphone/0.5.1";
			cfg.audio_src_mod = acc.audio_src_mod.empty() ? "wasapi" : acc.audio_src_mod.c_str();
			cfg.audio_play_mod = acc.audio_play_mod.empty() ? "wasapi" : acc.audio_play_mod.c_str();
			cfg.audio_src_dev = acc.audio_src_dev.empty() ? nullptr : acc.audio_src_dev.c_str();
			cfg.audio_play_dev = acc.audio_play_dev.empty() ? nullptr : acc.audio_play_dev.c_str();
			cfg.log_sip = acc.log_sip ? 1 : 0;
			cfg.accounts = &c_acc;
			cfg.account_count = 1;
			cfg.blf_contacts = blf_cfgs.empty() ? nullptr : blf_cfgs.data();
			cfg.blf_count = static_cast<uint32_t>(blf_cfgs.size());
			cfg.on_event = &SipCoreController::OnCoreEventStatic;
			cfg.user_data = ctx.get();

			tsip_core_t *new_core = tsip_core_create(&cfg);
			clearPwd();
			if (!new_core) {
				m_active_or_starting.store(false, std::memory_order_release);
				if (sink->dispatcher && sink->alive->load(std::memory_order_acquire)) {
					tsip_event_t ev{};
					ev.type = TSIP_EVENT_APP_STATE;
					ev.data.app.state = TSIP_APP_START_FAILED;
					ev.data.app.err_code = EINVAL;
					sink->dispatcher.TryEnqueue([sink, ev]() {
						if (sink->alive->load(std::memory_order_acquire) &&
						    sink->generation == sink->current_gen->load(std::memory_order_acquire) &&
						    sink->handler) {
							sink->handler(ev);
						}
					});
				}
				return;
			}

			{
				std::lock_guard<std::mutex> core_lock(m_core_mutex);
				m_active_sink = sink;
				m_active_ctx = std::move(ctx);
				m_core = new_core;
			}

			tsip_core_set_speaker_volume(new_core, acc.speaker_volume);
			int err = tsip_core_start(new_core);
			if (err == 0) {
				tsip_core_set_mwi_config(new_core, 0, acc.mwi_enabled ? 1 : 0,
				                         acc.mwi_mailbox.empty() ? nullptr : acc.mwi_mailbox.c_str());
			}
			if (err != 0) {
				m_active_or_starting.store(false, std::memory_order_release);
				StopAndDestroyCurrentCore();
				if (sink->dispatcher && sink->alive->load(std::memory_order_acquire)) {
					tsip_event_t ev{};
					ev.type = TSIP_EVENT_APP_STATE;
					ev.data.app.state = TSIP_APP_START_FAILED;
					ev.data.app.err_code = err;
					sink->dispatcher.TryEnqueue([sink, ev]() {
						if (sink->alive->load(std::memory_order_acquire) &&
						    sink->generation == sink->current_gen->load(std::memory_order_acquire) &&
						    sink->handler) {
							sink->handler(ev);
						}
					});
				}
			}
		});
	}
	m_task_cv.notify_one();
}

void SipCoreController::DisconnectAsync() {
	if (!m_alive)
		return;
	const uint64_t gen = m_generation.fetch_add(1, std::memory_order_acq_rel) + 1;
	m_active_or_starting.store(false, std::memory_order_release);
	LogFileAsync("[CTRL] DisconnectAsync gen=" + std::to_string(gen));

	{
		std::lock_guard<std::mutex> lock(m_task_mutex);
		EnsureLifecycleThread();
		m_tasks.push_back([this]() {
			StopAndDestroyCurrentCore();
		});
	}
	m_task_cv.notify_one();
}

bool SipCoreController::IsConnectedOrStarting() const {
	return m_active_or_starting.load(std::memory_order_acquire);
}

int SipCoreController::Register(int account_id) {
	std::lock_guard<std::mutex> lock(m_core_mutex);
	return m_core ? tsip_core_register(m_core, account_id) : ENOTCONN;
}

int SipCoreController::Unregister(int account_id) {
	std::lock_guard<std::mutex> lock(m_core_mutex);
	return m_core ? tsip_core_unregister(m_core, account_id) : ENOTCONN;
}

int SipCoreController::ResetTransport() {
	std::lock_guard<std::mutex> lock(m_core_mutex);
	return m_core ? tsip_core_reset_transport(m_core) : ENOTCONN;
}

int SipCoreController::Dial(int account_id, const std::string &target, uint32_t &outUid) {
	std::lock_guard<std::mutex> lock(m_core_mutex);
	if (!m_core)
		return ENOTCONN;
	return tsip_core_dial(m_core, account_id, target.c_str(), &outUid);
}

int SipCoreController::Answer(uint32_t call_uid) {
	std::lock_guard<std::mutex> lock(m_core_mutex);
	return m_core ? tsip_core_answer(m_core, call_uid) : ENOTCONN;
}

int SipCoreController::Hangup(uint32_t call_uid, int sip_code, const char *reason) {
	int rc = ENOTCONN;
	{
		std::lock_guard<std::mutex> lock(m_core_mutex);
		rc = m_core ? tsip_core_hangup(m_core, call_uid, sip_code, reason) : ENOTCONN;
	}
	LogFileAsync("[CTRL] Hangup uid=" + std::to_string(call_uid) +
	             " code=" + std::to_string(sip_code) +
	             " rc=" + std::to_string(rc));
	return rc;
}

int SipCoreController::SetHold(uint32_t call_uid, bool hold) {
	std::lock_guard<std::mutex> lock(m_core_mutex);
	return m_core ? tsip_core_hold(m_core, call_uid, hold ? 1 : 0) : ENOTCONN;
}

int SipCoreController::SetMute(uint32_t call_uid, bool muted) {
	std::lock_guard<std::mutex> lock(m_core_mutex);
	return m_core ? tsip_core_mute(m_core, call_uid, muted ? 1 : 0) : ENOTCONN;
}

int SipCoreController::TransferBlind(uint32_t call_uid, const std::string &target) {
	std::lock_guard<std::mutex> lock(m_core_mutex);
	return m_core ? tsip_core_transfer_blind(m_core, call_uid, target.c_str()) : ENOTCONN;
}

int SipCoreController::TransferAttended(uint32_t call_uid, uint32_t replace_call_uid) {
	std::lock_guard<std::mutex> lock(m_core_mutex);
	return m_core ? tsip_core_transfer_attended(m_core, call_uid, replace_call_uid) : ENOTCONN;
}

int SipCoreController::SendDtmf(uint32_t call_uid, char digit) {
	std::lock_guard<std::mutex> lock(m_core_mutex);
	return m_core ? tsip_core_send_dtmf(m_core, call_uid, digit) : ENOTCONN;
}

int SipCoreController::SetAudioDevices(const std::string &src_mod, const std::string &src_dev,
                                       const std::string &play_mod, const std::string &play_dev) {
	std::lock_guard<std::mutex> lock(m_core_mutex);
	return m_core ? tsip_core_set_audio_devices(m_core, src_mod.c_str(), src_dev.c_str(),
	                                            play_mod.c_str(), play_dev.c_str())
	              : ENOTCONN;
}

int SipCoreController::SetSipTrace(bool enabled) {
	std::lock_guard<std::mutex> lock(m_core_mutex);
	return m_core ? tsip_core_set_sip_trace(m_core, enabled ? 1 : 0) : ENOTCONN;
}

int SipCoreController::SetMwiConfig(int account_id, bool enabled, const std::string &mailbox_uri) {
	std::lock_guard<std::mutex> lock(m_core_mutex);
	return m_core ? tsip_core_set_mwi_config(m_core, account_id, enabled ? 1 : 0,
	                                         mailbox_uri.empty() ? nullptr : mailbox_uri.c_str())
	              : ENOTCONN;
}

int SipCoreController::SetSpeakerVolume(int percent) {
	std::lock_guard<std::mutex> lock(m_core_mutex);
	return tsip_core_set_speaker_volume(m_core, percent);
}

int SipCoreController::RequestCallDiagnostics(uint32_t call_uid) {
	std::lock_guard<std::mutex> lock(m_core_mutex);
	return m_core ? tsip_core_request_call_diagnostics(m_core, call_uid) : ENOTCONN;
}

void SipCoreController::OnCoreEventStatic(const tsip_event_t *ev, void *user_data) {
	auto *ctx = static_cast<CallbackContext *>(user_data);
	if (!ctx || !ev)
		return;

	auto sink = ctx->sink.lock();
	if (!sink || !sink->alive || !sink->alive->load(std::memory_order_acquire))
		return;
	if (!sink->current_gen || sink->generation != sink->current_gen->load(std::memory_order_acquire))
		return;
	if (!sink->dispatcher)
		return;

	tsip_event_t copy = *ev;
	const bool enqueued = sink->dispatcher.TryEnqueue([sink, copy]() {
		if (!sink->alive->load(std::memory_order_acquire))
			return;
		if (sink->generation != sink->current_gen->load(std::memory_order_acquire))
			return;
		if (sink->handler) {
			sink->handler(copy);
		}
	});
	if (!enqueued && copy.type == TSIP_EVENT_CALL_STATE && copy.data.call.state == TSIP_CALL_CLOSED) {
		OutputDebugStringA("tSIP: TryEnqueue failed delivering TSIP_CALL_CLOSED\n");
	}
}

} // namespace winrt::tsip_winui::implementation
