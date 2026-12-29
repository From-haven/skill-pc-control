#pragma once

#include "platform/interfaces.h"

namespace pc::win_os {

class WinInputDriver final : public IInputDriver {
public:
    WinInputDriver() = default;

    std::string backendName() const override { return "win32-sendinput"; }
    std::string diagnosis() const override { return ""; }
    bool isAvailable() const override { return true; }

    ActionResult move(int x, int y) override;
    ActionResult click(const std::string& button, int count,
                       std::optional<int> x, std::optional<int> y) override;
    ActionResult mouseDown(const std::string& button,
                           std::optional<int> x, std::optional<int> y) override;
    ActionResult mouseUp(const std::string& button,
                         std::optional<int> x, std::optional<int> y) override;
    ActionResult drag(int from_x, int from_y, int to_x, int to_y,
                      const std::string& button, int steps) override;
    ActionResult scroll(int dx, int dy,
                        std::optional<int> x, std::optional<int> y) override;
    ActionResult typeText(const std::string& text, bool prefer_clipboard = false) override;
    ActionResult pressKey(const std::string& keys, const std::string& action) override;
    std::optional<std::string> getClipboard(std::string& error_out) override;
    ActionResult setClipboard(const std::string& text) override;
};

} // namespace pc::win_os
