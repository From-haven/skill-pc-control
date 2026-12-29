#include "platform/linux/linux_wm.h"
#include "platform/linux/linux_exec.h"

#include <cmath>
#include <nlohmann/json.hpp>
#include <regex>
#include <set>
#include <sstream>

using json = nlohmann::json;

namespace pc::linux_os {

namespace {

bool hyprDispatch(const std::vector<std::string>& variants, std::string& err_out) {
    for (const auto& v : variants) {
        auto out = runCapture("hyprctl dispatch " + v, 4000);
        if (!out) {
            err_out = "hyprctl dispatch failed";
            continue;
        }
        if (toLower(*out).find("error") != std::string::npos) {
            err_out = *out;
            continue;
        }
        return true;
    }
    return false;
}

std::optional<int64_t> swayFocusChainWindow(const json& tree) {
    const json* node = &tree;
    std::set<int64_t> seen;
    while (node && node->is_object()) {
        std::string type = node->value("type", "");
        if (node->value("pid", 0) > 0 && (type == "con" || type == "floating_con")) {
            return node->value("id", static_cast<int64_t>(0));
        }
        if (!node->contains("focus") || !(*node)["focus"].is_array() || (*node)["focus"].empty()) {
            return std::nullopt;
        }
        int64_t nxt = (*node)["focus"][0].get<int64_t>();
        if (seen.count(nxt)) return std::nullopt;
        seen.insert(nxt);

        const json* found = nullptr;
        for (const char* key : {"nodes", "floating_nodes"}) {
            if (node->contains(key) && (*node)[key].is_array()) {
                for (const auto& child : (*node)[key]) {
                    if (child.is_object() && child.value("id", static_cast<int64_t>(-1)) == nxt) {
                        found = &child;
                        break;
                    }
                }
            }
            if (found) break;
        }
        node = found;
    }
    return std::nullopt;
}

bool sameWindow(const WindowInfo& a, const WindowInfo& b) {
    if (a.pid > 0 && a.pid == b.pid) {
        std::string t1 = toLower(a.title);
        std::string t2 = toLower(b.title);
        if (t1 == t2 || (!t1.empty() && t2.find(t1) != std::string::npos) ||
            (!t2.empty() && t1.find(t2) != std::string::npos)) {
            return true;
        }
    }
    return false;
}

} // namespace

LinuxWindowManager::LinuxWindowManager() {
    if (haveProgram("hyprctl") && !envOr("HYPRLAND_INSTANCE_SIGNATURE").empty()) {
        mode_ = Mode::Hypr;
    } else if (haveProgram("swaymsg") && !envOr("SWAYSOCK").empty()) {
        mode_ = Mode::Sway;
    } else if (envOr("XDG_SESSION_TYPE") == "x11" && !envOr("DISPLAY").empty() &&
               (haveProgram("wmctrl") || haveProgram("xdotool"))) {
        mode_ = Mode::X11;
    } else {
        mode_ = Mode::HybridAtspi;
    }
}

void LinuxWindowManager::setAtspiHooks(AtspiWindowProvider list_fn, AtspiFocusFn focus_fn) {
    atspi_list_  = std::move(list_fn);
    atspi_focus_ = std::move(focus_fn);
}

std::string LinuxWindowManager::backendName() const {
    switch (mode_) {
        case Mode::Hypr:        return "hypr";
        case Mode::Sway:        return "sway";
        case Mode::X11:         return "x11";
        case Mode::HybridAtspi:
            return (!envOr("DISPLAY").empty() && (haveProgram("wmctrl") || haveProgram("xdotool")))
                       ? "x11+atspi"
                       : "atspi";
    }
    return "unknown";
}

std::vector<WindowInfo> LinuxWindowManager::listHypr() {
    std::vector<WindowInfo> out;
    auto clients_raw = runCapture("hyprctl clients -j", 4000);
    if (!clients_raw) return out;

    std::string active_addr;
    if (auto act_raw = runCapture("hyprctl activewindow -j", 3000)) {
        try {
            active_addr = json::parse(*act_raw).value("address", "");
        } catch (...) {}
    }

    try {
        auto arr = json::parse(*clients_raw);
        if (!arr.is_array()) return out;
        for (const auto& c : arr) {
            int ws_id = c.contains("workspace") ? c["workspace"].value("id", 0) : 0;
            if (ws_id < 0 && !c.value("mapped", false)) continue;
            WindowInfo w;
            w.id           = c.value("address", "");
            w.app_class    = c.value("class", "");
            w.title        = c.value("title", "");
            w.pid          = c.value("pid", 0);
            w.focused      = (!active_addr.empty() && w.id == active_addr);
            w.origin_known = true;
            w.backend      = "hypr";
            if (c.contains("at") && c["at"].is_array() && c["at"].size() == 2) {
                w.rect.x = c["at"][0].get<int>();
                w.rect.y = c["at"][1].get<int>();
            }
            if (c.contains("size") && c["size"].is_array() && c["size"].size() == 2) {
                w.rect.w = c["size"][0].get<int>();
                w.rect.h = c["size"][1].get<int>();
            }
            out.push_back(std::move(w));
        }
    } catch (...) {}
    return out;
}

std::vector<WindowInfo> LinuxWindowManager::listSway() {
    std::vector<WindowInfo> out;
    auto tree_raw = runCapture("swaymsg -r -t get_tree", 4000);
    if (!tree_raw) return out;
    try {
        auto tree = json::parse(*tree_raw);
        auto active_id = swayFocusChainWindow(tree);

        std::function<void(const json&)> walk = [&](const json& node) {
            if (!node.is_object()) return;
            std::string type = node.value("type", "");
            if (node.value("pid", 0) > 0 && (type == "con" || type == "floating_con")) {
                const auto& r  = node.contains("rect") ? node["rect"] : json::object();
                const auto& wr = node.contains("window_rect") ? node["window_rect"] : json::object();
                bool has_wr = wr.value("width", 0) > 0 || wr.value("height", 0) > 0;
                int x = r.value("x", 0) + (has_wr ? wr.value("x", 0) : 0);
                int y = r.value("y", 0) + (has_wr ? wr.value("y", 0) : 0);
                int w = has_wr ? wr.value("width", 0) : r.value("width", 0);
                int h = has_wr ? wr.value("height", 0) : r.value("height", 0);
                std::string app_cls = node.value("app_id", "");
                if (app_cls.empty() && node.contains("window_properties") && node["window_properties"].is_object()) {
                    app_cls = node["window_properties"].value("class", "");
                }
                int64_t con_id = node.value("id", static_cast<int64_t>(0));
                WindowInfo info;
                info.id           = std::to_string(con_id);
                info.app_class    = app_cls;
                info.title        = node.value("name", "");
                info.pid          = node.value("pid", 0);
                info.rect         = Rect{x, y, w, h};
                info.focused      = node.value("focused", false) || (active_id && *active_id == con_id);
                info.origin_known = true;
                info.backend      = "sway";
                out.push_back(std::move(info));
            }
            for (const char* key : {"nodes", "floating_nodes"}) {
                if (node.contains(key) && node[key].is_array()) {
                    for (const auto& ch : node[key]) walk(ch);
                }
            }
        };
        walk(tree);
    } catch (...) {}
    return out;
}

std::vector<WindowInfo> LinuxWindowManager::listX11() {
    std::vector<WindowInfo> out;
    if (envOr("DISPLAY").empty()) return out;

    std::string active_wid_str;
    if (haveProgram("xdotool")) {
        if (auto a = runCapture("xdotool getactivewindow", 2000)) {
            std::stringstream ss(*a);
            ss >> active_wid_str;
        }
    }
    long long active_wid = -1;
    if (!active_wid_str.empty()) {
        try { active_wid = std::stoll(active_wid_str, nullptr, 0); } catch (...) {}
    }

    if (haveProgram("wmctrl")) {
        if (auto raw = runCapture("wmctrl -l -G -p -x", 3000)) {
            static const std::regex re(
                R"(^(0x[0-9a-fA-F]+)\s+(-?\d+)\s+(\d+)\s+(-?\d+)\s+(-?\d+)\s+(\d+)\s+(\d+)\s+(\S+)\s+(\S+)\s*(.*)$)");
            std::istringstream iss(*raw);
            std::string line;
            while (std::getline(iss, line)) {
                std::smatch m;
                if (!std::regex_match(line, m, re)) continue;
                WindowInfo w;
                w.id = m[1].str();
                w.pid = std::stoi(m[3].str());
                w.rect = Rect{std::stoi(m[4].str()), std::stoi(m[5].str()),
                              std::stoi(m[6].str()), std::stoi(m[7].str())};
                std::string klass = m[8].str();
                auto dot = klass.rfind('.');
                w.app_class    = (dot != std::string::npos) ? klass.substr(dot + 1) : klass;
                w.title        = m[10].str();
                w.origin_known = true;
                w.backend      = "x11";
                try {
                    long long wid_num = std::stoll(w.id, nullptr, 0);
                    w.focused = (active_wid >= 0 && wid_num == active_wid);
                } catch (...) {}
                out.push_back(std::move(w));
            }
        }
    }
    return out;
}

std::vector<WindowInfo> LinuxWindowManager::listWindows() {
    if (mode_ == Mode::Hypr) return listHypr();
    if (mode_ == Mode::Sway) return listSway();
    if (mode_ == Mode::X11)  return listX11();

    // Hybrid: X11/XWayland (has exact coords) + pure AT-SPI (native Wayland windows)
    std::vector<WindowInfo> out = listX11();
    if (atspi_list_) {
        auto at_wins = atspi_list_();
        for (auto& aw : at_wins) {
            bool dup = false;
            for (auto& xw : out) {
                if (sameWindow(xw, aw)) {
                    if (aw.focused) xw.focused = true;
                    dup = true;
                    break;
                }
            }
            if (!dup) out.push_back(std::move(aw));
        }
    }
    return out;
}

std::optional<WindowInfo> LinuxWindowManager::activeWindow() {
    auto wins = listWindows();
    // On GNOME Wayland, gnome-shell ("Main stage") often reports STATE_ACTIVE
    // alongside the actual foreground app. Prefer real application windows first.
    std::optional<WindowInfo> shell_fallback;
    for (const auto& w : wins) {
        if (!w.focused) continue;
        if (toLower(w.app_class) == "gnome-shell") {
            shell_fallback = w;
            continue;
        }
        return w;
    }
    if (shell_fallback) return shell_fallback;
    if (wins.size() == 1) return wins.front();
    return std::nullopt;
}

std::optional<WindowInfo> LinuxWindowManager::findWindow(const std::string& match) {
    if (match.empty()) return activeWindow();
    const std::string want = toLower(match);
    auto wins = listWindows();

    // Exact class/title first
    for (const auto& w : wins) {
        if (toLower(w.app_class) == want || toLower(w.title) == want) return w;
    }
    // Substring in class
    for (const auto& w : wins) {
        if (toLower(w.app_class).find(want) != std::string::npos) return w;
    }
    // Substring in title
    for (const auto& w : wins) {
        if (toLower(w.title).find(want) != std::string::npos) return w;
    }
    return std::nullopt;
}

ActionResult LinuxWindowManager::focusWindow(const std::string& match) {
    auto w = findWindow(match);
    if (!w) return {false, "", "No window matching '" + match + "' found."};
    if (w->focused) {
        return {true, "Window '" + w->app_class + "' (\"" + w->title + "\") is already focused.", ""};
    }

    if (w->backend == "hypr") {
        std::string err;
        bool ok = hyprDispatch({
            shellQuote("hl.dsp.focus({ window = \"address:" + w->id + "\" })"),
            "focuswindow " + shellQuote("address:" + w->id)
        }, err);
        return ok ? ActionResult{true, "Focused " + w->app_class + " (\"" + w->title + "\")", ""}
                  : ActionResult{false, "", err};
    }
    if (w->backend == "sway") {
        bool ok = runQuiet("swaymsg '[con_id=" + w->id + "] focus'", 3000);
        return ok ? ActionResult{true, "Focused " + w->app_class, ""}
                  : ActionResult{false, "", "swaymsg focus failed"};
    }
    if (w->backend == "x11") {
        if (haveProgram("xdotool") && runQuiet("xdotool windowactivate --sync " + shellQuote(w->id), 5000)) {
            return {true, "Focused " + w->app_class + " (\"" + w->title + "\")", ""};
        }
        if (haveProgram("wmctrl") && runQuiet("wmctrl -i -a " + shellQuote(w->id), 4000)) {
            return {true, "Focused " + w->app_class + " (\"" + w->title + "\")", ""};
        }
        return {false, "", "xdotool/wmctrl failed to focus window"};
    }
    if (w->backend == "atspi" && atspi_focus_) {
        return atspi_focus_(*w);
    }
    return {false, "", "Unsupported window backend for focus: " + w->backend};
}

ActionResult LinuxWindowManager::closeWindow(const std::string& match) {
    auto w = findWindow(match);
    if (!w) return {false, "", "No window matching '" + match + "' found."};

    if (w->backend == "hypr") {
        std::string err;
        bool ok = hyprDispatch({
            shellQuote("hl.dsp.window.close({ window = \"address:" + w->id + "\" })"),
            "closewindow " + shellQuote("address:" + w->id)
        }, err);
        return ok ? ActionResult{true, "Closed " + w->app_class, ""} : ActionResult{false, "", err};
    }
    if (w->backend == "sway") {
        bool ok = runQuiet("swaymsg '[con_id=" + w->id + "] kill'", 3000);
        return ok ? ActionResult{true, "Closed " + w->app_class, ""}
                  : ActionResult{false, "", "swaymsg kill failed"};
    }
    if (w->backend == "x11") {
        if (haveProgram("wmctrl") && runQuiet("wmctrl -i -c " + shellQuote(w->id), 3000)) {
            return {true, "Closed " + w->app_class, ""};
        }
        if (haveProgram("xdotool") && runQuiet("xdotool windowclose " + shellQuote(w->id), 3000)) {
            return {true, "Closed " + w->app_class, ""};
        }
        return {false, "", "wmctrl/xdotool failed to close window"};
    }
    return {false, "", "Cannot close pure AT-SPI window directly on GNOME Wayland; focus it and send alt+f4 or ctrl+q."};
}

ActionResult LinuxWindowManager::moveResizeWindow(const std::string& match,
                                                  std::optional<int> x, std::optional<int> y,
                                                  std::optional<int> w_opt, std::optional<int> h_opt) {
    auto win = findWindow(match);
    if (!win) return {false, "", "No window matching '" + match + "' found."};

    if (win->backend == "x11") {
        if (haveProgram("wmctrl")) {
            int gx = x.value_or(-1), gy = y.value_or(-1);
            int gw = w_opt.value_or(-1), gh = h_opt.value_or(-1);
            std::string spec = "0," + std::to_string(gx) + "," + std::to_string(gy) + "," +
                               std::to_string(gw) + "," + std::to_string(gh);
            if (runQuiet("wmctrl -i -r " + shellQuote(win->id) + " -e " + spec, 3000)) {
                return {true, "Moved/resized " + win->app_class, ""};
            }
        }
        if (haveProgram("xdotool")) {
            bool ok = true;
            if (x && y) {
                ok = ok && runQuiet("xdotool windowmove " + shellQuote(win->id) + " " +
                                    std::to_string(*x) + " " + std::to_string(*y), 3000);
            }
            if (w_opt && h_opt) {
                ok = ok && runQuiet("xdotool windowsize " + shellQuote(win->id) + " " +
                                    std::to_string(*w_opt) + " " + std::to_string(*h_opt), 3000);
            }
            if (ok) return {true, "Moved/resized " + win->app_class, ""};
        }
        return {false, "", "Failed to move/resize X11 window."};
    }
    if (win->backend == "hypr") {
        std::string err;
        bool ok = true;
        if (x && y) {
            ok = ok && hyprDispatch({
                "movewindowpixel exact " + std::to_string(*x) + " " + std::to_string(*y) + ",address:" + win->id
            }, err);
        }
        if (w_opt && h_opt) {
            ok = ok && hyprDispatch({
                "resizewindowpixel exact " + std::to_string(*w_opt) + " " + std::to_string(*h_opt) + ",address:" + win->id
            }, err);
        }
        return ok ? ActionResult{true, "Moved/resized " + win->app_class, ""} : ActionResult{false, "", err};
    }
    return {false, "", "move/resize is not supported on backend '" + win->backend + "' (Wayland security restriction)."};
}

ActionResult LinuxWindowManager::setWindowState(const std::string& match, const std::string& state) {
    auto win = findWindow(match);
    if (!win) return {false, "", "No window matching '" + match + "' found."};

    if (win->backend == "x11") {
        if (state == "maximize" && haveProgram("wmctrl")) {
            if (runQuiet("wmctrl -i -r " + shellQuote(win->id) + " -b add,maximized_vert,maximized_horz", 3000)) {
                return {true, "Maximized " + win->app_class, ""};
            }
        } else if (state == "restore" && haveProgram("wmctrl")) {
            if (runQuiet("wmctrl -i -r " + shellQuote(win->id) + " -b remove,maximized_vert,maximized_horz", 3000)) {
                return {true, "Restored " + win->app_class, ""};
            }
        } else if (state == "minimize" && haveProgram("xdotool")) {
            if (runQuiet("xdotool windowminimize " + shellQuote(win->id), 3000)) {
                return {true, "Minimized " + win->app_class, ""};
            }
        }
    } else if (win->backend == "hypr") {
        std::string err;
        if (state == "maximize") {
            bool ok = hyprDispatch({"fullscreen 1"}, err);
            return ok ? ActionResult{true, "Maximized " + win->app_class, ""} : ActionResult{false, "", err};
        }
    }
    return {false, "", "Window state '" + state + "' is not supported on backend '" + win->backend + "'."};
}

ActionResult LinuxWindowManager::launchApp(const std::string& command) {
    if (command.empty()) return {false, "", "Empty command."};
    if (!launchDetached(command)) {
        return {false, "", "Failed to spawn detached process: " + command};
    }
    return {true, "Launched detached app: " + command, ""};
}

std::vector<MonitorInfo> LinuxWindowManager::monitorsHypr() {
    std::vector<MonitorInfo> out;
    auto raw = runCapture("hyprctl monitors -j", 3000);
    if (!raw) return out;
    try {
        for (const auto& m : json::parse(*raw)) {
            if (m.value("disabled", false)) continue;
            MonitorInfo mi;
            mi.name       = m.value("name", "");
            mi.physical_w = m.value("width", 0);
            mi.physical_h = m.value("height", 0);
            mi.scale      = m.value("scale", 1.0);
            if (mi.scale <= 0.0) mi.scale = 1.0;
            mi.logical_w  = static_cast<int>(std::lround(mi.physical_w / mi.scale));
            mi.logical_h  = static_cast<int>(std::lround(mi.physical_h / mi.scale));
            mi.x          = m.value("x", 0);
            mi.y          = m.value("y", 0);
            mi.focused    = m.value("focused", false);
            out.push_back(std::move(mi));
        }
    } catch (...) {}
    return out;
}

std::vector<MonitorInfo> LinuxWindowManager::monitorsSway() {
    std::vector<MonitorInfo> out;
    auto raw = runCapture("swaymsg -r -t get_outputs", 3000);
    if (!raw) return out;
    try {
        for (const auto& o : json::parse(*raw)) {
            if (!o.value("active", false)) continue;
            const auto& r = o.contains("rect") ? o["rect"] : json::object();
            const auto& mode = o.contains("current_mode") ? o["current_mode"] : json::object();
            MonitorInfo mi;
            mi.name       = o.value("name", "");
            mi.scale      = o.value("scale", 1.0);
            mi.logical_w  = r.value("width", 0);
            mi.logical_h  = r.value("height", 0);
            mi.physical_w = mode.value("width", static_cast<int>(std::lround(mi.logical_w * mi.scale)));
            mi.physical_h = mode.value("height", static_cast<int>(std::lround(mi.logical_h * mi.scale)));
            mi.x          = r.value("x", 0);
            mi.y          = r.value("y", 0);
            mi.focused    = o.value("focused", false);
            out.push_back(std::move(mi));
        }
    } catch (...) {}
    return out;
}

std::vector<MonitorInfo> LinuxWindowManager::monitorsX11() {
    std::vector<MonitorInfo> out;
    if (haveProgram("xdotool") && !envOr("DISPLAY").empty()) {
        if (auto raw = runCapture("xdotool getdisplaygeometry", 2000)) {
            std::istringstream iss(*raw);
            int w = 0, h = 0;
            if ((iss >> w >> h) && w > 0 && h > 0) {
                out.push_back(MonitorInfo{"X11", w, h, w, h, 0, 0, 1.0, true});
            }
        }
    }
    return out;
}

std::vector<MonitorInfo> LinuxWindowManager::monitorsGnomeDbus() {
    // Query GNOME Mutter DisplayConfig via gdbus if available, fallback to xrandr/xdotool
    if (haveProgram("xrandr") && !envOr("DISPLAY").empty()) {
        if (auto raw = runCapture("xrandr --current", 2000)) {
            static const std::regex re(R"((\S+)\s+connected\s+(primary\s+)?(\d+)x(\d+)\+(\d+)\+(\d+))");
            std::vector<MonitorInfo> out;
            std::istringstream iss(*raw);
            std::string line;
            while (std::getline(iss, line)) {
                std::smatch m;
                if (std::regex_search(line, m, re)) {
                    int w = std::stoi(m[3].str());
                    int h = std::stoi(m[4].str());
                    out.push_back(MonitorInfo{
                        m[1].str(), w, h, w, h,
                        std::stoi(m[5].str()), std::stoi(m[6].str()),
                        1.0, !m[2].str().empty()
                    });
                }
            }
            if (!out.empty()) return out;
        }
    }
    return monitorsX11();
}

std::vector<MonitorInfo> LinuxWindowManager::monitors() {
    if (mode_ == Mode::Hypr) {
        auto m = monitorsHypr();
        if (!m.empty()) return m;
    }
    if (mode_ == Mode::Sway) {
        auto m = monitorsSway();
        if (!m.empty()) return m;
    }
    auto m = monitorsGnomeDbus();
    if (!m.empty()) return m;
    return monitorsX11();
}

std::optional<MonitorInfo> LinuxWindowManager::primaryMonitor() {
    auto mons = monitors();
    for (const auto& m : mons) {
        if (m.focused) return m;
    }
    if (!mons.empty()) return mons.front();
    return std::nullopt;
}

} // namespace pc::linux_os
