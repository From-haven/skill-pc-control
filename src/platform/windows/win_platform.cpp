#include "platform/interfaces.h"
#include "platform/windows/win_input.h"
#include "platform/windows/win_screen.h"
#include "platform/windows/win_uia.h"
#include "platform/windows/win_wm.h"

namespace pc {

PlatformBundle createPlatform() {
    PlatformBundle b;
    auto wm     = std::make_unique<win_os::WinWindowManager>();
    auto a11y   = std::make_unique<win_os::WinUiaTree>(wm.get());
    auto screen = std::make_unique<win_os::WinScreenCapture>();
    auto input  = std::make_unique<win_os::WinInputDriver>();

    b.wm     = std::move(wm);
    b.a11y   = std::move(a11y);
    b.screen = std::move(screen);
    b.input  = std::move(input);
    return b;
}

} // namespace pc
