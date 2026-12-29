#include "platform/macos/mac_screen.h"
#include "platform/macos/mac_wm.h"
#include "core/image_codec.h"

#include <cstdlib>
#include <filesystem>
#include <random>
#include <sstream>

namespace pc::mac_os {

std::optional<RawImage> MacScreenCapture::captureFull(std::string& error_out) {
    std::random_device rd;
    std::ostringstream oss;
    oss << "/tmp/pc_ctl_mac_" << std::hex << rd() << ".png";
    std::string tmp = oss.str();

    // -x = silent (no camera shutter sound!), -t png = lossless before in-memory JPEG encode
    std::string cmd = "screencapture -x -t png " + shellQuote(tmp);
    int rc = std::system(cmd.c_str());
    if (rc != 0 || !std::filesystem::exists(tmp)) {
        error_out = "screencapture failed. Grant Screen Recording permission in "
                    "System Settings -> Privacy & Security -> Screen Recording.";
        return std::nullopt;
    }
    auto img = img::loadFromFile(tmp);
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    if (!img) error_out = "Failed to decode captured PNG.";
    return img;
}

std::string MacScreenCapture::diagnose() {
    bool screen_ok = CGPreflightScreenCaptureAccess();
    return std::string("macOS screencapture -x (silent), Screen Recording permission=") +
           (screen_ok ? "granted" : "NOT GRANTED (enable in System Settings -> Privacy & Security -> Screen Recording)");
}

} // namespace pc::mac_os
