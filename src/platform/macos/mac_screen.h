#pragma once

#include "platform/interfaces.h"

namespace pc::mac_os {

class MacScreenCapture final : public IScreenCapture {
public:
    MacScreenCapture() = default;

    std::string lastBackend() const override { return "macos-screencapture"; }
    std::optional<RawImage> captureFull(std::string& error_out) override;
    std::string diagnose() override;
};

} // namespace pc::mac_os
