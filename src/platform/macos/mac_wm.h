#pragma once

#include "platform/interfaces.h"
#include <ApplicationServices/ApplicationServices.h>

namespace pc::mac_os {

std::string cfStrToStd(CFStringRef s);
std::string toLower(std::string s);
std::string shellQuote(const std::string& raw);
std::optional<std::string> runCapture(const std::string& cmd);
bool runWithStdin(const std::string& cmd, const std::string& data);

class MacWindowManager final : public IWindowManager {
public:
    MacWindowManager() = default;

    std::string backendName() const override { return "macos-cg+ax"; }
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
};

} // namespace pc::mac_os
