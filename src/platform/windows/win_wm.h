#pragma once

#include "platform/interfaces.h"
#include <windows.h>

namespace pc::win_os {

std::string wideToUtf8(const std::wstring& ws);
std::wstring utf8ToWide(const std::string& s);
std::string toLower(std::string s);

class WinWindowManager final : public IWindowManager {
public:
    WinWindowManager() = default;

    std::string backendName() const override { return "win32"; }
    std::vector<WindowInfo> listWindows() override;
    std::optional<WindowInfo> activeWindow() override;
    std::optional<WindowInfo> findWindow(const std::string& match) override;
    ActionResult focusWindow(const std::string& match) override;
    ActionResult closeWindow(const std::string& match) override;
    ActionResult moveResizeWindow(const std::string& match,
                                  std::optional<int> x, std::optional<int> y,
                                  std::optional<int> w, std::optional<int> h) override;
    ActionResult setWindowState(const std::string& match, const std::string& state) override;
    ActionResult launchApp(const std::string& command) override;
    std::vector<MonitorInfo> monitors() override;
    std::optional<MonitorInfo> primaryMonitor() override;

    HWND resolveHwnd(const std::string& match);
};

} // namespace pc::win_os
