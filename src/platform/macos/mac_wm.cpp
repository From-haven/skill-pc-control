#include "platform/macos/mac_wm.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

namespace pc::mac_os {

std::string cfStrToStd(CFStringRef s) {
    if (!s) return "";
    CFIndex len = CFStringGetLength(s);
    CFIndex max_sz = CFStringGetMaximumSizeForEncoding(len, kCFStringEncodingUTF8) + 1;
    std::string out(static_cast<size_t>(max_sz), '\0');
    if (CFStringGetCString(s, out.data(), max_sz, kCFStringEncodingUTF8)) {
        out.resize(std::strlen(out.c_str()));
        return out;
    }
    return "";
}

std::string toLower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string shellQuote(const std::string& raw) {
    std::string out = "'";
    for (char c : raw) {
        if (c == '\'') out += "'\\''";
        else           out += c;
    }
    out += "'";
    return out;
}

std::optional<std::string> runCapture(const std::string& cmd) {
    FILE* fp = popen((cmd + " 2>/dev/null").c_str(), "r");
    if (!fp) return std::nullopt;
    std::string out;
    std::array<char, 4096> buf{};
    while (size_t n = fread(buf.data(), 1, buf.size(), fp)) {
        out.append(buf.data(), n);
    }
    int rc = pclose(fp);
    if (rc != 0) return std::nullopt;
    return out;
}

bool runWithStdin(const std::string& cmd, const std::string& data) {
    FILE* fp = popen((cmd + " >/dev/null 2>&1").c_str(), "w");
    if (!fp) return false;
    fwrite(data.data(), 1, data.size(), fp);
    return pclose(fp) == 0;
}

namespace {

pid_t frontmostPid() {
    if (auto out = runCapture(
            "osascript -e 'tell application \"System Events\" to unix id of first process whose frontmost is true'")) {
        try { return static_cast<pid_t>(std::stoi(*out)); } catch (...) {}
    }
    return 0;
}

AXUIElementRef getAxWindowForPid(pid_t pid, const std::string& title_hint) {
    AXUIElementRef app = AXUIElementCreateApplication(pid);
    if (!app) return nullptr;
    CFTypeRef val = nullptr;
    AXUIElementRef found = nullptr;
    if (AXUIElementCopyAttributeValue(app, kAXWindowsAttribute, &val) == kAXErrorSuccess && val) {
        if (CFGetTypeID(val) == CFArrayGetTypeID()) {
            CFArrayRef arr = static_cast<CFArrayRef>(val);
            CFIndex n = CFArrayGetCount(arr);
            for (CFIndex i = 0; i < n; ++i) {
                auto w = static_cast<AXUIElementRef>(const_cast<void*>(CFArrayGetValueAtIndex(arr, i)));
                if (!found) { found = w; CFRetain(found); }
                if (!title_hint.empty()) {
                    CFTypeRef t = nullptr;
                    if (AXUIElementCopyAttributeValue(w, kAXTitleAttribute, &t) == kAXErrorSuccess && t) {
                        if (CFGetTypeID(t) == CFStringGetTypeID() &&
                            toLower(cfStrToStd(static_cast<CFStringRef>(t))).find(toLower(title_hint)) != std::string::npos) {
                            CFRelease(found);
                            found = w;
                            CFRetain(found);
                            CFRelease(t);
                            break;
                        }
                        CFRelease(t);
                    }
                }
            }
        }
        CFRelease(val);
    }
    CFRelease(app);
    return found;
}

} // namespace

std::vector<WindowInfo> MacWindowManager::listWindows() {
    std::vector<WindowInfo> out;
    pid_t fg_pid = frontmostPid();

    CFArrayRef list = CGWindowListCopyWindowInfo(
        kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements,
        kCGNullWindowID);
    if (!list) return out;

    CFIndex count = CFArrayGetCount(list);
    for (CFIndex i = 0; i < count; ++i) {
        auto dict = static_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(list, i));
        if (!dict) continue;

        int layer = 0;
        if (auto n = static_cast<CFNumberRef>(CFDictionaryGetValue(dict, kCGWindowLayer))) {
            CFNumberGetValue(n, kCFNumberIntType, &layer);
        }
        if (layer != 0) continue; // normal application windows only

        auto owner = static_cast<CFStringRef>(CFDictionaryGetValue(dict, kCGWindowOwnerName));
        auto name  = static_cast<CFStringRef>(CFDictionaryGetValue(dict, kCGWindowName));
        int pid = 0, wid = 0;
        if (auto p = static_cast<CFNumberRef>(CFDictionaryGetValue(dict, kCGWindowOwnerPID))) {
            CFNumberGetValue(p, kCFNumberIntType, &pid);
        }
        if (auto idn = static_cast<CFNumberRef>(CFDictionaryGetValue(dict, kCGWindowNumber))) {
            CFNumberGetValue(idn, kCFNumberIntType, &wid);
        }

        CGRect bounds{};
        if (auto bdict = static_cast<CFDictionaryRef>(CFDictionaryGetValue(dict, kCGWindowBounds))) {
            CGRectMakeWithDictionaryRepresentation(bdict, &bounds);
        }
        if (bounds.size.width < 20 || bounds.size.height < 20) continue;

        WindowInfo w;
        w.id           = std::to_string(wid);
        w.app_class    = cfStrToStd(owner);
        w.title        = cfStrToStd(name);
        w.pid          = pid;
        w.rect         = Rect{static_cast<int>(bounds.origin.x), static_cast<int>(bounds.origin.y),
                              static_cast<int>(bounds.size.width), static_cast<int>(bounds.size.height)};
        w.focused      = (fg_pid > 0 && pid == fg_pid);
        w.origin_known = true;
        w.backend      = "macos";
        out.push_back(std::move(w));
    }
    CFRelease(list);
    return out;
}

std::optional<WindowInfo> MacWindowManager::activeWindow() {
    auto wins = listWindows();
    for (const auto& w : wins) {
        if (w.focused) return w;
    }
    return wins.empty() ? std::nullopt : std::optional<WindowInfo>(wins.front());
}

std::optional<WindowInfo> MacWindowManager::findWindow(const std::string& match) {
    if (match.empty()) return activeWindow();
    const std::string want = toLower(match);
    auto wins = listWindows();
    for (const auto& w : wins) {
        if (toLower(w.app_class) == want || toLower(w.title) == want) return w;
    }
    for (const auto& w : wins) {
        if (toLower(w.app_class).find(want) != std::string::npos ||
            toLower(w.title).find(want) != std::string::npos) return w;
    }
    return std::nullopt;
}

ActionResult MacWindowManager::focusWindow(const std::string& match) {
    auto w = findWindow(match);
    if (!w) return {false, "", "No macOS window matching '" + match + "' found."};
    std::string script = "tell application \"System Events\" to set frontmost of (first process whose unix id is " +
                         std::to_string(w->pid) + ") to true";
    if (runCapture("osascript -e " + shellQuote(script))) {
        if (auto axw = getAxWindowForPid(w->pid, w->title)) {
            AXUIElementPerformAction(axw, kAXRaiseAction);
            CFRelease(axw);
        }
        return {true, "Focused " + w->app_class, ""};
    }
    return {false, "", "osascript focus failed (grant Accessibility permission)."};
}

ActionResult MacWindowManager::closeWindow(const std::string& match) {
    auto w = findWindow(match);
    if (!w) return {false, "", "No macOS window matching '" + match + "' found."};
    if (auto axw = getAxWindowForPid(w->pid, w->title)) {
        CFTypeRef btn = nullptr;
        bool ok = false;
        if (AXUIElementCopyAttributeValue(axw, kAXCloseButtonAttribute, &btn) == kAXErrorSuccess && btn) {
            ok = (AXUIElementPerformAction(static_cast<AXUIElementRef>(btn), kAXPressAction) == kAXErrorSuccess);
            CFRelease(btn);
        }
        CFRelease(axw);
        if (ok) return {true, "Closed " + w->app_class, ""};
    }
    return {false, "", "Failed to close macOS window via Accessibility."};
}

ActionResult MacWindowManager::moveResizeWindow(const std::string& match,
                                                std::optional<int> x, std::optional<int> y,
                                                std::optional<int> w_opt, std::optional<int> h_opt) {
    auto w = findWindow(match);
    if (!w) return {false, "", "No macOS window matching '" + match + "' found."};
    auto axw = getAxWindowForPid(w->pid, w->title);
    if (!axw) return {false, "", "Could not access AX window (check Accessibility permission)."};

    if (x && y) {
        CGPoint pt{static_cast<CGFloat>(*x), static_cast<CGFloat>(*y)};
        AXValueRef val = AXValueCreate(kAXValueCGPointType, &pt);
        AXUIElementSetAttributeValue(axw, kAXPositionAttribute, val);
        CFRelease(val);
    }
    if (w_opt && h_opt) {
        CGSize sz{static_cast<CGFloat>(*w_opt), static_cast<CGFloat>(*h_opt)};
        AXValueRef val = AXValueCreate(kAXValueCGSizeType, &sz);
        AXUIElementSetAttributeValue(axw, kAXSizeAttribute, val);
        CFRelease(val);
    }
    CFRelease(axw);
    return {true, "Moved/resized " + w->app_class, ""};
}

ActionResult MacWindowManager::setWindowState(const std::string& match, const std::string& state) {
    auto w = findWindow(match);
    if (!w) return {false, "", "No macOS window matching '" + match + "' found."};
    auto axw = getAxWindowForPid(w->pid, w->title);
    if (!axw) return {false, "", "Could not access AX window."};

    if (state == "minimize") {
        AXUIElementSetAttributeValue(axw, kAXMinimizedAttribute, kCFBooleanTrue);
    } else if (state == "restore") {
        AXUIElementSetAttributeValue(axw, kAXMinimizedAttribute, kCFBooleanFalse);
    } else if (state == "maximize") {
        if (auto mon = primaryMonitor()) {
            CGPoint pt{static_cast<CGFloat>(mon->x), static_cast<CGFloat>(mon->y)};
            CGSize sz{static_cast<CGFloat>(mon->logical_w), static_cast<CGFloat>(mon->logical_h)};
            AXValueRef vp = AXValueCreate(kAXValueCGPointType, &pt);
            AXValueRef vs = AXValueCreate(kAXValueCGSizeType, &sz);
            AXUIElementSetAttributeValue(axw, kAXPositionAttribute, vp);
            AXUIElementSetAttributeValue(axw, kAXSizeAttribute, vs);
            CFRelease(vp);
            CFRelease(vs);
        }
    }
    CFRelease(axw);
    return {true, "Set window state: " + state, ""};
}

ActionResult MacWindowManager::launchApp(const std::string& command) {
    if (command.empty()) return {false, "", "Empty command."};
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        int dn = open("/dev/null", O_RDWR);
        if (dn >= 0) { dup2(dn, 0); dup2(dn, 1); dup2(dn, 2); close(dn); }
        execl("/bin/sh", "sh", "-c", command.c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }
    return pid > 0 ? ActionResult{true, "Launched: " + command, ""}
                   : ActionResult{false, "", "fork() failed"};
}

std::vector<MonitorInfo> MacWindowManager::monitors() {
    std::vector<MonitorInfo> out;
    CGDirectDisplayID displays[16];
    uint32_t count = 0;
    if (CGGetActiveDisplayList(16, displays, &count) != kCGErrorSuccess) return out;
    CGDirectDisplayID main_id = CGMainDisplayID();

    for (uint32_t i = 0; i < count; ++i) {
        CGRect b = CGDisplayBounds(displays[i]);
        MonitorInfo m;
        m.name       = "display-" + std::to_string(displays[i]);
        m.x          = static_cast<int>(b.origin.x);
        m.y          = static_cast<int>(b.origin.y);
        m.logical_w  = static_cast<int>(b.size.width);
        m.logical_h  = static_cast<int>(b.size.height);
        m.physical_w = m.logical_w;
        m.physical_h = m.logical_h;
        m.scale      = 1.0;
        if (CGDisplayModeRef mode = CGDisplayCopyDisplayMode(displays[i])) {
            m.physical_w = static_cast<int>(CGDisplayModeGetPixelWidth(mode));
            m.physical_h = static_cast<int>(CGDisplayModeGetPixelHeight(mode));
            if (m.logical_w > 0) m.scale = static_cast<double>(m.physical_w) / m.logical_w;
            CGDisplayModeRelease(mode);
        }
        m.focused = (displays[i] == main_id);
        out.push_back(std::move(m));
    }
    return out;
}

std::optional<MonitorInfo> MacWindowManager::primaryMonitor() {
    auto mons = monitors();
    for (const auto& m : mons) if (m.focused) return m;
    return mons.empty() ? std::nullopt : std::optional<MonitorInfo>(mons.front());
}

} // namespace pc::mac_os
