#include "platform/macos/mac_input.h"
#include "platform/macos/mac_wm.h"

#include <ApplicationServices/ApplicationServices.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <vector>

namespace pc::mac_os {
namespace {

CGPoint currentCursor() {
    CGEventRef ev = CGEventCreate(nullptr);
    CGPoint pt = CGEventGetLocation(ev);
    CFRelease(ev);
    return pt;
}

CGMouseButton toCgBtn(const std::string& btn) {
    std::string b = toLower(btn);
    if (b == "right")  return kCGMouseButtonRight;
    if (b == "middle") return kCGMouseButtonCenter;
    return kCGMouseButtonLeft;
}

CGEventType btnEventType(const std::string& btn, const std::string& phase) {
    std::string b = toLower(btn);
    if (b == "right") {
        if (phase == "down") return kCGEventRightMouseDown;
        if (phase == "up")   return kCGEventRightMouseUp;
        return kCGEventRightMouseDragged;
    }
    if (b == "middle") {
        if (phase == "down") return kCGEventOtherMouseDown;
        if (phase == "up")   return kCGEventOtherMouseUp;
        return kCGEventOtherMouseDragged;
    }
    if (phase == "down") return kCGEventLeftMouseDown;
    if (phase == "up")   return kCGEventLeftMouseUp;
    return kCGEventLeftMouseDragged;
}

std::optional<CGKeyCode> keyNameToMacCode(const std::string& raw) {
    const std::string k = toLower(raw);
    static const std::unordered_map<std::string, CGKeyCode> kMap = {
        {"a", 0}, {"s", 1}, {"d", 2}, {"f", 3}, {"h", 4}, {"g", 5}, {"z", 6}, {"x", 7},
        {"c", 8}, {"v", 9}, {"b", 11}, {"q", 12}, {"w", 13}, {"e", 14}, {"r", 15},
        {"y", 16}, {"t", 17}, {"1", 18}, {"2", 19}, {"3", 20}, {"4", 21}, {"6", 22},
        {"5", 23}, {"=", 24}, {"9", 25}, {"7", 26}, {"-", 27}, {"8", 28}, {"0", 29},
        {"]", 30}, {"o", 31}, {"u", 32}, {"[", 33}, {"i", 34}, {"p", 35},
        {"enter", 36}, {"return", 36}, {"l", 37}, {"j", 38}, {"'", 39}, {"k", 40},
        {";", 41}, {"\\", 42}, {",", 43}, {"/", 44}, {"n", 45}, {"m", 46}, {".", 47},
        {"tab", 48}, {"space", 49}, {"spacebar", 49}, {"`", 50},
        {"backspace", 51}, {"esc", 53}, {"escape", 53},
        {"cmd", 55}, {"super", 55}, {"meta", 55}, {"win", 55},
        {"shift", 56}, {"leftshift", 56}, {"capslock", 57},
        {"alt", 58}, {"option", 58}, {"leftalt", 58},
        {"ctrl", 59}, {"control", 59}, {"leftctrl", 59},
        {"rightshift", 60}, {"rightalt", 61}, {"rightctrl", 62},
        {"f1", 122}, {"f2", 120}, {"f3", 99}, {"f4", 118}, {"f5", 96}, {"f6", 97},
        {"f7", 98}, {"f8", 100}, {"f9", 101}, {"f10", 109}, {"f11", 103}, {"f12", 111},
        {"home", 115}, {"pageup", 116}, {"delete", 117}, {"del", 117},
        {"end", 119}, {"pagedown", 121},
        {"left", 123}, {"right", 124}, {"down", 125}, {"up", 126},
    };
    auto it = kMap.find(k);
    if (it != kMap.end()) return it->second;
    return std::nullopt;
}

CGEventFlags modifierFlagForKey(const std::string& raw) {
    std::string k = toLower(raw);
    if (k == "cmd" || k == "super" || k == "meta" || k == "win") return kCGEventFlagMaskCommand;
    if (k == "ctrl" || k == "control" || k == "leftctrl" || k == "rightctrl") return kCGEventFlagMaskControl;
    if (k == "alt" || k == "option" || k == "leftalt" || k == "rightalt") return kCGEventFlagMaskAlternate;
    if (k == "shift" || k == "leftshift" || k == "rightshift") return kCGEventFlagMaskShift;
    return 0;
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

std::string MacInputDriver::diagnosis() const {
    return AXIsProcessTrusted()
        ? ""
        : "Accessibility permission NOT GRANTED (System Settings -> Privacy & Security -> Accessibility).";
}

ActionResult MacInputDriver::move(int x, int y) {
    CGPoint pt{static_cast<CGFloat>(x), static_cast<CGFloat>(y)};
    CGEventRef ev = CGEventCreateMouseEvent(nullptr, kCGEventMouseMoved, pt, kCGMouseButtonLeft);
    CGEventPost(kCGHIDEventTap, ev);
    CFRelease(ev);
    return {true, "Moved cursor to (" + std::to_string(x) + "," + std::to_string(y) + ")", ""};
}

ActionResult MacInputDriver::click(const std::string& button, int count,
                                   std::optional<int> x, std::optional<int> y) {
    CGPoint pt = (x && y) ? CGPoint{static_cast<CGFloat>(*x), static_cast<CGFloat>(*y)} : currentCursor();
    count = std::clamp(count, 1, 3);
    CGMouseButton btn = toCgBtn(button);
    CGEventType down_t = btnEventType(button, "down");
    CGEventType up_t   = btnEventType(button, "up");

    for (int i = 1; i <= count; ++i) {
        CGEventRef d = CGEventCreateMouseEvent(nullptr, down_t, pt, btn);
        CGEventRef u = CGEventCreateMouseEvent(nullptr, up_t, pt, btn);
        CGEventSetIntegerValueField(d, kCGMouseEventClickState, i);
        CGEventSetIntegerValueField(u, kCGMouseEventClickState, i);
        CGEventPost(kCGHIDEventTap, d);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        CGEventPost(kCGHIDEventTap, u);
        CFRelease(d);
        CFRelease(u);
        if (i < count) std::this_thread::sleep_for(std::chrono::milliseconds(35));
    }
    return {true, "Clicked " + button + " x" + std::to_string(count), ""};
}

ActionResult MacInputDriver::mouseDown(const std::string& button,
                                       std::optional<int> x, std::optional<int> y) {
    CGPoint pt = (x && y) ? CGPoint{static_cast<CGFloat>(*x), static_cast<CGFloat>(*y)} : currentCursor();
    CGEventRef d = CGEventCreateMouseEvent(nullptr, btnEventType(button, "down"), pt, toCgBtn(button));
    CGEventPost(kCGHIDEventTap, d);
    CFRelease(d);
    return {true, "Mouse down " + button, ""};
}

ActionResult MacInputDriver::mouseUp(const std::string& button,
                                     std::optional<int> x, std::optional<int> y) {
    CGPoint pt = (x && y) ? CGPoint{static_cast<CGFloat>(*x), static_cast<CGFloat>(*y)} : currentCursor();
    CGEventRef u = CGEventCreateMouseEvent(nullptr, btnEventType(button, "up"), pt, toCgBtn(button));
    CGEventPost(kCGHIDEventTap, u);
    CFRelease(u);
    return {true, "Mouse up " + button, ""};
}

ActionResult MacInputDriver::drag(int from_x, int from_y, int to_x, int to_y,
                                  const std::string& button, int steps) {
    steps = std::clamp(steps, 2, 30);
    CGMouseButton btn = toCgBtn(button);
    CGEventType drag_t = btnEventType(button, "drag");
    mouseDown(button, from_x, from_y);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    for (int i = 1; i <= steps; ++i) {
        double t = static_cast<double>(i) / steps;
        CGPoint pt{static_cast<CGFloat>(from_x + (to_x - from_x) * t),
                   static_cast<CGFloat>(from_y + (to_y - from_y) * t)};
        CGEventRef ev = CGEventCreateMouseEvent(nullptr, drag_t, pt, btn);
        CGEventPost(kCGHIDEventTap, ev);
        CFRelease(ev);
        std::this_thread::sleep_for(std::chrono::milliseconds(12));
    }
    mouseUp(button, to_x, to_y);
    return {true, "Dragged via macOS CGEvent", ""};
}

ActionResult MacInputDriver::scroll(int dx, int dy,
                                    std::optional<int> x, std::optional<int> y) {
    if (x && y) move(*x, *y);
    CGEventRef ev = CGEventCreateScrollWheelEvent(nullptr, kCGScrollEventUnitLine, 2, -dy, -dx);
    CGEventPost(kCGHIDEventTap, ev);
    CFRelease(ev);
    return {true, "Scrolled dx=" + std::to_string(dx) + " dy=" + std::to_string(dy), ""};
}

ActionResult MacInputDriver::typeText(const std::string& text, bool prefer_clipboard) {
    if (prefer_clipboard) {
        std::string err;
        auto prev = getClipboard(err);
        if (setClipboard(text).ok) {
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            pressKey("cmd+v", "press");
            if (prev) {
                std::this_thread::sleep_for(std::chrono::milliseconds(60));
                setClipboard(*prev);
            }
            return {true, "Typed text via pbcopy + Cmd+V", ""};
        }
    }

    CFStringRef cf = CFStringCreateWithBytes(
        kCFAllocatorDefault, reinterpret_cast<const UInt8*>(text.data()),
        static_cast<CFIndex>(text.size()), kCFStringEncodingUTF8, false);
    if (!cf) return {false, "", "Invalid UTF-8 string."};

    CFIndex len = CFStringGetLength(cf);
    std::vector<UniChar> u16(static_cast<size_t>(len));
    CFStringGetCharacters(cf, CFRangeMake(0, len), u16.data());
    CFRelease(cf);

    // Send in small chunks via CGEventKeyboardSetUnicodeString (native Unicode/Vietnamese!)
    for (size_t i = 0; i < u16.size(); i += 16) {
        size_t chunk = std::min<size_t>(16, u16.size() - i);
        CGEventRef d = CGEventCreateKeyboardEvent(nullptr, 0, true);
        CGEventRef u = CGEventCreateKeyboardEvent(nullptr, 0, false);
        CGEventKeyboardSetUnicodeString(d, static_cast<UniCharCount>(chunk), u16.data() + i);
        CGEventKeyboardSetUnicodeString(u, static_cast<UniCharCount>(chunk), u16.data() + i);
        CGEventPost(kCGHIDEventTap, d);
        CGEventPost(kCGHIDEventTap, u);
        CFRelease(d);
        CFRelease(u);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return {true, "Typed text via macOS CGEvent Unicode", ""};
}

ActionResult MacInputDriver::pressKey(const std::string& keys, const std::string& action) {
    auto tokens = splitCombo(keys);
    if (tokens.empty()) return {false, "", "Empty key combo"};

    CGEventFlags flags = 0;
    std::vector<CGKeyCode> codes;
    for (const auto& t : tokens) {
        flags |= modifierFlagForKey(t);
        auto c = keyNameToMacCode(t);
        if (!c) return {false, "", "Unknown macOS key: " + t};
        codes.push_back(*c);
    }

    if (action == "down" || action == "press") {
        for (CGKeyCode c : codes) {
            CGEventRef d = CGEventCreateKeyboardEvent(nullptr, c, true);
            CGEventSetFlags(d, flags);
            CGEventPost(kCGHIDEventTap, d);
            CFRelease(d);
        }
    }
    if (action == "up" || action == "press") {
        for (auto it = codes.rbegin(); it != codes.rend(); ++it) {
            CGEventRef u = CGEventCreateKeyboardEvent(nullptr, *it, false);
            CGEventSetFlags(u, flags);
            CGEventPost(kCGHIDEventTap, u);
            CFRelease(u);
        }
    }
    return {true, "Key " + action + ": " + keys, ""};
}

std::optional<std::string> MacInputDriver::getClipboard(std::string& error_out) {
    auto out = runCapture("pbpaste");
    if (!out) error_out = "pbpaste failed.";
    return out;
}

ActionResult MacInputDriver::setClipboard(const std::string& text) {
    return runWithStdin("pbcopy", text)
        ? ActionResult{true, "Clipboard updated via pbcopy", ""}
        : ActionResult{false, "", "pbcopy failed."};
}

} // namespace pc::mac_os
