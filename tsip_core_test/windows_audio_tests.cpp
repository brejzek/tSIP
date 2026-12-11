#include "WindowsAudioManager.h"

#include <cstdio>
#include <string>

#define CHECK(cond) \
	do { \
		if (!(cond)) { \
			std::fprintf(stderr, "FAIL: %s (%s:%d)\n", #cond, __FILE__, __LINE__); \
			return 1; \
		} \
	} while (0)

int main() {
	std::printf("Running WindowsAudioManager tests...\n");

	CHECK(tsip_win32::WindowsAudioManager::MakeCoreDeviceSpec("") == "default");
	CHECK(tsip_win32::WindowsAudioManager::MakeCoreDeviceSpec("{0.0.1.00000000}.{abc}") ==
	      "id:{0.0.1.00000000}.{abc}");

	tsip_win32::AudioInventory inv = tsip_win32::WindowsAudioManager::Enumerate();
	CHECK(inv.com_available);

	std::printf("  capture_active=%zu disabled=%u unplugged=%u default=%s\n",
	            inv.capture_active.size(), inv.capture_disabled, inv.capture_unplugged,
	            inv.default_capture_id.empty() ? "(none)" : inv.default_capture_id.c_str());
	std::printf("  render_active=%zu disabled=%u unplugged=%u default=%s\n",
	            inv.render_active.size(), inv.render_disabled, inv.render_unplugged,
	            inv.default_render_id.empty() ? "(none)" : inv.default_render_id.c_str());

	for (const auto &ep : inv.capture_active) {
		CHECK(!ep.id.empty());
		CHECK(!ep.name.empty());
		CHECK(ep.core_spec == ("id:" + ep.id));
		std::printf("  [MIC] %s -> %s%s\n", ep.name.c_str(), ep.core_spec.c_str(),
		            ep.is_default_comm ? " [Default]" : "");
	}
	for (const auto &ep : inv.render_active) {
		CHECK(!ep.id.empty());
		CHECK(!ep.name.empty());
		CHECK(ep.core_spec == ("id:" + ep.id));
		std::printf("  [SPK] %s -> %s%s\n", ep.name.c_str(), ep.core_spec.c_str(),
		            ep.is_default_comm ? " [Default]" : "");
	}

	tsip_win32::WindowsAudioManager mgr;
	for (int i = 0; i < 5; ++i) {
		CHECK(mgr.StartMonitoring([](const tsip_win32::AudioDeviceChange &) {}));
		mgr.StopMonitoring();
	}

	std::printf("ALL WINDOWS AUDIO TESTS PASSED\n");
	return 0;
}
