#include "platform/linux/atspi_tree.h"
#include "platform/linux/linux_exec.h"

#include <atspi/atspi.h>
#include <dbus/dbus.h>
#include <glib.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <functional>
#include <set>
#include <sstream>
#include <unordered_set>

namespace pc::linux_os {
namespace {

constexpr int kMaxNodesVisited = 30000;
constexpr int kMaxElements     = 150;
constexpr int kMaxDepth        = 30;
constexpr int kMaxTextItems    = 120;

// RAII wrapper for GObject* (AtspiAccessible*, AtspiStateSet*, etc.)
template <typename T>
struct GObjPtr {
    T* ptr = nullptr;
    GObjPtr() = default;
    explicit GObjPtr(T* p) : ptr(p) {}
    ~GObjPtr() { if (ptr) g_object_unref(ptr); }
    GObjPtr(const GObjPtr&) = delete;
    GObjPtr& operator=(const GObjPtr&) = delete;
    GObjPtr(GObjPtr&& o) noexcept : ptr(o.ptr) { o.ptr = nullptr; }
    GObjPtr& operator=(GObjPtr&& o) noexcept {
        if (this != &o) {
            if (ptr) g_object_unref(ptr);
            ptr = o.ptr;
            o.ptr = nullptr;
        }
        return *this;
    }
    T* get() const { return ptr; }
    explicit operator bool() const { return ptr != nullptr; }
};

std::string takeGStr(gchar* s) {
    if (!s) return "";
    std::string out(s);
    g_free(s);
    return out;
}

void clearErr(GError*& err) {
    if (err) {
        g_error_free(err);
        err = nullptr;
    }
}

bool isFrameRole(AtspiRole r) {
    return r == ATSPI_ROLE_FRAME || r == ATSPI_ROLE_WINDOW ||
           r == ATSPI_ROLE_DIALOG || r == ATSPI_ROLE_ALERT;
}

bool isInterestingRole(AtspiRole r) {
    switch (r) {
        case ATSPI_ROLE_PUSH_BUTTON:
        case ATSPI_ROLE_TOGGLE_BUTTON:
        case ATSPI_ROLE_CHECK_BOX:
        case ATSPI_ROLE_RADIO_BUTTON:
        case ATSPI_ROLE_MENU_ITEM:
        case ATSPI_ROLE_ENTRY:
        case ATSPI_ROLE_LINK:
        case ATSPI_ROLE_COMBO_BOX:
        case ATSPI_ROLE_LIST_ITEM:
        case ATSPI_ROLE_PAGE_TAB:
        case ATSPI_ROLE_SLIDER:
        case ATSPI_ROLE_ICON:
        case ATSPI_ROLE_TABLE_CELL:
        case ATSPI_ROLE_PASSWORD_TEXT:
        case ATSPI_ROLE_MENU:
        case ATSPI_ROLE_SPIN_BUTTON:
        case ATSPI_ROLE_TEXT:
            return true;
        default:
            return false;
    }
}

bool isInputRole(AtspiRole r) {
    switch (r) {
        case ATSPI_ROLE_ENTRY:
        case ATSPI_ROLE_PASSWORD_TEXT:
        case ATSPI_ROLE_COMBO_BOX:
        case ATSPI_ROLE_TEXT:
        case ATSPI_ROLE_SPIN_BUTTON:
            return true;
        default:
            return false;
    }
}

bool isTextRole(AtspiRole r) {
    switch (r) {
        case ATSPI_ROLE_LABEL:
        case ATSPI_ROLE_TEXT:
        case ATSPI_ROLE_ENTRY:
        case ATSPI_ROLE_STATIC:
        case ATSPI_ROLE_HEADING:
        case ATSPI_ROLE_PARAGRAPH:
        case ATSPI_ROLE_PASSWORD_TEXT:
            return true;
        default:
            return false;
    }
}

std::string disambiguateLabel(const std::string& name, const std::string& role) {
    std::string key = name;
    size_t a = key.find_first_not_of(" \t\r\n");
    size_t b = key.find_last_not_of(" \t\r\n");
    if (a == std::string::npos) return "(unnamed) [" + role + "]";
    key = key.substr(a, b - a + 1);

    static const std::unordered_map<std::string, std::string> kSymbols = {
        {"×", "multiply"}, {"*", "multiply"},
        {"÷", "divide"},   {"/", "divide"},
        {"−", "minus"},    {"-", "minus"}, {"–", "minus"},
        {"+", "plus"},     {"=", "equals"},
        {"%", "percent"},  {"x", "variable x (NOT multiply)"},
        {"X", "variable X (NOT multiply)"},
        {"√", "square root"}, {"^", "power"},
        {"C", "clear all"}, {"±", "plus/minus"},
    };
    auto it = kSymbols.find(key);
    if (it != kSymbols.end()) {
        return name + " (" + it->second + ")";
    }
    return name;
}

std::string readNodeText(AtspiAccessible* node) {
    GError* err = nullptr;
    GObjPtr<AtspiText> txt(atspi_accessible_get_text_iface(node));
    if (!txt) return "";
    gint len = atspi_text_get_character_count(txt.get(), &err);
    clearErr(err);
    if (len <= 0) return "";
    if (len > 4000) len = 4000;
    std::string val = takeGStr(atspi_text_get_text(txt.get(), 0, len, &err));
    clearErr(err);
    return val;
}

bool hasState(AtspiAccessible* node, AtspiStateType st) {
    GObjPtr<AtspiStateSet> ss(atspi_accessible_get_state_set(node));
    if (!ss) return false;
    return atspi_state_set_contains(ss.get(), st) != FALSE;
}

bool rectInsideWindow(const Rect& el, const Rect& win) {
    if (!win.valid() || !el.valid()) return false;
    int cx = el.x + el.w / 2;
    int cy = el.y + el.h / 2;
    return cx >= win.x - 10 && cx <= win.x + win.w + 10 &&
           cy >= win.y - 10 && cy <= win.y + win.h + 10;
}

// Resolve element bounding box using both DESKTOP_COORDS and WINDOW_COORDS + wm.rect
std::optional<Rect> resolveElementRect(AtspiAccessible* node, const WindowInfo& win) {
    if (!win.origin_known || !win.rect.valid()) return std::nullopt;
    GObjPtr<AtspiComponent> comp(atspi_accessible_get_component_iface(node));
    if (!comp) return std::nullopt;

    GError* err = nullptr;
    AtspiRect* d_rect = atspi_component_get_extents(comp.get(), ATSPI_COORD_TYPE_SCREEN, &err);
    clearErr(err);
    Rect desktop_cand;
    if (d_rect) {
        desktop_cand = Rect{d_rect->x, d_rect->y, d_rect->width, d_rect->height};
        g_free(d_rect);
    }

    AtspiRect* w_rect = atspi_component_get_extents(comp.get(), ATSPI_COORD_TYPE_WINDOW, &err);
    clearErr(err);
    Rect win_cand;
    if (w_rect) {
        win_cand = Rect{win.rect.x + w_rect->x, win.rect.y + w_rect->y,
                        w_rect->width, w_rect->height};
        g_free(w_rect);
    }

    if (desktop_cand.valid() && rectInsideWindow(desktop_cand, win.rect)) {
        return desktop_cand;
    }
    if (win_cand.valid() && rectInsideWindow(win_cand, win.rect)) {
        return win_cand;
    }
    return std::nullopt;
}

// Find matching AT-SPI frame node for a WindowInfo (or active window)
GObjPtr<AtspiAccessible> findAtspiFrame(const std::optional<WindowInfo>& target_win,
                                        const std::string& window_match,
                                        WindowInfo& resolved_out) {
    GObjPtr<AtspiAccessible> desktop(atspi_get_desktop(0));
    if (!desktop) return {};

    GError* err = nullptr;
    gint app_count = atspi_accessible_get_child_count(desktop.get(), &err);
    clearErr(err);

    const std::string want = toLower(window_match);
    GObjPtr<AtspiAccessible> best;
    int best_score = -1;

    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);

    for (gint i = 0; i < app_count; ++i) {
        if (best && std::chrono::steady_clock::now() > deadline) break;
        GObjPtr<AtspiAccessible> app(atspi_accessible_get_child_at_index(desktop.get(), i, &err));
        clearErr(err);
        if (!app) continue;

        std::string app_name = takeGStr(atspi_accessible_get_name(app.get(), &err));
        clearErr(err);
        int pid = static_cast<int>(atspi_accessible_get_process_id(app.get(), &err));
        clearErr(err);

        gint f_count = atspi_accessible_get_child_count(app.get(), &err);
        clearErr(err);
        for (gint j = 0; j < f_count; ++j) {
            GObjPtr<AtspiAccessible> frame(atspi_accessible_get_child_at_index(app.get(), j, &err));
            clearErr(err);
            if (!frame) continue;

            AtspiRole r = atspi_accessible_get_role(frame.get(), &err);
            clearErr(err);
            if (!isFrameRole(r)) continue;
            if (!hasState(frame.get(), ATSPI_STATE_SHOWING)) continue;

            std::string title = takeGStr(atspi_accessible_get_name(frame.get(), &err));
            clearErr(err);
            bool active = hasState(frame.get(), ATSPI_STATE_ACTIVE);

            int score = 0;
            if (target_win) {
                if (target_win->pid > 0 && pid == target_win->pid) score += 100;
                if (!target_win->title.empty() && toLower(title) == toLower(target_win->title)) score += 60;
                else if (!target_win->title.empty() &&
                         toLower(title).find(toLower(target_win->title)) != std::string::npos) score += 30;
                if (!target_win->app_class.empty() &&
                    toLower(app_name).find(toLower(target_win->app_class)) != std::string::npos) score += 20;
            } else if (!want.empty()) {
                if (toLower(app_name) == want || toLower(title) == want) score += 100;
                else if (toLower(app_name).find(want) != std::string::npos) score += 60;
                else if (toLower(title).find(want) != std::string::npos) score += 40;
            } else {
                if (active) score += 100;
                else score += 1;
            }

            if (score > best_score && (want.empty() || score >= 40 || target_win)) {
                best_score = score;
                resolved_out.app_class = app_name;
                resolved_out.title     = title;
                resolved_out.pid       = pid;
                resolved_out.focused   = active;
                if (target_win) {
                    resolved_out.rect         = target_win->rect;
                    resolved_out.origin_known = target_win->origin_known;
                    resolved_out.backend      = target_win->backend;
                    resolved_out.id           = target_win->id;
                } else {
                    resolved_out.backend = "atspi";
                    resolved_out.id      = std::to_string(i) + "/" + std::to_string(j);
                }
                best = std::move(frame);
            }
        }
    }
    return best;
}

// Re-locate an AtspiAccessible node by tree path ("0/2/1") with name/role fallback
GObjPtr<AtspiAccessible> locateNodeInFrame(AtspiAccessible* frame, const UiElement& el) {
    GError* err = nullptr;

    // 1. Direct path traversal (O(depth), < 1ms)
    if (!el.path.empty()) {
        AtspiAccessible* cur = frame;
        g_object_ref(cur);
        GObjPtr<AtspiAccessible> holder(cur);

        std::stringstream ss(el.path);
        std::string seg;
        bool ok = true;
        while (std::getline(ss, seg, '/')) {
            if (seg.empty()) continue;
            int idx = 0;
            try { idx = std::stoi(seg); } catch (...) { ok = false; break; }
            GObjPtr<AtspiAccessible> next(atspi_accessible_get_child_at_index(holder.get(), idx, &err));
            clearErr(err);
            if (!next) { ok = false; break; }
            holder = std::move(next);
        }
        if (ok && holder) {
            std::string nm = takeGStr(atspi_accessible_get_name(holder.get(), &err));
            clearErr(err);
            std::string rl = takeGStr(atspi_accessible_get_role_name(holder.get(), &err));
            clearErr(err);
            if ((el.name.empty() || nm == el.name) && (el.role.empty() || rl == el.role)) {
                return holder;
            }
        }
    }

    // 2. Fallback DFS by name + role
    int visited = 0;
    GObjPtr<AtspiAccessible> found;
    std::function<void(AtspiAccessible*, int)> dfs = [&](AtspiAccessible* node, int depth) {
        if (!node || found || depth > kMaxDepth || visited >= kMaxNodesVisited) return;
        ++visited;
        std::string nm = takeGStr(atspi_accessible_get_name(node, &err));
        clearErr(err);
        std::string rl = takeGStr(atspi_accessible_get_role_name(node, &err));
        clearErr(err);
        if (nm == el.name && (el.role.empty() || rl == el.role)) {
            g_object_ref(node);
            found = GObjPtr<AtspiAccessible>(node);
            return;
        }
        gint cnt = atspi_accessible_get_child_count(node, &err);
        clearErr(err);
        for (gint i = 0; i < cnt && !found && visited < kMaxNodesVisited; ++i) {
            GObjPtr<AtspiAccessible> ch(atspi_accessible_get_child_at_index(node, i, &err));
            clearErr(err);
            if (ch) dfs(ch.get(), depth + 1);
        }
    };
    dfs(frame, 0);
    return found;
}

} // namespace

LinuxAtspiTree::LinuxAtspiTree(IWindowManager* wm) : wm_(wm) {
    // IMPORTANT: Do NOT call atspi_init() eagerly in the constructor!
    // Opening an AT-SPI D-Bus connection while idle causes at-spi-bus-launcher's
    // dbus-daemon to queue UI accessibility signals for this process even when no
    // GUI tool is ever invoked. We initialize lazily in ensureInit() and actively
    // pump/drain D-Bus + GLib events in pumpEvents().
}

LinuxAtspiTree::~LinuxAtspiTree() {
    if (initialized_) {
        pumpEvents();
    }
}

bool LinuxAtspiTree::ensureInit() {
    if (initialized_) return available_;
    initialized_ = true;
    int rc = atspi_init();
    if (rc == 0 || rc == 1) {
        available_ = true;
        // Prevent any hung 3rd-party app from stalling AT-SPI queries
        atspi_set_timeout(400, 1500);
        // Disable client-side event caching so apps don't flood our D-Bus queue
        GObjPtr<AtspiAccessible> desktop(atspi_get_desktop(0));
        if (desktop) {
            atspi_accessible_set_cache_mask(desktop.get(), ATSPI_CACHE_NONE);
        }
        pumpEvents();
    }
    return available_;
}

void LinuxAtspiTree::pumpEvents() {
    if (!initialized_ || !available_) return;

    // 1. Drain GLib's default main context (processes libatspi callbacks)
    int glib_iters = 0;
    while (glib_iters < 256 && g_main_context_iteration(nullptr, FALSE)) {
        ++glib_iters;
    }

    // 2. Directly read & dispatch any queued incoming messages on the AT-SPI D-Bus
    //    connection so dbus-daemon's per-client queue stays at 0 bytes permanently.
    DBusConnection* bus = atspi_get_a11y_bus();
    if (bus && dbus_connection_get_is_connected(bus)) {
        dbus_connection_read_write(bus, 0);
        int dispatches = 0;
        while (dispatches < 512 &&
               dbus_connection_dispatch(bus) == DBUS_DISPATCH_DATA_REMAINS) {
            ++dispatches;
        }
    }
}

std::string LinuxAtspiTree::stableKey(const std::string& role, const std::string& name,
                                      int occurrence, int bx, int by) {
    if (!name.empty()) {
        return role + "|" + name + "|#" + std::to_string(occurrence);
    }
    if (bx != 0 || by != 0) {
        return role + "|@" + std::to_string(bx / 20) + "," + std::to_string(by / 20) +
               "|#" + std::to_string(occurrence);
    }
    return role + "|#" + std::to_string(occurrence);
}

std::vector<WindowInfo> LinuxAtspiTree::listAtspiWindows() {
    std::vector<WindowInfo> out;
    if (!ensureInit()) return out;
    pumpEvents();

    GObjPtr<AtspiAccessible> desktop(atspi_get_desktop(0));
    if (!desktop) return out;

    GError* err = nullptr;
    gint app_count = atspi_accessible_get_child_count(desktop.get(), &err);
    clearErr(err);
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(6);

    for (gint i = 0; i < app_count; ++i) {
        if (!out.empty() && std::chrono::steady_clock::now() > deadline) break;
        GObjPtr<AtspiAccessible> app(atspi_accessible_get_child_at_index(desktop.get(), i, &err));
        clearErr(err);
        if (!app) continue;

        std::string app_name = takeGStr(atspi_accessible_get_name(app.get(), &err));
        clearErr(err);
        int pid = static_cast<int>(atspi_accessible_get_process_id(app.get(), &err));
        clearErr(err);

        gint f_count = atspi_accessible_get_child_count(app.get(), &err);
        clearErr(err);
        for (gint j = 0; j < f_count; ++j) {
            GObjPtr<AtspiAccessible> frame(atspi_accessible_get_child_at_index(app.get(), j, &err));
            clearErr(err);
            if (!frame) continue;
            AtspiRole r = atspi_accessible_get_role(frame.get(), &err);
            clearErr(err);
            if (!isFrameRole(r)) continue;
            if (!hasState(frame.get(), ATSPI_STATE_SHOWING)) continue;

            WindowInfo w;
            w.id           = std::to_string(i) + "/" + std::to_string(j);
            w.app_class    = app_name;
            w.title        = takeGStr(atspi_accessible_get_name(frame.get(), &err));
            clearErr(err);
            w.pid          = pid;
            w.focused      = hasState(frame.get(), ATSPI_STATE_ACTIVE);
            w.origin_known = false;
            w.backend      = "atspi";
            out.push_back(std::move(w));
        }
    }
    return out;
}

ActionResult LinuxAtspiTree::focusAtspiWindow(const WindowInfo& win) {
    if (!ensureInit()) return {false, "", "AT-SPI not available"};
    pumpEvents();
    WindowInfo resolved;
    auto frame = findAtspiFrame(win, win.app_class, resolved);
    if (!frame) return {false, "", "AT-SPI frame not found for " + win.app_class};

    GObjPtr<AtspiComponent> comp(atspi_accessible_get_component_iface(frame.get()));
    if (!comp) return {false, "", "AT-SPI frame has no Component interface"};
    GError* err = nullptr;
    gboolean ok = atspi_component_grab_focus(comp.get(), &err);
    clearErr(err);
    return ok ? ActionResult{true, "Focused AT-SPI window " + resolved.app_class, ""}
              : ActionResult{false, "", "AT-SPI grabFocus returned false"};
}

UiSnapshot LinuxAtspiTree::refresh(const std::string& window_match) {
    prev_names_.clear();
    for (const auto& e : last_.elements) {
        if (!e.name.empty()) prev_names_.push_back(e.name);
    }
    prev_texts_.clear();
    for (const auto& t : last_.texts) {
        prev_texts_.push_back(t.text);
    }

    last_ = UiSnapshot{};
    if (!ensureInit()) {
        last_.error = "AT-SPI not initialized. Ensure at-spi2-core is running and "
                      "gsettings set org.gnome.desktop.interface toolkit-accessibility true.";
        return last_;
    }
    pumpEvents();

    std::optional<WindowInfo> target_win;
    if (wm_) {
        target_win = window_match.empty() ? wm_->activeWindow() : wm_->findWindow(window_match);
    }

    WindowInfo resolved;
    auto frame = findAtspiFrame(target_win, window_match, resolved);
    if (!frame) {
        last_.error = window_match.empty()
            ? "Could not locate active window in AT-SPI."
            : ("No AT-SPI window matching '" + window_match + "' found.");
        return last_;
    }

    last_.window    = resolved;
    last_.backend   = resolved.backend.empty() ? "atspi" : resolved.backend;
    last_.coords_ok = resolved.origin_known;

    GError* err = nullptr;
    int visited = 0;
    std::set<std::string> dedup_coords;

    std::function<void(AtspiAccessible*, int, const std::string&)> walk =
        [&](AtspiAccessible* node, int depth, const std::string& path) {
            if (!node || depth > kMaxDepth || visited >= kMaxNodesVisited) return;
            ++visited;

            if (!hasState(node, ATSPI_STATE_SHOWING)) return;

            AtspiRole r = atspi_accessible_get_role(node, &err);
            clearErr(err);
            std::string role_name = takeGStr(atspi_accessible_get_role_name(node, &err));
            clearErr(err);
            std::string name = takeGStr(atspi_accessible_get_name(node, &err));
            clearErr(err);

            if (isInterestingRole(r) && static_cast<int>(last_.elements.size()) < kMaxElements) {
                auto rect = resolveElementRect(node, resolved);
                bool duplicate = false;
                if (rect) {
                    // Deduplicate GTK4 button + toggle_button overlapping identically
                    std::string ck = std::to_string(rect->x / 4) + "," + std::to_string(rect->y / 4) +
                                     "," + std::to_string(rect->w / 4) + "," + std::to_string(rect->h / 4) +
                                     "|" + name;
                    if (!dedup_coords.insert(ck).second) duplicate = true;
                }

                if (!duplicate && (!name.empty() || isInputRole(r) || rect.has_value())) {
                    UiElement el;
                    el.role     = role_name;
                    el.name     = name;
                    el.label    = disambiguateLabel(name, role_name);
                    el.path     = path;
                    el.enabled  = hasState(node, ATSPI_STATE_SENSITIVE);
                    el.is_input = isInputRole(r);
                    if (el.is_input) {
                        el.value = readNodeText(node);
                    }
                    if (rect) {
                        el.has_coords = true;
                        el.bbox       = *rect;
                        el.cx         = rect->x + rect->w / 2;
                        el.cy         = rect->y + rect->h / 2;
                    }
                    last_.elements.push_back(std::move(el));
                }
            }

            if (isTextRole(r) && static_cast<int>(last_.texts.size()) < kMaxTextItems) {
                std::string txt = readNodeText(node);
                if (txt.empty()) txt = name;
                size_t a = txt.find_first_not_of(" \t\r\n");
                if (a != std::string::npos) {
                    size_t b = txt.find_last_not_of(" \t\r\n");
                    txt = txt.substr(a, b - a + 1);
                    if (!txt.empty()) {
                        if (txt.size() > 300) txt = txt.substr(0, 300) + "...";
                        last_.texts.push_back(UiTextItem{role_name, std::move(txt)});
                    }
                }
            }

            gint cnt = atspi_accessible_get_child_count(node, &err);
            clearErr(err);
            for (gint i = 0; i < cnt && visited < kMaxNodesVisited; ++i) {
                GObjPtr<AtspiAccessible> ch(atspi_accessible_get_child_at_index(node, i, &err));
                clearErr(err);
                if (ch) {
                    std::string child_path = path.empty() ? std::to_string(i)
                                                          : (path + "/" + std::to_string(i));
                    walk(ch.get(), depth + 1, child_path);
                }
            }
        };

    walk(frame.get(), 0, "");

    // Assign stable per-window IDs
    if (last_.window.app_class != id_space_window_) {
        stable_ids_.clear();
        next_stable_id_ = 1;
        id_space_window_ = last_.window.app_class;
    }
    std::unordered_map<std::string, int> occ_map;
    for (auto& e : last_.elements) {
        std::string base = e.role + "|" + e.name;
        int occ = occ_map[base]++;
        std::string key = stableKey(e.role, e.name, occ, e.bbox.x, e.bbox.y);
        auto it = stable_ids_.find(key);
        if (it == stable_ids_.end()) {
            it = stable_ids_.emplace(key, next_stable_id_++).first;
        }
        e.id = it->second;
    }

    last_.ok = true;
    return last_;
}

std::optional<UiElement> LinuxAtspiTree::byId(int id) const {
    for (const auto& e : last_.elements) {
        if (e.id == id) return e;
    }
    return std::nullopt;
}

std::optional<UiElement> LinuxAtspiTree::byName(const std::string& name,
                                                const std::vector<std::string>& preferred_roles,
                                                std::vector<std::string>* ambiguous_out) const {
    const std::string want = toLower(name);
    if (want.empty()) return std::nullopt;

    auto starts_with = [](const std::string& hay, const std::string& pre) {
        return hay.size() >= pre.size() && hay.compare(0, pre.size(), pre) == 0;
    };
    auto whole_word = [](const std::string& hay, const std::string& w) {
        for (size_t pos = hay.find(w); pos != std::string::npos; pos = hay.find(w, pos + 1)) {
            bool left_ok  = (pos == 0) || !std::isalnum(static_cast<unsigned char>(hay[pos - 1]));
            size_t end    = pos + w.size();
            bool right_ok = (end >= hay.size()) || !std::isalnum(static_cast<unsigned char>(hay[end]));
            if (left_ok && right_ok) return true;
        }
        return false;
    };

    using Pred = std::function<bool(const std::string&)>;
    struct Tier { Pred pred; bool match_label; };
    const std::vector<Tier> tiers = {
        {[&](const std::string& n) { return n == want; }, true},
        {[&](const std::string& n) { return starts_with(n, want); }, true},
        {[&](const std::string& n) { return whole_word(n, want); }, false},
        {[&](const std::string& n) { return n.find(want) != std::string::npos; }, false},
    };

    auto is_pref = [&](const UiElement* e) {
        return std::find(preferred_roles.begin(), preferred_roles.end(), e->role) != preferred_roles.end();
    };

    std::vector<const UiElement*> last_multi;
    for (const auto& tier : tiers) {
        std::vector<const UiElement*> hits;
        for (const auto& e : last_.elements) {
            if (!e.name.empty() && tier.pred(toLower(e.name))) {
                hits.push_back(&e);
            } else if (tier.match_label && !e.label.empty() && e.label != e.name &&
                       tier.pred(toLower(e.label))) {
                hits.push_back(&e);
            }
        }
        if (hits.empty()) continue;

        if (!preferred_roles.empty()) {
            std::vector<const UiElement*> narrowed;
            for (const auto* e : hits) {
                if (is_pref(e)) narrowed.push_back(e);
            }
            if (narrowed.size() == 1) return *narrowed.front();
            if (!narrowed.empty()) hits = narrowed;
        }

        if (hits.size() == 1) return *hits.front();
        if (last_multi.empty()) last_multi = hits;
    }

    if (!last_multi.empty() && ambiguous_out) {
        for (size_t i = 0; i < last_multi.size() && i < 8; ++i) {
            std::string lbl = last_multi[i]->label;
            if (lbl.size() > 60) lbl = lbl.substr(0, 60) + "...";
            ambiguous_out->push_back("id=" + std::to_string(last_multi[i]->id) + " \"" + lbl + "\" [" + last_multi[i]->role + "]");
        }
    }
    return std::nullopt;
}

std::optional<std::string> LinuxAtspiTree::readText(const std::string& window_match) {
    auto snap = refresh(window_match);
    if (!snap.ok) return std::nullopt;
    return renderState();
}

bool LinuxAtspiTree::grabFocus(const UiElement& el, const std::string& window_match) {
    if (!ensureInit()) return false;
    pumpEvents();
    std::optional<WindowInfo> target_win;
    if (wm_) target_win = window_match.empty() ? wm_->activeWindow() : wm_->findWindow(window_match);
    WindowInfo resolved;
    auto frame = findAtspiFrame(target_win, window_match, resolved);
    if (!frame) return false;

    auto node = locateNodeInFrame(frame.get(), el);
    if (!node) return false;
    GObjPtr<AtspiComponent> comp(atspi_accessible_get_component_iface(node.get()));
    if (!comp) return false;
    GError* err = nullptr;
    gboolean ok = atspi_component_grab_focus(comp.get(), &err);
    clearErr(err);
    return ok != FALSE;
}

ActionResult LinuxAtspiTree::clickElement(const UiElement& el, const std::string& window_match) {
    if (!ensureInit()) return {false, "", "AT-SPI not available"};
    pumpEvents();
    std::optional<WindowInfo> target_win;
    if (wm_) target_win = window_match.empty() ? wm_->activeWindow() : wm_->findWindow(window_match);
    WindowInfo resolved;
    auto frame = findAtspiFrame(target_win, window_match, resolved);
    if (!frame) return {false, "", "Target window not found in AT-SPI"};

    auto node = locateNodeInFrame(frame.get(), el);
    if (!node) return {false, "", "Element not found in AT-SPI tree: " + el.label};

    GObjPtr<AtspiAction> act(atspi_accessible_get_action_iface(node.get()));
    if (!act) return {false, "", "Element has no AT-SPI Action interface"};

    GError* err = nullptr;
    gint n = atspi_action_get_n_actions(act.get(), &err);
    clearErr(err);
    if (n <= 0) return {false, "", "Element exposes 0 AT-SPI actions"};

    // Prefer click / press / activate / toggle action if present
    gint chosen = 0;
    for (gint i = 0; i < n; ++i) {
        std::string aname = toLower(takeGStr(atspi_action_get_action_name(act.get(), i, &err)));
        clearErr(err);
        if (aname == "click" || aname == "press" || aname == "activate" || aname == "jump") {
            chosen = i;
            break;
        }
    }
    gboolean ok = atspi_action_do_action(act.get(), chosen, &err);
    std::string emsg = err ? err->message : "";
    clearErr(err);
    return ok ? ActionResult{true, "Triggered AT-SPI action on " + el.label, ""}
              : ActionResult{false, "", "AT-SPI doAction failed: " + emsg};
}

ActionResult LinuxAtspiTree::setText(const UiElement& el, const std::string& text,
                                     bool clear, const std::string& window_match) {
    if (!ensureInit()) return {false, "", "AT-SPI not available"};
    pumpEvents();
    std::optional<WindowInfo> target_win;
    if (wm_) target_win = window_match.empty() ? wm_->activeWindow() : wm_->findWindow(window_match);
    WindowInfo resolved;
    auto frame = findAtspiFrame(target_win, window_match, resolved);
    if (!frame) return {false, "", "Target window not found in AT-SPI"};

    auto node = locateNodeInFrame(frame.get(), el);
    if (!node) return {false, "", "Element not found in AT-SPI tree: " + el.label};

    GObjPtr<AtspiEditableText> ed(atspi_accessible_get_editable_text_iface(node.get()));
    if (!ed) return {false, "", "Element does not implement AT-SPI EditableText"};

    GError* err = nullptr;
    gboolean ok = FALSE;
    if (clear) {
        ok = atspi_editable_text_set_text_contents(ed.get(), text.c_str(), &err);
    } else {
        std::string existing = readNodeText(node.get());
        std::string combined = existing + text;
        ok = atspi_editable_text_set_text_contents(ed.get(), combined.c_str(), &err);
    }
    std::string emsg = err ? err->message : "";
    clearErr(err);
    return ok ? ActionResult{true, "Set text via AT-SPI on " + el.label, ""}
              : ActionResult{false, "", "AT-SPI setText failed: " + emsg};
}

std::string LinuxAtspiTree::renderList(bool diff_only) const {
    if (!last_.ok) return "[UI Tree Error] " + last_.error;
    if (last_.elements.empty()) {
        return "[UI Tree] Window \"" + last_.window.app_class +
               "\" exposes 0 interactive elements via AT-SPI (canvas/custom UI or still loading).";
    }

    std::set<std::string> prev_set(prev_names_.begin(), prev_names_.end());
    std::ostringstream oss;
    oss << "[UI Elements — window=\"" << last_.window.app_class << "\" title=\""
        << last_.window.title << "\" focused=" << (last_.window.focused ? "true" : "false")
        << " coords=" << (last_.coords_ok ? "true" : "false") << "]\n";

    int shown = 0;
    for (const auto& e : last_.elements) {
        if (diff_only && !prev_set.empty() && !e.name.empty() && prev_set.count(e.name)) {
            continue;
        }
        oss << std::format("  id={:<3} role=\"{}\" name=\"{}\"", e.id, e.role, e.label);
        if (e.is_input) {
            if (e.value.empty()) {
                oss << " [empty]";
            } else {
                std::string v = e.value.size() > 80 ? (e.value.substr(0, 80) + "...") : e.value;
                oss << " [value=\"" << v << "\"]";
            }
        }
        if (e.has_coords) {
            oss << " @(" << e.cx << "," << e.cy << ")";
        }
        oss << "\n";
        ++shown;
    }
    if (diff_only && shown == 0) {
        oss << "  (no new elements compared to previous observation)\n";
    }
    return oss.str();
}

std::string LinuxAtspiTree::renderState() const {
    if (!last_.ok) return "";
    std::ostringstream oss;
    oss << "[Window Title] " << last_.window.title << "\n";
    if (last_.texts.empty()) {
        oss << "[UI Text] (no text nodes exposed via AT-SPI)\n";
        return oss.str();
    }
    oss << "[UI Text (Ground Truth)]\n";
    for (const auto& t : last_.texts) {
        oss << "  [" << t.role << "] " << t.text << "\n";
    }
    return oss.str();
}

std::string LinuxAtspiTree::renderChanges() const {
    if (!last_.ok || (prev_names_.empty() && prev_texts_.empty())) return "";

    std::vector<std::string> now_texts;
    now_texts.reserve(last_.texts.size());
    for (const auto& t : last_.texts) now_texts.push_back(t.text);
    bool text_changed = (now_texts != prev_texts_);

    std::set<std::string> before(prev_names_.begin(), prev_names_.end());
    std::set<std::string> after;
    for (const auto& e : last_.elements) {
        if (!e.name.empty()) after.insert(e.name);
    }

    std::vector<std::string> appeared, vanished;
    for (const auto& n : after)  if (!before.count(n)) appeared.push_back(n);
    for (const auto& n : before) if (!after.count(n))  vanished.push_back(n);

    if (appeared.empty() && vanished.empty()) {
        return text_changed
            ? "[Diff] Screen text changed (see UI Text above).\n"
            : "[Diff] No UI elements or text changed since last observation.\n";
    }

    std::ostringstream oss;
    oss << "[Diff since last observation]\n";
    auto dump = [&](const char* lbl, const std::vector<std::string>& v) {
        if (v.empty()) return;
        oss << "  " << lbl << ": ";
        for (size_t i = 0; i < v.size() && i < 12; ++i) {
            if (i) oss << ", ";
            oss << '"' << v[i] << '"';
        }
        if (v.size() > 12) oss << ", ... (+" << (v.size() - 12) << " more)";
        oss << "\n";
    };
    dump("Appeared", appeared);
    dump("Vanished", vanished);
    return oss.str();
}

std::string LinuxAtspiTree::diagnose() {
    if (!ensureInit()) return "AT-SPI init failed (install at-spi2-core and enable toolkit-accessibility).";
    auto wins = listAtspiWindows();
    pumpEvents();
    return "AT-SPI active (libatspi-2 native, lazy-init + drained D-Bus queue), visible frames=" + std::to_string(wins.size());
}

} // namespace pc::linux_os
