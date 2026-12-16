#include "pch.h"
#include "App.xaml.h"
#include "MainWindow.xaml.h"

#include <cwchar>

using namespace winrt;
using namespace Microsoft::UI::Xaml;

namespace {

int parse_theme_override_from_cmdline() {
	const wchar_t *cmd = GetCommandLineW();
	if (!cmd)
		return -1;
	if (std::wcsstr(cmd, L"--theme light") || std::wcsstr(cmd, L"--theme=light"))
		return 1;
	if (std::wcsstr(cmd, L"--theme dark") || std::wcsstr(cmd, L"--theme=dark"))
		return 2;
	if (std::wcsstr(cmd, L"--theme auto") || std::wcsstr(cmd, L"--theme=auto"))
		return 0;
	return -1;
}

} // namespace

namespace winrt::tsip_winui::implementation {

App::App() {
	InitializeComponent();
}

void App::OnLaunched(LaunchActivatedEventArgs const &) {
	auto impl = winrt::make_self<MainWindow>();
	int themeOverride = parse_theme_override_from_cmdline();
	if (themeOverride >= 0) {
		impl->ApplyThemeOverride(themeOverride);
	}
	m_window = impl.as<Window>();
	const wchar_t *cmd = GetCommandLineW();
	const bool forceShow = (cmd && std::wcsstr(cmd, L"--show") != nullptr);
	const bool startMinArg = (cmd && std::wcsstr(cmd, L"--minimized") != nullptr);
	if (!forceShow && (startMinArg || impl->ShouldStartMinimizedToTray())) {
		impl->HideToTray();
	} else {
		m_window.Activate();
	}
}

} // namespace winrt::tsip_winui::implementation

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
	winrt::init_apartment(winrt::apartment_type::single_threaded);
	Application::Start([](auto &&) {
		winrt::make<winrt::tsip_winui::implementation::App>();
	});
	return 0;
}
