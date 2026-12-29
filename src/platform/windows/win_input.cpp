#include "platform/windows/win_input.h"
#include "platform/windows/win_wm.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <vector>
#include <windows.h>

namespace pc::win_os {
namespace {

DWORD buttonFlag(const std::string& btn, bool down) {
    std::string b = toLower(btn);
    if (b == "right")  return down ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP;
    if (b == "middle") return down ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP;
    return down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
}

std::optional<WORD> keyNameToVk(const std::string& raw) {
    std::string k = toLower(raw);
    if (k.size() == 1) {
        char c = k[0];
        if (c >= 'a' && c <= 'z') return static_cast<WORD>('A' + (c - 'a'));
        if (c >= '0' && c <= '9') return static_cast<WORD>(c);
    }
    static const std::unordered_map<std::string, WORD> kMap = {
        {"esc", VK_ESCAPE}, {"escape", VK_ESCAPE},
        {"enter", VK_RETURN}, {"return", VK_RETURN},
        {"tab", VK_TAB}, {"backspace", VK_BACK}, {"space", VK_SPACE}, {"spacebar", VK_SPACE},
        {"ctrl", VK_CONTROL}, {"control", VK_CONTROL}, {"leftctrl", VK_LCONTROL}, {"rightctrl", VK_RCONTROL},
        {"shift", VK_SHIFT}, {"leftshift", VK_LSHIFT}, {"rightshift", VK_RSHIFT},
        {"alt", VK_MENU}, {"leftalt", VK_LMENU}, {"rightalt", VK_RMENU},
        {"super", VK_LWIN}, {"meta", VK_LWIN}, {"win", VK_LWIN}, {"cmd", VK_LWIN},
        {"up", VK_UP}, {"down", VK_DOWN}, {"left", VK_LEFT}, {"right", VK_RIGHT},
        {"home", VK_HOME}, {"end", VK_END}, {"pageup", VK_PRIOR}, {"pagedown", VK_NEXT},
        {"insert", VK_INSERT}, {"delete", VK_DELETE}, {"del", VK_DELETE},
        {"capslock", VK_CAPITAL},
        {"f1", VK_F1}, {"f2", VK_F2}, {"f3", VK_F3}, {"f4", VK_F4},
        {"f5", VK_F5}, {"f6", VK_F6}, {"f7", VK_F7}, {"f8", VK_F8},
        {"f9", VK_F9}, {"f10", VK_F10}, {"f11", VK_F11}, {"f12", VK_F12},
    };
    auto it = kMap.find(k);
    if (it != kMap.end()) return it->second;
    return std::nullopt;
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

ActionResult WinInputDriver::move(int x, int y) {
    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = std::max(1, GetSystemMetrics(SM_CXVIRTUALSCREEN) - 1);
    int vh = std::max(1, GetSystemMetrics(SM_CYVIRTUALSCREEN) - 1);

    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dx = static_cast<LONG>(std::lround(static_cast<double>(x - vx) * 65535.0 / vw));
    in.mi.dy = static_cast<LONG>(std::lround(static_cast<double>(y - vy) * 65535.0 / vh));
    in.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
    SendInput(1, &in, sizeof(INPUT));
    return {true, "Moved cursor to (" + std::to_string(x) + "," + std::to_string(y) + ")", ""};
}

ActionResult WinInputDriver::click(const std::string& button, int count,
                                   std::optional<int> x, std::optional<int> y) {
    if (x && y) move(*x, *y);
    count = std::clamp(count, 1, 3);
    DWORD down = buttonFlag(button, true);
    DWORD up   = buttonFlag(button, false);
    for (int i = 0; i < count; ++i) {
        INPUT ins[2]{};
        ins[0].type = INPUT_MOUSE; ins[0].mi.dwFlags = down;
        ins[1].type = INPUT_MOUSE; ins[1].mi.dwFlags = up;
        SendInput(2, ins, sizeof(INPUT));
        if (i + 1 < count) std::this_thread::sleep_for(std::chrono::milliseconds(40));
    }
    return {true, "Clicked " + button + " x" + std::to_string(count), ""};
}

ActionResult WinInputDriver::mouseDown(const std::string& button,
                                       std::optional<int> x, std::optional<int> y) {
    if (x && y) move(*x, *y);
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = buttonFlag(button, true);
    SendInput(1, &in, sizeof(INPUT));
    return {true, "Mouse down " + button, ""};
}

ActionResult WinInputDriver::mouseUp(const std::string& button,
                                     std::optional<int> x, std::optional<int> y) {
    if (x && y) move(*x, *y);
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = buttonFlag(button, false);
    SendInput(1, &in, sizeof(INPUT));
    return {true, "Mouse up " + button, ""};
}

ActionResult WinInputDriver::drag(int from_x, int from_y, int to_x, int to_y,
                                  const std::string& button, int steps) {
    steps = std::clamp(steps, 2, 30);
    mouseDown(button, from_x, from_y);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    for (int i = 1; i <= steps; ++i) {
        double t = static_cast<double>(i) / steps;
        move(static_cast<int>(std::lround(from_x + (to_x - from_x) * t)),
             static_cast<int>(std::lround(from_y + (to_y - from_y) * t)));
        std::this_thread::sleep_for(std::chrono::milliseconds(12));
    }
    mouseUp(button, to_x, to_y);
    return {true, "Dragged via Win32 SendInput", ""};
}

ActionResult WinInputDriver::scroll(int dx, int dy,
                                    std::optional<int> x, std::optional<int> y) {
    if (x && y) move(*x, *y);
    if (dy != 0) {
        INPUT in{};
        in.type = INPUT_MOUSE;
        in.mi.dwFlags = MOUSEEVENTF_WHEEL;
        in.mi.mouseData = static_cast<DWORD>(-dy * WHEEL_DELTA);
        SendInput(1, &in, sizeof(INPUT));
    }
    if (dx != 0) {
        INPUT in{};
        in.type = INPUT_MOUSE;
        in.mi.dwFlags = MOUSEEVENTF_HWHEEL;
        in.mi.mouseData = static_cast<DWORD>(dx * WHEEL_DELTA);
        SendInput(1, &in, sizeof(INPUT));
    }
    return {true, "Scrolled dx=" + std::to_string(dx) + " dy=" + std::to_string(dy), ""};
}

ActionResult WinInputDriver::typeText(const std::string& text, bool prefer_clipboard) {
    if (prefer_clipboard) {
        std::string err;
        auto prev = getClipboard(err);
        if (setClipboard(text).ok) {
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
            pressKey("ctrl+v", "press");
            if (prev) {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                setClipboard(*prev);
            }
            return {true, "Typed text via Win32 clipboard paste", ""};
        }
    }

    // Native KEYEVENTF_UNICODE supports full UTF-16 (Vietnamese, emoji, symbols) natively!
    std::wstring ws = utf8ToWide(text);
    std::vector<INPUT> inputs;
    inputs.reserve(ws.size() * 2);
    for (wchar_t ch : ws) {
        INPUT down{}, up{};
        down.type = INPUT_KEYBOARD;
        down.ki.wScan = static_cast<WORD>(ch);
        down.ki.dwFlags = KEYEVENTF_UNICODE;
        up = down;
        up.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
        inputs.push_back(down);
        inputs.push_back(up);
    }
    if (!inputs.empty()) {
        SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
    }
    return {true, "Typed text via Win32 KEYEVENTF_UNICODE", ""};
}

ActionResult WinInputDriver::pressKey(const std::string& keys, const std::string& action) {
    auto tokens = splitCombo(keys);
    if (tokens.empty()) return {false, "", "Empty key combo"};
    std::vector<WORD> vks;
    for (const auto& t : tokens) {
        auto vk = keyNameToVk(t);
        if (!vk) return {false, "", "Unknown Windows key: " + t};
        vks.push_back(*vk);
    }
    std::vector<INPUT> ins;
    if (action == "down" || action == "press") {
        for (WORD vk : vks) {
            INPUT in{};
            in.type = INPUT_KEYBOARD;
            in.ki.wVk = vk;
            ins.push_back(in);
        }
    }
    if (action == "up" || action == "press") {
        for (auto it = vks.rbegin(); it != vks.rend(); ++it) {
            INPUT in{};
            in.type = INPUT_KEYBOARD;
            in.ki.wVk = *it;
            in.ki.dwFlags = KEYEVENTF_KEYUP;
            ins.push_back(in);
        }
    }
    SendInput(static_cast<UINT>(ins.size()), ins.data(), sizeof(INPUT));
    return {true, "Key " + action + ": " + keys, ""};
}

std::optional<std::string> WinInputDriver::getClipboard(std::string& error_out) {
    if (!OpenClipboard(nullptr)) {
        error_out = "OpenClipboard failed.";
        return std::nullopt;
    }
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    std::optional<std::string> res;
    if (h) {
        const wchar_t* p = static_cast<const wchar_t*>(GlobalLock(h));
        if (p) {
            res = wideToUtf8(std::wstring(p));
            GlobalUnlock(h);
        }
    } else {
        res = std::string();
    }
    CloseClipboard();
    return res;
}

ActionResult WinInputDriver::setClipboard(const std::string& text) {
    std::wstring ws = utf8ToWide(text);
    if (!OpenClipboard(nullptr)) return {false, "", "OpenClipboard failed."};
    EmptyClipboard();
    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, (ws.size() + 1) * sizeof(wchar_t));
    if (!hg) { CloseClipboard(); return {false, "", "GlobalAlloc failed."}; }
    void* p = GlobalLock(hg);
    std::memcpy(p, ws.c_str(), (ws.size() + 1) * sizeof(wchar_t));
    GlobalUnlock(hg);
    SetClipboardData(CF_UNICODETEXT, hg);
    CloseClipboard();
    return {true, "Clipboard updated via Win32", ""};
}

} // namespace pc::win_os
