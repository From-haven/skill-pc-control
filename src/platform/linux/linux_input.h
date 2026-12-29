#pragma once

#include "platform/interfaces.h"
#include <string>

namespace pc::linux_os {

class LinuxInputDriver final : public IInputDriver {
public:
    explicit LinuxInputDriver(IWindowManager* wm = nullptr);
    ~LinuxInputDriver() override;

    std::string backendName() const override;
    std::string diagnosis() const override { return diagnosis_; }
    bool isAvailable() const override { return kind_ != Kind::None; }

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

private:
    enum class Kind { None, Uinput, Ydotool, Xdotool };
    Kind kind_ = Kind::None;
    IWindowManager* wm_ = nullptr;
    std::string diagnosis_;
    bool wayland_ = false;

    // Native /dev/uinput virtual devices (lazy-initialized on first input action)
    int uinput_ptr_fd_ = -1;
    int uinput_kbd_fd_ = -1;
    int screen_w_ = 1920;
    int screen_h_ = 1080;

    void detect();
    void refreshScreenSize();
    bool ensureUinputPointer();
    bool ensureUinputKeyboard();
    void emitEvent(int fd, uint16_t type, uint16_t code, int32_t value);
    void emitSyn(int fd);
};

} // namespace pc::linux_os
