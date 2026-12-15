#pragma once

#include <functional>
#include <mutex>

namespace tsip_win32 {

class NetworkMonitor {
public:
	NetworkMonitor() = default;
	~NetworkMonitor();

	NetworkMonitor(const NetworkMonitor &) = delete;
	NetworkMonitor &operator=(const NetworkMonitor &) = delete;

	bool Start(std::function<void()> on_network_change);
	void Stop();

	struct Impl;

private:
	Impl *m_impl{nullptr};
	std::mutex m_mutex;
};

} // namespace tsip_win32
