#include "platform/interfaces.h"
#include "platform/linux/atspi_tree.h"
#include "platform/linux/linux_input.h"
#include "platform/linux/linux_screen.h"
#include "platform/linux/linux_wm.h"

namespace pc {

PlatformBundle createPlatform() {
    PlatformBundle b;
    auto wm     = std::make_unique<linux_os::LinuxWindowManager>();
    auto a11y   = std::make_unique<linux_os::LinuxAtspiTree>(wm.get());
    auto screen = std::make_unique<linux_os::LinuxScreenCapture>();
    auto input  = std::make_unique<linux_os::LinuxInputDriver>(wm.get());

    // Wire AT-SPI window listing & focus hooks into LinuxWindowManager for GNOME Wayland hybrid mode
    linux_os::LinuxAtspiTree* a11y_raw = a11y.get();
    wm->setAtspiHooks(
        [a11y_raw]() { return a11y_raw->listAtspiWindows(); },
        [a11y_raw](const WindowInfo& w) { return a11y_raw->focusAtspiWindow(w); }
    );

    b.wm     = std::move(wm);
    b.a11y   = std::move(a11y);
    b.screen = std::move(screen);
    b.input  = std::move(input);
    return b;
}

} // namespace pc
