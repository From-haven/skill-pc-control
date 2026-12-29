#include "platform/windows/win_wm.h"

#include <algorithm>
#include <cctype>
#include <shellapi.h>
#include <sstream>

namespace pc::win_os {

std::string wideToUtf8(const std::wstring& ws) {
    if (ws.empty()) return "";
    int len = WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return "";
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), out.data(), len, nullptr, nullptr);
    return out;
}

std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) return L"";
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

std::string toLower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

namespace {

struct EnumCtx {
    HWND fg = nullptr;
    std::vector<WindowInfo>* out = nullptr;
};

BOOL CALLBACK enumWindowsProc(HWND hwnd, LPARAM lparam) {
    auto* ctx = reinterpret_cast<EnumCtx*>(lparam);
    if (!IsWindowVisible(hwnd)) return TRUE;

    int title_len = GetWindowTextLengthW(hwnd);
    if (title_len <= 0) return TRUE;

    std::wstring title_w(static_cast<size_t>(title_len) + 1, L'\0');
    GetWindowTextW(hwnd, title_w.data(), title_len + 1);
    title_w.resize(static_cast<size_t>(title_len));

    wchar_t cls_buf[256]{};
    int cls_len = GetClassNameW(hwnd, cls_buf, 255);
    std::wstring cls_w(cls_buf, cls_len > 0 ? static_cast<size_t>(cls_len) : 0);

    RECT rc{};
    GetWindowRect(hwnd, &rc);
    if (rc.right - rc.left <= 0 || rc.bottom - rc.top <= 0) return TRUE;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);

    WindowInfo w;
    w.id           = std::to_string(reinterpret_cast<uintptr_t>(hwnd));
    w.app_class    = wideToUtf8(cls_w);
    w.title        = wideToUtf8(title_w);
    w.pid          = static_cast<int>(pid);
    w.rect         = Rect{rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top};
    w.focused      = (hwnd == ctx->fg);
    w.origin_known = true;
    w.backend      = "win32";
    ctx->out->push_back(std::move(w));
    return TRUE;
}

BOOL CALLBACK enumMonitorsProc(HMONITOR hmon, HDC, LPRECT, LPARAM lparam) {
    auto* out = reinterpret_cast<std::vector<MonitorInfo>*>(lparam);
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(hmon, &mi)) return TRUE;

    MonitorInfo info;
    info.name       = wideToUtf8(mi.szDevice);
    info.x          = mi.rcMonitor.left;
    info.y          = mi.rcMonitor.top;
    info.logical_w  = mi.rcMonitor.right - mi.rcMonitor.left;
    info.logical_h  = mi.rcMonitor.bottom - mi.rcMonitor.top;
    info.physical_w = info.logical_w;
    info.physical_h = info.logical_h;
    info.scale      = 1.0;
    info.focused    = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
    out->push_back(std::move(info));
    return TRUE;
}

} // namespace

std::vector<WindowInfo> WinWindowManager::listWindows() {
    std::vector<WindowInfo> out;
    EnumCtx ctx{GetForegroundWindow(), &out};
    EnumWindows(enumWindowsProc, reinterpret_cast<LPARAM>(&ctx));
    return out;
}

std::optional<WindowInfo> WinWindowManager::activeWindow() {
    auto wins = listWindows();
    for (const auto& w : wins) {
        if (w.focused) return w;
    }
    return wins.empty() ? std::nullopt : std::optional<WindowInfo>(wins.front());
}

std::optional<WindowInfo> WinWindowManager::findWindow(const std::string& match) {
    if (match.empty()) return activeWindow();
    const std::string want = toLower(match);
    auto wins = listWindows();
    for (const auto& w : wins) {
        if (toLower(w.app_class) == want || toLower(w.title) == want) return w;
    }
    for (const auto& w : wins) {
        if (toLower(w.title).find(want) != std::string::npos ||
            toLower(w.app_class).find(want) != std::string::npos) return w;
    }
    return std::nullopt;
}

HWND WinWindowManager::resolveHwnd(const std::string& match) {
    if (match.empty()) return GetForegroundWindow();
    auto w = findWindow(match);
    if (!w) return nullptr;
    try {
        return reinterpret_cast<HWND>(static_cast<uintptr_t>(std::stoull(w->id)));
    } catch (...) {
        return nullptr;
    }
}

ActionResult WinWindowManager::focusWindow(const std::string& match) {
    HWND hwnd = resolveHwnd(match);
    if (!hwnd) return {false, "", "No window matching '" + match + "' found."};
    if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);

    DWORD cur_tid = GetCurrentThreadId();
    DWORD fg_tid  = GetWindowThreadProcessId(GetForegroundWindow(), nullptr);
    if (fg_tid != cur_tid) AttachThreadInput(cur_tid, fg_tid, TRUE);
    BringWindowToTop(hwnd);
    SetForegroundWindow(hwnd);
    if (fg_tid != cur_tid) AttachThreadInput(cur_tid, fg_tid, FALSE);
    return {true, "Focused window matching '" + match + "'", ""};
}

ActionResult WinWindowManager::closeWindow(const std::string& match) {
    HWND hwnd = resolveHwnd(match);
    if (!hwnd) return {false, "", "No window matching '" + match + "' found."};
    PostMessageW(hwnd, WM_CLOSE, 0, 0);
    return {true, "Sent WM_CLOSE to window '" + match + "'", ""};
}

ActionResult WinWindowManager::moveResizeWindow(const std::string& match,
                                                std::optional<int> x, std::optional<int> y,
                                                std::optional<int> w_opt, std::optional<int> h_opt) {
    HWND hwnd = resolveHwnd(match);
    if (!hwnd) return {false, "", "No window matching '" + match + "' found."};
    RECT rc{};
    GetWindowRect(hwnd, &rc);
    int nx = x.value_or(rc.left);
    int ny = y.value_or(rc.top);
    int nw = w_opt.value_or(rc.right - rc.left);
    int nh = h_opt.value_or(rc.bottom - rc.top);
    if (!MoveWindow(hwnd, nx, ny, nw, nh, TRUE)) {
        return {false, "", "MoveWindow failed."};
    }
    return {true, "Moved/resized window '" + match + "'", ""};
}

ActionResult WinWindowManager::setWindowState(const std::string& match, const std::string& state) {
    HWND hwnd = resolveHwnd(match);
    if (!hwnd) return {false, "", "No window matching '" + match + "' found."};
    int cmd = SW_RESTORE;
    if (state == "maximize")      cmd = SW_MAXIMIZE;
    else if (state == "minimize") cmd = SW_MINIMIZE;
    ShowWindow(hwnd, cmd);
    return {true, "Set window state to " + state, ""};
}

ActionResult WinWindowManager::launchApp(const std::string& command) {
    if (command.empty()) return {false, "", "Empty command."};
    std::wstring cmd_w = L"cmd.exe /c start \"\" " + utf8ToWide(command);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd_w.data(), nullptr, nullptr, FALSE,
                        DETACHED_PROCESS | CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return {false, "", "CreateProcessW failed for: " + command};
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return {true, "Launched detached app: " + command, ""};
}

std::vector<MonitorInfo> WinWindowManager::monitors() {
    std::vector<MonitorInfo> out;
    EnumDisplayMonitors(nullptr, nullptr, enumMonitorsProc, reinterpret_cast<LPARAM>(&out));
    return out;
}

std::optional<MonitorInfo> WinWindowManager::primaryMonitor() {
    auto mons = monitors();
    for (const auto& m : mons) {
        if (m.focused) return m;
    }
    return mons.empty() ? std::nullopt : std::optional<MonitorInfo>(mons.front());
}

} // namespace pc::win_os
