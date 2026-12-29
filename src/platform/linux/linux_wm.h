#pragma once

#include "platform/interfaces.h"
#include <functional>

namespace pc::linux_os {

// Callback to fetch pure-AT-SPI windows (for GNOME-Wayland hybrid mode)
using AtspiWindowProvider = std::function<std::vector<WindowInfo>()>;
using AtspiFocusFn        = std::function<ActionResult(const WindowInfo&)>;

class LinuxWindowManager final : public IWindowManager {
public:
    LinuxWindowManager();

    void setAtspiHooks(AtspiWindowProvider list_fn, AtspiFocusFn focus_fn);

    std::string backendName() const override;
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

private:
    enum class Mode { Hypr, Sway, X11, HybridAtspi };
    Mode mode_ = Mode::HybridAtspi;
    AtspiWindowProvider atspi_list_;
    AtspiFocusFn atspi_focus_;

    std::vector<WindowInfo> listHypr();
    std::vector<WindowInfo> listSway();
    std::vector<WindowInfo> listX11();
    std::vector<MonitorInfo> monitorsHypr();
    std::vector<MonitorInfo> monitorsSway();
    std::vector<MonitorInfo> monitorsGnomeDbus();
    std::vector<MonitorInfo> monitorsX11();
};

} // namespace pc::linux_os
