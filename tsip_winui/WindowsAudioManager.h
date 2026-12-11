#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace tsip_win32 {

struct AudioEndpointInfo {
	std::string id;
	std::string core_spec; // "id:<endpoint-id>"
	std::string name;
	bool is_default_comm{false};
	bool is_default_console{false};
};

struct AudioInventory {
	std::vector<AudioEndpointInfo> capture_active;
	std::vector<AudioEndpointInfo> render_active;
	uint32_t capture_disabled{0};
	uint32_t capture_unplugged{0};
	uint32_t render_disabled{0};
	uint32_t render_unplugged{0};
	std::string default_capture_id;
	std::string default_render_id;
	bool com_available{false};
};

struct AudioDeviceChange {
	enum Kind {
		DeviceAdded = 0,
		DeviceRemoved = 1,
		StateChanged = 2,
		DefaultChanged = 3
	};
	Kind kind{StateChanged};
	bool is_capture{false};
	std::string device_id;
};

class WindowsAudioManager {
public:
	WindowsAudioManager() = default;
	~WindowsAudioManager();

	WindowsAudioManager(const WindowsAudioManager &) = delete;
	WindowsAudioManager &operator=(const WindowsAudioManager &) = delete;

	static AudioInventory Enumerate();
	static std::string MakeCoreDeviceSpec(const std::string &endpoint_id);

	bool StartMonitoring(std::function<void(const AudioDeviceChange &)> callback);
	void StopMonitoring();

private:
	struct Impl;
	Impl *m_impl{nullptr};
	std::mutex m_mutex;
};

} // namespace tsip_win32
