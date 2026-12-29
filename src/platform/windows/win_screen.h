#pragma once

#include "platform/interfaces.h"

namespace pc::win_os {

class WinScreenCapture final : public IScreenCapture {
public:
    WinScreenCapture() = default;

    std::string lastBackend() const override { return "win32-gdi"; }
    std::optional<RawImage> captureFull(std::string& error_out) override;
    std::string diagnose() override;
};

} // namespace pc::win_os
