#pragma once

#include "platform/interfaces.h"
#include <string>

namespace pc::linux_os {

class LinuxScreenCapture final : public IScreenCapture {
public:
    LinuxScreenCapture() = default;

    std::string lastBackend() const override { return last_backend_; }
    std::optional<RawImage> captureFull(std::string& error_out) override;
    std::string diagnose() override;

private:
    bool captureViaGnomeDbus(const std::string& dest, std::string& err_out);
    bool captureViaPortal(std::string& file_path_out, std::string& err_out);
    bool captureViaCliFallback(const std::string& dest, std::string& err_out);

    std::string last_backend_;
};

} // namespace pc::linux_os
