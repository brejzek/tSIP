#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <objbase.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <propsys.h>
#include <functiondiscoverykeys_devpkey.h>

#include "WindowsAudioManager.h"

#include <atomic>
#include <cstring>

namespace tsip_win32 {

namespace {

std::string wide_to_utf8(const wchar_t *ws) {
	if (!ws || !ws[0])
		return "";
	int len = WideCharToMultiByte(CP_UTF8, 0, ws, -1, nullptr, 0, nullptr, nullptr);
	if (len <= 1)
		return "";
	std::string out(static_cast<size_t>(len - 1), '\0');
	WideCharToMultiByte(CP_UTF8, 0, ws, -1, out.data(), len, nullptr, nullptr);
	return out;
}

std::string get_device_id(IMMDevice *dev) {
	if (!dev)
		return "";
	LPWSTR wid = nullptr;
	if (FAILED(dev->GetId(&wid)) || !wid)
		return "";
	std::string id = wide_to_utf8(wid);
	CoTaskMemFree(wid);
	return id;
}

std::string get_friendly_name(IMMDevice *dev) {
	if (!dev)
		return "";
	IPropertyStore *store = nullptr;
	std::string name;
	if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &store)) && store) {
		PROPVARIANT var;
		PropVariantInit(&var);
		if (SUCCEEDED(store->GetValue(PKEY_Device_FriendlyName, &var))) {
			if (var.vt == VT_LPWSTR && var.pwszVal) {
				name = wide_to_utf8(var.pwszVal);
			}
		}
		PropVariantClear(&var);
		store->Release();
	}
	if (name.empty())
		name = get_device_id(dev);
	return name;
}

std::string get_default_id(IMMDeviceEnumerator *enumerator, EDataFlow flow, ERole role) {
	if (!enumerator)
		return "";
	IMMDevice *dev = nullptr;
	if (FAILED(enumerator->GetDefaultAudioEndpoint(flow, role, &dev)) || !dev)
		return "";
	std::string id = get_device_id(dev);
	dev->Release();
	return id;
}

void enumerate_flow(IMMDeviceEnumerator *enumerator,
                    EDataFlow flow,
                    const std::string &def_comm_id,
                    const std::string &def_console_id,
                    std::vector<AudioEndpointInfo> &out_active,
                    uint32_t &out_disabled,
                    uint32_t &out_unplugged) {
	out_active.clear();
	out_disabled = 0;
	out_unplugged = 0;
	if (!enumerator)
		return;

	IMMDeviceCollection *coll = nullptr;
	const DWORD mask = DEVICE_STATE_ACTIVE | DEVICE_STATE_DISABLED | DEVICE_STATE_UNPLUGGED;
	if (FAILED(enumerator->EnumAudioEndpoints(flow, mask, &coll)) || !coll)
		return;

	UINT count = 0;
	if (SUCCEEDED(coll->GetCount(&count))) {
		for (UINT i = 0; i < count; ++i) {
			IMMDevice *dev = nullptr;
			if (FAILED(coll->Item(i, &dev)) || !dev)
				continue;

			DWORD state = 0;
			if (SUCCEEDED(dev->GetState(&state))) {
				if (state == DEVICE_STATE_ACTIVE) {
					AudioEndpointInfo info{};
					info.id = get_device_id(dev);
					info.core_spec = WindowsAudioManager::MakeCoreDeviceSpec(info.id);
					info.name = get_friendly_name(dev);
					info.is_default_comm = (!def_comm_id.empty() && info.id == def_comm_id);
					info.is_default_console = (!def_console_id.empty() && info.id == def_console_id);
					if (!info.id.empty()) {
						out_active.push_back(std::move(info));
					}
				} else if (state == DEVICE_STATE_DISABLED) {
					++out_disabled;
				} else if (state == DEVICE_STATE_UNPLUGGED) {
					++out_unplugged;
				}
			}
			dev->Release();
		}
	}
	coll->Release();
}

class EndpointNotificationClient final : public IMMNotificationClient {
public:
	explicit EndpointNotificationClient(std::function<void(const AudioDeviceChange &)> cb)
	    : m_cb(std::move(cb)) {}

	void ClearCallback() {
		std::lock_guard<std::mutex> lock(m_cb_mutex);
		m_cb = nullptr;
	}

	ULONG STDMETHODCALLTYPE AddRef() override {
		return static_cast<ULONG>(InterlockedIncrement(&m_ref));
	}

	ULONG STDMETHODCALLTYPE Release() override {
		LONG r = InterlockedDecrement(&m_ref);
		if (r == 0) {
			delete this;
		}
		return static_cast<ULONG>(r);
	}

	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override {
		if (!ppv)
			return E_POINTER;
		if (riid == __uuidof(IUnknown) || riid == __uuidof(IMMNotificationClient)) {
			*ppv = static_cast<IMMNotificationClient *>(this);
			AddRef();
			return S_OK;
		}
		*ppv = nullptr;
		return E_NOINTERFACE;
	}

	HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR pwstrDeviceId, DWORD) override {
		Emit(AudioDeviceChange::StateChanged, false, wide_to_utf8(pwstrDeviceId));
		return S_OK;
	}

	HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR pwstrDeviceId) override {
		Emit(AudioDeviceChange::DeviceAdded, false, wide_to_utf8(pwstrDeviceId));
		return S_OK;
	}

	HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR pwstrDeviceId) override {
		Emit(AudioDeviceChange::DeviceRemoved, false, wide_to_utf8(pwstrDeviceId));
		return S_OK;
	}

	HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR pwstrDefaultDeviceId) override {
		if (role == eCommunications || role == eConsole) {
			Emit(AudioDeviceChange::DefaultChanged, (flow == eCapture), wide_to_utf8(pwstrDefaultDeviceId));
		}
		return S_OK;
	}

	HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override {
		return S_OK;
	}

private:
	void Emit(AudioDeviceChange::Kind kind, bool is_capture, const std::string &id) {
		std::function<void(const AudioDeviceChange &)> cb;
		{
			std::lock_guard<std::mutex> lock(m_cb_mutex);
			cb = m_cb;
		}
		if (cb) {
			AudioDeviceChange chg{};
			chg.kind = kind;
			chg.is_capture = is_capture;
			chg.device_id = id;
			cb(chg);
		}
	}

	LONG m_ref{1};
	std::mutex m_cb_mutex;
	std::function<void(const AudioDeviceChange &)> m_cb;
};

} // namespace

struct WindowsAudioManager::Impl {
	IMMDeviceEnumerator *enumerator{nullptr};
	EndpointNotificationClient *client{nullptr};
	bool com_inited{false};
};

WindowsAudioManager::~WindowsAudioManager() {
	StopMonitoring();
}

std::string WindowsAudioManager::MakeCoreDeviceSpec(const std::string &endpoint_id) {
	if (endpoint_id.empty())
		return "default";
	return "id:" + endpoint_id;
}

AudioInventory WindowsAudioManager::Enumerate() {
	AudioInventory inv{};
	HRESULT com_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	if (FAILED(com_hr) && com_hr != RPC_E_CHANGED_MODE) {
		return inv;
	}

	IMMDeviceEnumerator *enumerator = nullptr;
	HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
	                              __uuidof(IMMDeviceEnumerator), reinterpret_cast<void **>(&enumerator));
	if (SUCCEEDED(hr) && enumerator) {
		inv.com_available = true;
		const std::string cap_comm = get_default_id(enumerator, eCapture, eCommunications);
		const std::string cap_console = get_default_id(enumerator, eCapture, eConsole);
		const std::string ren_comm = get_default_id(enumerator, eRender, eCommunications);
		const std::string ren_console = get_default_id(enumerator, eRender, eConsole);

		inv.default_capture_id = !cap_comm.empty() ? cap_comm : cap_console;
		inv.default_render_id = !ren_comm.empty() ? ren_comm : ren_console;

		enumerate_flow(enumerator, eCapture, cap_comm, cap_console,
		               inv.capture_active, inv.capture_disabled, inv.capture_unplugged);
		enumerate_flow(enumerator, eRender, ren_comm, ren_console,
		               inv.render_active, inv.render_disabled, inv.render_unplugged);

		enumerator->Release();
	}

	if (SUCCEEDED(com_hr)) {
		CoUninitialize();
	}
	return inv;
}

bool WindowsAudioManager::StartMonitoring(std::function<void(const AudioDeviceChange &)> callback) {
	StopMonitoring();
	std::lock_guard<std::mutex> lock(m_mutex);

	auto *impl = new Impl();
	HRESULT com_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	if (SUCCEEDED(com_hr)) {
		impl->com_inited = true;
	} else if (com_hr != RPC_E_CHANGED_MODE) {
		delete impl;
		return false;
	}

	HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
	                              __uuidof(IMMDeviceEnumerator),
	                              reinterpret_cast<void **>(&impl->enumerator));
	if (FAILED(hr) || !impl->enumerator) {
		if (impl->com_inited)
			CoUninitialize();
		delete impl;
		return false;
	}

	impl->client = new EndpointNotificationClient(std::move(callback));
	hr = impl->enumerator->RegisterEndpointNotificationCallback(impl->client);
	if (FAILED(hr)) {
		impl->client->Release();
		impl->enumerator->Release();
		if (impl->com_inited)
			CoUninitialize();
		delete impl;
		return false;
	}

	m_impl = impl;
	return true;
}

void WindowsAudioManager::StopMonitoring() {
	std::lock_guard<std::mutex> lock(m_mutex);
	Impl *impl = m_impl;
	m_impl = nullptr;
	if (!impl)
		return;

	if (impl->client) {
		impl->client->ClearCallback();
	}
	if (impl->enumerator && impl->client) {
		impl->enumerator->UnregisterEndpointNotificationCallback(impl->client);
	}
	if (impl->client) {
		impl->client->Release();
	}
	if (impl->enumerator) {
		impl->enumerator->Release();
	}
	if (impl->com_inited) {
		CoUninitialize();
	}
	delete impl;
}

} // namespace tsip_win32
