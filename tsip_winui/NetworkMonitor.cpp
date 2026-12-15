#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>

#include "NetworkMonitor.h"

#include <atomic>

namespace tsip_win32 {

struct NetworkMonitor::Impl {
	HANDLE handle{nullptr};
	std::function<void()> callback;
	std::atomic<bool> active{false};
};

static VOID NETIOAPI_API_ OnIpInterfaceChanged(PVOID CallerContext,
                                              PMIB_IPINTERFACE_ROW Row,
                                              MIB_NOTIFICATION_TYPE NotificationType) {
	(void)Row;
	(void)NotificationType;
	auto *impl = static_cast<NetworkMonitor::Impl *>(CallerContext);
	if (impl && impl->active.load(std::memory_order_acquire) && impl->callback) {
		impl->callback();
	}
}

NetworkMonitor::~NetworkMonitor() {
	Stop();
}

bool NetworkMonitor::Start(std::function<void()> on_network_change) {
	Stop();
	std::lock_guard<std::mutex> lock(m_mutex);
	auto *impl = new Impl();
	impl->callback = std::move(on_network_change);
	impl->active.store(true, std::memory_order_release);

	DWORD err = NotifyIpInterfaceChange(AF_UNSPEC,
	                                    OnIpInterfaceChanged,
	                                    impl,
	                                    FALSE,
	                                    &impl->handle);
	if (err != NO_ERROR) {
		impl->active.store(false, std::memory_order_release);
		delete impl;
		return false;
	}
	m_impl = impl;
	return true;
}

void NetworkMonitor::Stop() {
	Impl *old = nullptr;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		old = m_impl;
		m_impl = nullptr;
	}
	if (old) {
		old->active.store(false, std::memory_order_release);
		if (old->handle) {
			CancelMibChangeNotify2(old->handle);
			old->handle = nullptr;
		}
		delete old;
	}
}

} // namespace tsip_win32
