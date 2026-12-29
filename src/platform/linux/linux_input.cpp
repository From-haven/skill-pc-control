#include "platform/linux/linux_input.h"
#include "platform/linux/linux_exec.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <linux/input-event-codes.h>
#include <linux/uinput.h>
#include <sstream>
#include <sys/ioctl.h>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <vector>

namespace pc::linux_os {
namespace {

constexpr int kAbsMax = 32767;

bool canOpenUinput() {
    if (envOr("PC_CONTROL_DISABLE_UINPUT") == "1") return false;
    return access("/dev/uinput", W_OK) == 0;
}

bool ydotoolSocketExists() {
    std::vector<std::string> cands;
    if (auto s = envOr("YDOTOOL_SOCKET"); !s.empty()) cands.push_back(s);
    if (auto r = envOr("XDG_RUNTIME_DIR"); !r.empty()) cands.push_back(r + "/.ydotool_socket");
    if (auto h = envOr("HOME"); !h.empty()) cands.push_back(h + "/.ydotool_socket");
    cands.push_back("/tmp/.ydotool_socket");
    for (const auto& c : cands) {
        std::error_code ec;
        if (std::filesystem::exists(c, ec)) return true;
    }
    return false;
}

bool hasNonAscii(const std::string& s) {
    for (unsigned char c : s) {
        if (c >= 0x80 || c == '\n' || c == '\t') return true;
    }
    return false;
}

std::optional<int> buttonToX11(const std::string& btn) {
    std::string b = toLower(btn);
    if (b.empty() || b == "left") return 1;
    if (b == "middle")            return 2;
    if (b == "right")             return 3;
    return std::nullopt;
}

uint16_t x11ButtonToLinuxBtn(int x11_btn) {
    if (x11_btn == 3) return BTN_RIGHT;
    if (x11_btn == 2) return BTN_MIDDLE;
    return BTN_LEFT;
}

std::string ydotoolButtonCode(int x11_btn, const std::string& mode) {
    int base = (x11_btn == 3) ? 1 : (x11_btn == 2 ? 2 : 0);
    int mask = (mode == "down") ? 0x40 : (mode == "up" ? 0x80 : 0xC0);
    char buf[16];
    std::snprintf(buf, sizeof(buf), "0x%02X", mask | base);
    return buf;
}

std::optional<int> keyNameToLinuxCode(const std::string& raw) {
    const std::string k = toLower(raw);
    static const std::unordered_map<std::string, int> kMap = {
        {"esc", KEY_ESC}, {"escape", KEY_ESC},
        {"1", KEY_1}, {"2", KEY_2}, {"3", KEY_3}, {"4", KEY_4}, {"5", KEY_5},
        {"6", KEY_6}, {"7", KEY_7}, {"8", KEY_8}, {"9", KEY_9}, {"0", KEY_0},
        {"minus", KEY_MINUS}, {"-", KEY_MINUS}, {"equal", KEY_EQUAL}, {"=", KEY_EQUAL},
        {"backspace", KEY_BACKSPACE}, {"tab", KEY_TAB},
        {"q", KEY_Q}, {"w", KEY_W}, {"e", KEY_E}, {"r", KEY_R}, {"t", KEY_T},
        {"y", KEY_Y}, {"u", KEY_U}, {"i", KEY_I}, {"o", KEY_O}, {"p", KEY_P},
        {"leftbrace", KEY_LEFTBRACE}, {"[", KEY_LEFTBRACE},
        {"rightbrace", KEY_RIGHTBRACE}, {"]", KEY_RIGHTBRACE},
        {"enter", KEY_ENTER}, {"return", KEY_ENTER},
        {"ctrl", KEY_LEFTCTRL}, {"control", KEY_LEFTCTRL}, {"leftctrl", KEY_LEFTCTRL},
        {"a", KEY_A}, {"s", KEY_S}, {"d", KEY_D}, {"f", KEY_F}, {"g", KEY_G},
        {"h", KEY_H}, {"j", KEY_J}, {"k", KEY_K}, {"l", KEY_L},
        {"semicolon", KEY_SEMICOLON}, {";", KEY_SEMICOLON},
        {"apostrophe", KEY_APOSTROPHE}, {"'", KEY_APOSTROPHE},
        {"grave", KEY_GRAVE}, {"`", KEY_GRAVE},
        {"shift", KEY_LEFTSHIFT}, {"leftshift", KEY_LEFTSHIFT},
        {"backslash", KEY_BACKSLASH}, {"\\", KEY_BACKSLASH},
        {"z", KEY_Z}, {"x", KEY_X}, {"c", KEY_C}, {"v", KEY_V}, {"b", KEY_B},
        {"n", KEY_N}, {"m", KEY_M},
        {"comma", KEY_COMMA}, {",", KEY_COMMA},
        {"dot", KEY_DOT}, {".", KEY_DOT},
        {"slash", KEY_SLASH}, {"/", KEY_SLASH},
        {"rightshift", KEY_RIGHTSHIFT}, {"alt", KEY_LEFTALT}, {"leftalt", KEY_LEFTALT},
        {"space", KEY_SPACE}, {"spacebar", KEY_SPACE}, {"capslock", KEY_CAPSLOCK},
        {"f1", KEY_F1}, {"f2", KEY_F2}, {"f3", KEY_F3}, {"f4", KEY_F4},
        {"f5", KEY_F5}, {"f6", KEY_F6}, {"f7", KEY_F7}, {"f8", KEY_F8},
        {"f9", KEY_F9}, {"f10", KEY_F10}, {"f11", KEY_F11}, {"f12", KEY_F12},
        {"rightctrl", KEY_RIGHTCTRL}, {"rightalt", KEY_RIGHTALT}, {"altgr", KEY_RIGHTALT},
        {"home", KEY_HOME}, {"up", KEY_UP}, {"pageup", KEY_PAGEUP},
        {"left", KEY_LEFT}, {"right", KEY_RIGHT},
        {"end", KEY_END}, {"down", KEY_DOWN}, {"pagedown", KEY_PAGEDOWN},
        {"insert", KEY_INSERT}, {"delete", KEY_DELETE}, {"del", KEY_DELETE},
        {"super", KEY_LEFTMETA}, {"meta", KEY_LEFTMETA}, {"win", KEY_LEFTMETA}, {"cmd", KEY_LEFTMETA},
    };
    auto it = kMap.find(k);
    if (it == kMap.end()) return std::nullopt;
    return it->second;
}

// Map printable US-QWERTY ASCII char to {keycode, needs_shift}
std::optional<std::pair<int, bool>> asciiToKey(char c) {
    if (c >= 'a' && c <= 'z') {
        auto code = keyNameToLinuxCode(std::string(1, c));
        if (code) return std::make_pair(*code, false);
    }
    if (c >= 'A' && c <= 'Z') {
        auto code = keyNameToLinuxCode(std::string(1, static_cast<char>(c - 'A' + 'a')));
        if (code) return std::make_pair(*code, true);
    }
    if (c >= '0' && c <= '9') {
        auto code = keyNameToLinuxCode(std::string(1, c));
        if (code) return std::make_pair(*code, false);
    }
    switch (c) {
        case ' ':  return std::make_pair(KEY_SPACE, false);
        case '-':  return std::make_pair(KEY_MINUS, false);
        case '_':  return std::make_pair(KEY_MINUS, true);
        case '=':  return std::make_pair(KEY_EQUAL, false);
        case '+':  return std::make_pair(KEY_EQUAL, true);
        case '[':  return std::make_pair(KEY_LEFTBRACE, false);
        case '{':  return std::make_pair(KEY_LEFTBRACE, true);
        case ']':  return std::make_pair(KEY_RIGHTBRACE, false);
        case '}':  return std::make_pair(KEY_RIGHTBRACE, true);
        case ';':  return std::make_pair(KEY_SEMICOLON, false);
        case ':':  return std::make_pair(KEY_SEMICOLON, true);
        case '\'': return std::make_pair(KEY_APOSTROPHE, false);
        case '"':  return std::make_pair(KEY_APOSTROPHE, true);
        case '`':  return std::make_pair(KEY_GRAVE, false);
        case '~':  return std::make_pair(KEY_GRAVE, true);
        case '\\': return std::make_pair(KEY_BACKSLASH, false);
        case '|':  return std::make_pair(KEY_BACKSLASH, true);
        case ',':  return std::make_pair(KEY_COMMA, false);
        case '<':  return std::make_pair(KEY_COMMA, true);
        case '.':  return std::make_pair(KEY_DOT, false);
        case '>':  return std::make_pair(KEY_DOT, true);
        case '/':  return std::make_pair(KEY_SLASH, false);
        case '?':  return std::make_pair(KEY_SLASH, true);
        case '!':  return std::make_pair(KEY_1, true);
        case '@':  return std::make_pair(KEY_2, true);
        case '#':  return std::make_pair(KEY_3, true);
        case '$':  return std::make_pair(KEY_4, true);
        case '%':  return std::make_pair(KEY_5, true);
        case '^':  return std::make_pair(KEY_6, true);
        case '&':  return std::make_pair(KEY_7, true);
        case '*':  return std::make_pair(KEY_8, true);
        case '(':  return std::make_pair(KEY_9, true);
        case ')':  return std::make_pair(KEY_0, true);
        default:   return std::nullopt;
    }
}

std::string keyNameToX11(const std::string& raw) {
    const std::string k = toLower(raw);
    static const std::unordered_map<std::string, std::string> kMap = {
        {"esc", "Escape"}, {"escape", "Escape"},
        {"backspace", "BackSpace"}, {"tab", "Tab"},
        {"enter", "Return"}, {"return", "Return"},
        {"ctrl", "ctrl"}, {"control", "ctrl"}, {"leftctrl", "ctrl"}, {"rightctrl", "ctrl"},
        {"shift", "shift"}, {"leftshift", "shift"}, {"rightshift", "shift"},
        {"alt", "alt"}, {"leftalt", "alt"}, {"rightalt", "alt"},
        {"space", "space"}, {"spacebar", "space"},
        {"super", "super"}, {"meta", "super"}, {"win", "super"}, {"cmd", "super"},
        {"up", "Up"}, {"down", "Down"}, {"left", "Left"}, {"right", "Right"},
        {"home", "Home"}, {"end", "End"}, {"pageup", "Prior"}, {"pagedown", "Next"},
        {"insert", "Insert"}, {"delete", "Delete"}, {"del", "Delete"},
        {"f1", "F1"}, {"f2", "F2"}, {"f3", "F3"}, {"f4", "F4"},
        {"f5", "F5"}, {"f6", "F6"}, {"f7", "F7"}, {"f8", "F8"},
        {"f9", "F9"}, {"f10", "F10"}, {"f11", "F11"}, {"f12", "F12"},
    };
    auto it = kMap.find(k);
    return (it != kMap.end()) ? it->second : k;
}

std::vector<std::string> splitCombo(const std::string& combo) {
    std::vector<std::string> out;
    std::stringstream ss(combo);
    std::string tok;
    while (std::getline(ss, tok, '+')) {
        size_t a = tok.find_first_not_of(" \t");
        size_t b = tok.find_last_not_of(" \t");
        if (a != std::string::npos) out.push_back(tok.substr(a, b - a + 1));
    }
    return out;
}

} // namespace

LinuxInputDriver::LinuxInputDriver(IWindowManager* wm) : wm_(wm) {
    detect();
    refreshScreenSize();
}

LinuxInputDriver::~LinuxInputDriver() {
    if (uinput_ptr_fd_ >= 0 || uinput_kbd_fd_ >= 0) {
        // Let compositor/libinput drain the final evdev events before destroying virtual devices
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    if (uinput_ptr_fd_ >= 0) {
        ioctl(uinput_ptr_fd_, UI_DEV_DESTROY);
        close(uinput_ptr_fd_);
    }
    if (uinput_kbd_fd_ >= 0) {
        ioctl(uinput_kbd_fd_, UI_DEV_DESTROY);
        close(uinput_kbd_fd_);
    }
}

void LinuxInputDriver::refreshScreenSize() {
    if (!wm_) return;
    if (auto m = wm_->primaryMonitor(); m && m->logical_w > 0 && m->logical_h > 0) {
        screen_w_ = m->logical_w;
        screen_h_ = m->logical_h;
    }
}

void LinuxInputDriver::detect() {
    wayland_ = (envOr("XDG_SESSION_TYPE") == "wayland" || !envOr("WAYLAND_DISPLAY").empty());

    // Prefer native /dev/uinput EV_ABS pointer + keyboard: pixel-perfect on GNOME Wayland
    // (immune to libinput pointer acceleration!), zero daemon, zero subprocess overhead.
    if (canOpenUinput()) {
        kind_ = Kind::Uinput;
        return;
    }

    const bool have_ydotool = haveProgram("ydotool");
    const bool have_xdotool = haveProgram("xdotool");
    const bool yd_ok = have_ydotool && ydotoolSocketExists();
    const bool xd_ok = have_xdotool && !envOr("DISPLAY").empty();

    if (wayland_) {
        if (yd_ok)      kind_ = Kind::Ydotool;
        else if (xd_ok) kind_ = Kind::Xdotool;
    } else {
        if (xd_ok)      kind_ = Kind::Xdotool;
        else if (yd_ok) kind_ = Kind::Ydotool;
    }

    if (kind_ == Kind::Xdotool && wayland_) {
        diagnosis_ = "Using xdotool on Wayland (only XWayland windows work). "
                     "Add your user to 'input' group for /dev/uinput or start ydotoold.";
    } else if (kind_ == Kind::None) {
        diagnosis_ = "No input driver available. Grant /dev/uinput access (sudo usermod -aG input $USER) "
                     "or install ydotool/xdotool.";
    }
}

std::string LinuxInputDriver::backendName() const {
    switch (kind_) {
        case Kind::Uinput:  return "uinput-abs (native)";
        case Kind::Ydotool: return "ydotool";
        case Kind::Xdotool: return "xdotool";
        default:            return "none";
    }
}

bool LinuxInputDriver::ensureUinputPointer() {
    if (uinput_ptr_fd_ >= 0) return true;
    int fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
    if (fd < 0) return false;

    // Configure as a QEMU-style absolute tablet pointer: EV_ABS (0..32767) + buttons + wheel.
    // libinput/Mutter maps ABS_X/ABS_Y directly 1:1 to display bounds with ZERO mouse acceleration!
    ioctl(fd, UI_SET_EVBIT, EV_KEY);
    ioctl(fd, UI_SET_KEYBIT, BTN_LEFT);
    ioctl(fd, UI_SET_KEYBIT, BTN_RIGHT);
    ioctl(fd, UI_SET_KEYBIT, BTN_MIDDLE);

    ioctl(fd, UI_SET_EVBIT, EV_ABS);
    ioctl(fd, UI_SET_ABSBIT, ABS_X);
    ioctl(fd, UI_SET_ABSBIT, ABS_Y);

    ioctl(fd, UI_SET_EVBIT, EV_REL);
    ioctl(fd, UI_SET_RELBIT, REL_WHEEL);
    ioctl(fd, UI_SET_RELBIT, REL_HWHEEL);

    struct uinput_abs_setup abs_x{};
    abs_x.code = ABS_X;
    abs_x.absinfo.minimum = 0;
    abs_x.absinfo.maximum = kAbsMax;
    ioctl(fd, UI_ABS_SETUP, &abs_x);

    struct uinput_abs_setup abs_y{};
    abs_y.code = ABS_Y;
    abs_y.absinfo.minimum = 0;
    abs_y.absinfo.maximum = kAbsMax;
    ioctl(fd, UI_ABS_SETUP, &abs_y);

    struct uinput_setup setup{};
    std::strncpy(setup.name, "pc-control virtual pointer", UINPUT_MAX_NAME_SIZE - 1);
    setup.id.bustype = BUS_USB;
    setup.id.vendor  = 0x1234;
    setup.id.product = 0x5678;
    setup.id.version = 1;

    if (ioctl(fd, UI_DEV_SETUP, &setup) < 0 || ioctl(fd, UI_DEV_CREATE) < 0) {
        close(fd);
        return false;
    }

    uinput_ptr_fd_ = fd;
    // Allow udev/libinput to register the newly created virtual pointer (~180ms, once per process)
    std::this_thread::sleep_for(std::chrono::milliseconds(180));
    return true;
}

bool LinuxInputDriver::ensureUinputKeyboard() {
    if (uinput_kbd_fd_ >= 0) return true;
    int fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
    if (fd < 0) return false;

    ioctl(fd, UI_SET_EVBIT, EV_KEY);
    for (int k = 1; k < 248; ++k) {
        ioctl(fd, UI_SET_KEYBIT, k);
    }

    struct uinput_setup setup{};
    std::strncpy(setup.name, "pc-control virtual keyboard", UINPUT_MAX_NAME_SIZE - 1);
    setup.id.bustype = BUS_USB;
    setup.id.vendor  = 0x1234;
    setup.id.product = 0x5679;
    setup.id.version = 1;

    if (ioctl(fd, UI_DEV_SETUP, &setup) < 0 || ioctl(fd, UI_DEV_CREATE) < 0) {
        close(fd);
        return false;
    }

    uinput_kbd_fd_ = fd;
    // Allow udev/libinput/XKB keymap compilation to finish before emitting first key
    std::this_thread::sleep_for(std::chrono::milliseconds(280));
    return true;
}

void LinuxInputDriver::emitEvent(int fd, uint16_t type, uint16_t code, int32_t value) {
    struct input_event ev{};
    ev.type  = type;
    ev.code  = code;
    ev.value = value;
    ssize_t ignored = write(fd, &ev, sizeof(ev));
    (void)ignored;
}

void LinuxInputDriver::emitSyn(int fd) {
    emitEvent(fd, EV_SYN, SYN_REPORT, 0);
}

ActionResult LinuxInputDriver::move(int x, int y) {
    if (kind_ == Kind::None) return {false, "", diagnosis_};
    if (kind_ == Kind::Uinput) {
        if (!ensureUinputPointer()) return {false, "", "Failed to create /dev/uinput pointer"};
        int cx = std::clamp(x, 0, std::max(1, screen_w_ - 1));
        int cy = std::clamp(y, 0, std::max(1, screen_h_ - 1));
        int ax = static_cast<int>(std::lround(static_cast<double>(cx) * kAbsMax / std::max(1, screen_w_ - 1)));
        int ay = static_cast<int>(std::lround(static_cast<double>(cy) * kAbsMax / std::max(1, screen_h_ - 1)));
        emitEvent(uinput_ptr_fd_, EV_ABS, ABS_X, ax);
        emitEvent(uinput_ptr_fd_, EV_ABS, ABS_Y, ay);
        emitSyn(uinput_ptr_fd_);
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
        return {true, "Moved cursor to (" + std::to_string(cx) + "," + std::to_string(cy) + ")", ""};
    }

    std::string cmd = (kind_ == Kind::Ydotool)
        ? "ydotool mousemove --absolute -x " + std::to_string(x) + " -y " + std::to_string(y)
        : "xdotool mousemove " + std::to_string(x) + " " + std::to_string(y);
    return runQuiet(cmd, 3000)
        ? ActionResult{true, "Moved cursor to (" + std::to_string(x) + "," + std::to_string(y) + ")", ""}
        : ActionResult{false, "", "Move command failed: " + cmd};
}

ActionResult LinuxInputDriver::click(const std::string& button, int count,
                                     std::optional<int> x, std::optional<int> y) {
    if (kind_ == Kind::None) return {false, "", diagnosis_};
    auto b = buttonToX11(button);
    if (!b) return {false, "", "Invalid mouse button: " + button};
    count = std::clamp(count, 1, 3);

    if (x && y) {
        auto m = move(*x, *y);
        if (!m.ok) return m;
    }

    if (kind_ == Kind::Uinput) {
        if (!ensureUinputPointer()) return {false, "", "Failed to create /dev/uinput pointer"};
        uint16_t code = x11ButtonToLinuxBtn(*b);
        for (int i = 0; i < count; ++i) {
            emitEvent(uinput_ptr_fd_, EV_KEY, code, 1);
            emitSyn(uinput_ptr_fd_);
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
            emitEvent(uinput_ptr_fd_, EV_KEY, code, 0);
            emitSyn(uinput_ptr_fd_);
            if (i + 1 < count) std::this_thread::sleep_for(std::chrono::milliseconds(45));
        }
        return {true, "Clicked " + button + " x" + std::to_string(count) +
                      (x && y ? (" at (" + std::to_string(*x) + "," + std::to_string(*y) + ")") : ""), ""};
    }

    std::string cmd = (kind_ == Kind::Ydotool)
        ? "ydotool click --repeat " + std::to_string(count) + " " + ydotoolButtonCode(*b, "click")
        : "xdotool click --repeat " + std::to_string(count) + " " + std::to_string(*b);
    return runQuiet(cmd, 3000)
        ? ActionResult{true, "Clicked " + button + " x" + std::to_string(count), ""}
        : ActionResult{false, "", "Click command failed: " + cmd};
}

ActionResult LinuxInputDriver::mouseDown(const std::string& button,
                                         std::optional<int> x, std::optional<int> y) {
    if (kind_ == Kind::None) return {false, "", diagnosis_};
    auto b = buttonToX11(button);
    if (!b) return {false, "", "Invalid mouse button: " + button};
    if (x && y) {
        auto m = move(*x, *y);
        if (!m.ok) return m;
    }
    if (kind_ == Kind::Uinput) {
        if (!ensureUinputPointer()) return {false, "", "Failed to create /dev/uinput pointer"};
        emitEvent(uinput_ptr_fd_, EV_KEY, x11ButtonToLinuxBtn(*b), 1);
        emitSyn(uinput_ptr_fd_);
        return {true, "Mouse down " + button, ""};
    }
    std::string cmd = (kind_ == Kind::Ydotool)
        ? "ydotool click " + ydotoolButtonCode(*b, "down")
        : "xdotool mousedown " + std::to_string(*b);
    return runQuiet(cmd, 3000)
        ? ActionResult{true, "Mouse down " + button, ""}
        : ActionResult{false, "", "Mouse down failed"};
}

ActionResult LinuxInputDriver::mouseUp(const std::string& button,
                                       std::optional<int> x, std::optional<int> y) {
    if (kind_ == Kind::None) return {false, "", diagnosis_};
    auto b = buttonToX11(button);
    if (!b) return {false, "", "Invalid mouse button: " + button};
    if (x && y) {
        auto m = move(*x, *y);
        if (!m.ok) return m;
    }
    if (kind_ == Kind::Uinput) {
        if (!ensureUinputPointer()) return {false, "", "Failed to create /dev/uinput pointer"};
        emitEvent(uinput_ptr_fd_, EV_KEY, x11ButtonToLinuxBtn(*b), 0);
        emitSyn(uinput_ptr_fd_);
        return {true, "Mouse up " + button, ""};
    }
    std::string cmd = (kind_ == Kind::Ydotool)
        ? "ydotool click " + ydotoolButtonCode(*b, "up")
        : "xdotool mouseup " + std::to_string(*b);
    return runQuiet(cmd, 3000)
        ? ActionResult{true, "Mouse up " + button, ""}
        : ActionResult{false, "", "Mouse up failed"};
}

ActionResult LinuxInputDriver::drag(int from_x, int from_y, int to_x, int to_y,
                                    const std::string& button, int steps) {
    if (kind_ == Kind::None) return {false, "", diagnosis_};
    steps = std::clamp(steps, 2, 30);

    auto r1 = mouseDown(button, from_x, from_y);
    if (!r1.ok) return r1;
    std::this_thread::sleep_for(std::chrono::milliseconds(40));

    for (int i = 1; i <= steps; ++i) {
        double t = static_cast<double>(i) / steps;
        int cx = static_cast<int>(std::lround(from_x + (to_x - from_x) * t));
        int cy = static_cast<int>(std::lround(from_y + (to_y - from_y) * t));
        move(cx, cy);
        std::this_thread::sleep_for(std::chrono::milliseconds(12));
    }

    auto r2 = mouseUp(button, to_x, to_y);
    if (!r2.ok) return r2;
    return {true,
            "Dragged from (" + std::to_string(from_x) + "," + std::to_string(from_y) +
            ") to (" + std::to_string(to_x) + "," + std::to_string(to_y) + ")", ""};
}

ActionResult LinuxInputDriver::scroll(int dx, int dy,
                                      std::optional<int> x, std::optional<int> y) {
    if (kind_ == Kind::None) return {false, "", diagnosis_};
    if (x && y) {
        auto m = move(*x, *y);
        if (!m.ok) return m;
    }
    if (dx == 0 && dy == 0) return {true, "No scroll delta", ""};

    if (kind_ == Kind::Uinput) {
        if (!ensureUinputPointer()) return {false, "", "Failed to create /dev/uinput pointer"};
        // Linux REL_WHEEL: positive = up, negative = down (invert our dy where positive = down)
        int steps_y = std::abs(dy);
        int dir_y   = (dy > 0) ? -1 : 1;
        for (int i = 0; i < steps_y; ++i) {
            emitEvent(uinput_ptr_fd_, EV_REL, REL_WHEEL, dir_y);
            emitSyn(uinput_ptr_fd_);
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        int steps_x = std::abs(dx);
        int dir_x   = (dx > 0) ? 1 : -1;
        for (int i = 0; i < steps_x; ++i) {
            emitEvent(uinput_ptr_fd_, EV_REL, REL_HWHEEL, dir_x);
            emitSyn(uinput_ptr_fd_);
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        return {true, "Scrolled dx=" + std::to_string(dx) + " dy=" + std::to_string(dy), ""};
    }

    std::string cmd;
    if (kind_ == Kind::Ydotool) {
        cmd = "ydotool mousemove --wheel -x " + std::to_string(dx) + " -y " + std::to_string(dy);
    } else {
        std::vector<std::string> parts;
        if (dy != 0) {
            int btn = dy > 0 ? 5 : 4;
            parts.push_back("xdotool click --repeat " + std::to_string(std::abs(dy)) + " " + std::to_string(btn));
        }
        if (dx != 0) {
            int btn = dx > 0 ? 7 : 6;
            parts.push_back("xdotool click --repeat " + std::to_string(std::abs(dx)) + " " + std::to_string(btn));
        }
        cmd = parts.size() == 2 ? (parts[0] + " && " + parts[1]) : parts[0];
    }
    return runQuiet(cmd, 3000)
        ? ActionResult{true, "Scrolled dx=" + std::to_string(dx) + " dy=" + std::to_string(dy), ""}
        : ActionResult{false, "", "Scroll failed: " + cmd};
}

std::optional<std::string> LinuxInputDriver::getClipboard(std::string& error_out) {
    if (wayland_ && haveProgram("wl-paste")) {
        auto out = runCapture("wl-paste --no-newline", 2000);
        if (out) return out;
    }
    if (haveProgram("xclip") && !envOr("DISPLAY").empty()) {
        auto out = runCapture("xclip -o -selection clipboard", 2000);
        if (out) return out;
    }
    if (haveProgram("xsel") && !envOr("DISPLAY").empty()) {
        auto out = runCapture("xsel -ob", 2000);
        if (out) return out;
    }
    error_out = "No clipboard tool available (install wl-clipboard or xclip).";
    return std::nullopt;
}

ActionResult LinuxInputDriver::setClipboard(const std::string& text) {
    if (wayland_ && haveProgram("wl-copy")) {
        if (runWithStdin("wl-copy", text, 2000)) {
            return {true, "Clipboard updated via wl-copy", ""};
        }
    }
    if (haveProgram("xclip") && !envOr("DISPLAY").empty()) {
        if (runWithStdin("xclip -i -selection clipboard", text, 2000)) {
            return {true, "Clipboard updated via xclip", ""};
        }
    }
    if (haveProgram("xsel") && !envOr("DISPLAY").empty()) {
        if (runWithStdin("xsel -ib", text, 2000)) {
            return {true, "Clipboard updated via xsel", ""};
        }
    }
    return {false, "", "No clipboard tool available (install wl-clipboard or xclip)."};
}

ActionResult LinuxInputDriver::typeText(const std::string& text, bool prefer_clipboard) {
    if (kind_ == Kind::None) return {false, "", diagnosis_};

    if (prefer_clipboard || hasNonAscii(text)) {
        std::string clip_err;
        auto prev_clip = getClipboard(clip_err);
        auto set_res = setClipboard(text);
        if (set_res.ok) {
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            auto paste_res = pressKey("ctrl+v", "press");
            if (paste_res.ok) {
                if (prev_clip) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(60));
                    setClipboard(*prev_clip);
                }
                return {true, "Typed text via clipboard paste (Unicode-safe)", ""};
            }
        }
    }

    if (kind_ == Kind::Uinput) {
        if (!ensureUinputKeyboard()) return {false, "", "Failed to create /dev/uinput keyboard"};
        for (char c : text) {
            auto mapped = asciiToKey(c);
            if (!mapped) continue;
            auto [code, shift] = *mapped;
            if (shift) {
                emitEvent(uinput_kbd_fd_, EV_KEY, KEY_LEFTSHIFT, 1);
                emitSyn(uinput_kbd_fd_);
            }
            emitEvent(uinput_kbd_fd_, EV_KEY, static_cast<uint16_t>(code), 1);
            emitSyn(uinput_kbd_fd_);
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
            emitEvent(uinput_kbd_fd_, EV_KEY, static_cast<uint16_t>(code), 0);
            emitSyn(uinput_kbd_fd_);
            if (shift) {
                emitEvent(uinput_kbd_fd_, EV_KEY, KEY_LEFTSHIFT, 0);
                emitSyn(uinput_kbd_fd_);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
        }
        return {true, "Typed text via native uinput keyboard", ""};
    }

    std::string cmd = (kind_ == Kind::Ydotool)
        ? "ydotool type --key-delay 4 " + shellQuote(text)
        : "xdotool type --clearmodifiers --delay 8 " + shellQuote(text);
    return runQuiet(cmd, 8000)
        ? ActionResult{true, "Typed text via " + backendName(), ""}
        : ActionResult{false, "", "Type command failed: " + cmd};
}

ActionResult LinuxInputDriver::pressKey(const std::string& keys, const std::string& action) {
    if (kind_ == Kind::None) return {false, "", diagnosis_};
    auto tokens = splitCombo(keys);
    if (tokens.empty()) return {false, "", "Empty key combo"};

    if (kind_ == Kind::Uinput) {
        if (!ensureUinputKeyboard()) return {false, "", "Failed to create /dev/uinput keyboard"};
        std::vector<int> codes;
        for (const auto& t : tokens) {
            auto c = keyNameToLinuxCode(t);
            if (!c) return {false, "", "Unknown key name: " + t};
            codes.push_back(*c);
        }
        if (action == "down" || action == "press") {
            for (int c : codes) {
                emitEvent(uinput_kbd_fd_, EV_KEY, static_cast<uint16_t>(c), 1);
                emitSyn(uinput_kbd_fd_);
                std::this_thread::sleep_for(std::chrono::milliseconds(8));
            }
        }
        if (action == "press") {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        if (action == "up" || action == "press") {
            for (auto it = codes.rbegin(); it != codes.rend(); ++it) {
                emitEvent(uinput_kbd_fd_, EV_KEY, static_cast<uint16_t>(*it), 0);
                emitSyn(uinput_kbd_fd_);
                std::this_thread::sleep_for(std::chrono::milliseconds(8));
            }
        }
        return {true, "Key " + action + ": " + keys, ""};
    }

    std::string cmd;
    if (kind_ == Kind::Ydotool) {
        std::vector<int> codes;
        for (const auto& t : tokens) {
            auto c = keyNameToLinuxCode(t);
            if (!c) return {false, "", "Unknown key name: " + t};
            codes.push_back(*c);
        }
        std::ostringstream oss;
        oss << "ydotool key";
        if (action == "down") {
            for (int c : codes) oss << " " << c << ":1";
        } else if (action == "up") {
            for (auto it = codes.rbegin(); it != codes.rend(); ++it) oss << " " << *it << ":0";
        } else {
            for (int c : codes) oss << " " << c << ":1";
            for (auto it = codes.rbegin(); it != codes.rend(); ++it) oss << " " << *it << ":0";
        }
        cmd = oss.str();
    } else {
        std::string joined;
        for (size_t i = 0; i < tokens.size(); ++i) {
            if (i) joined += "+";
            joined += keyNameToX11(tokens[i]);
        }
        if (action == "down")      cmd = "xdotool keydown --clearmodifiers " + shellQuote(joined);
        else if (action == "up")   cmd = "xdotool keyup " + shellQuote(joined);
        else                       cmd = "xdotool key --clearmodifiers " + shellQuote(joined);
    }

    return runQuiet(cmd, 3000)
        ? ActionResult{true, "Key " + action + ": " + keys, ""}
        : ActionResult{false, "", "Key command failed: " + cmd};
}

} // namespace pc::linux_os
