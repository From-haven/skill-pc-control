#include "platform/interfaces.h"
#include "platform/macos/mac_ax.h"
#include "platform/macos/mac_input.h"
#include "platform/macos/mac_screen.h"
#include "platform/macos/mac_wm.h"

namespace pc {

PlatformBundle createPlatform() {
    PlatformBundle b;
    auto wm     = std::make_unique<mac_os::MacWindowManager>();
    auto a11y   = std::make_unique<mac_os::MacAxTree>(wm.get());
    auto screen = std::make_unique<mac_os::MacScreenCapture>();
    auto input  = std::make_unique<mac_os::MacInputDriver>();

    b.wm     = std::move(wm);
    b.a11y   = std::move(a11y);
    b.screen = std::move(screen);
    b.input  = std::move(input);
    return b;
}

} // namespace pc
