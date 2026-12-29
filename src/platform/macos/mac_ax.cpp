#include "platform/macos/mac_ax.h"

#include <algorithm>
#include <format>
#include <functional>
#include <set>
#include <sstream>

namespace pc::mac_os {
namespace {

constexpr int kMaxNodes    = 15000;
constexpr int kMaxElements = 150;
constexpr int kMaxDepth    = 25;

std::string axStringAttr(AXUIElementRef el, CFStringRef attr) {
    CFTypeRef val = nullptr;
    if (AXUIElementCopyAttributeValue(el, attr, &val) != kAXErrorSuccess || !val) return "";
    std::string out;
    if (CFGetTypeID(val) == CFStringGetTypeID()) out = cfStrToStd(static_cast<CFStringRef>(val));
    CFRelease(val);
    return out;
}

std::optional<Rect> axRect(AXUIElementRef el) {
    CFTypeRef pv = nullptr, sv = nullptr;
    if (AXUIElementCopyAttributeValue(el, kAXPositionAttribute, &pv) != kAXErrorSuccess || !pv) return std::nullopt;
    if (AXUIElementCopyAttributeValue(el, kAXSizeAttribute, &sv) != kAXErrorSuccess || !sv) {
        CFRelease(pv);
        return std::nullopt;
    }
    CGPoint pt{};
    CGSize sz{};
    bool ok = AXValueGetValue(static_cast<AXValueRef>(pv), kAXValueCGPointType, &pt) &&
              AXValueGetValue(static_cast<AXValueRef>(sv), kAXValueCGSizeType, &sz);
    CFRelease(pv);
    CFRelease(sv);
    if (!ok || sz.width <= 0 || sz.height <= 0) return std::nullopt;
    return Rect{static_cast<int>(pt.x), static_cast<int>(pt.y),
                static_cast<int>(sz.width), static_cast<int>(sz.height)};
}

std::string mapAxRole(const std::string& ax) {
    if (ax == "AXButton")         return "push button";
    if (ax == "AXCheckBox")       return "check box";
    if (ax == "AXRadioButton")    return "radio button";
    if (ax == "AXTextField")      return "entry";
    if (ax == "AXTextArea")       return "text";
    if (ax == "AXComboBox" || ax == "AXPopUpButton") return "combo box";
    if (ax == "AXLink")           return "link";
    if (ax == "AXMenuItem")       return "menu item";
    if (ax == "AXTab")            return "page tab";
    if (ax == "AXSlider")         return "slider";
    if (ax == "AXStaticText")     return "label";
    return ax;
}

bool isInterestingAxRole(const std::string& ax) {
    return ax == "AXButton" || ax == "AXCheckBox" || ax == "AXRadioButton" ||
           ax == "AXTextField" || ax == "AXTextArea" || ax == "AXComboBox" ||
           ax == "AXPopUpButton" || ax == "AXLink" || ax == "AXMenuItem" ||
           ax == "AXTab" || ax == "AXSlider";
}

bool isInputAxRole(const std::string& ax) {
    return ax == "AXTextField" || ax == "AXTextArea" || ax == "AXComboBox";
}

AXUIElementRef locateAxRoot(MacWindowManager* wm, const std::string& window_match, WindowInfo& resolved) {
    auto w = window_match.empty() ? wm->activeWindow() : wm->findWindow(window_match);
    if (!w) return nullptr;
    resolved = *w;
    AXUIElementRef app = AXUIElementCreateApplication(w->pid);
    if (!app) return nullptr;

    CFTypeRef wins = nullptr;
    AXUIElementRef target = nullptr;
    if (AXUIElementCopyAttributeValue(app, kAXWindowsAttribute, &wins) == kAXErrorSuccess && wins) {
        if (CFGetTypeID(wins) == CFArrayGetTypeID() && CFArrayGetCount(static_cast<CFArrayRef>(wins)) > 0) {
            target = static_cast<AXUIElementRef>(const_cast<void*>(CFArrayGetValueAtIndex(static_cast<CFArrayRef>(wins), 0)));
            CFRetain(target);
        }
        CFRelease(wins);
    }
    CFRelease(app);
    return target;
}

AXUIElementRef locateByPath(AXUIElementRef root, const std::string& path) {
    if (!root || path.empty()) return nullptr;
    CFRetain(root);
    AXUIElementRef cur = root;
    std::stringstream ss(path);
    std::string seg;
    while (std::getline(ss, seg, '/')) {
        if (seg.empty()) continue;
        int idx = 0;
        try { idx = std::stoi(seg); } catch (...) { CFRelease(cur); return nullptr; }
        CFTypeRef ch = nullptr;
        if (AXUIElementCopyAttributeValue(cur, kAXChildrenAttribute, &ch) != kAXErrorSuccess || !ch) {
            CFRelease(cur); return nullptr;
        }
        AXUIElementRef next = nullptr;
        if (CFGetTypeID(ch) == CFArrayGetTypeID()) {
            CFArrayRef arr = static_cast<CFArrayRef>(ch);
            if (idx >= 0 && idx < CFArrayGetCount(arr)) {
                next = static_cast<AXUIElementRef>(const_cast<void*>(CFArrayGetValueAtIndex(arr, idx)));
                CFRetain(next);
            }
        }
        CFRelease(ch);
        CFRelease(cur);
        if (!next) return nullptr;
        cur = next;
    }
    return cur;
}

} // namespace

MacAxTree::MacAxTree(MacWindowManager* wm) : wm_(wm) {}

UiSnapshot MacAxTree::refresh(const std::string& window_match) {
    prev_names_.clear();
    for (const auto& e : last_.elements) if (!e.name.empty()) prev_names_.push_back(e.name);
    prev_texts_.clear();
    for (const auto& t : last_.texts) prev_texts_.push_back(t.text);

    last_ = UiSnapshot{};
    if (!AXIsProcessTrusted()) {
        last_.error = "macOS Accessibility permission not granted. Enable in System Settings -> Privacy & Security -> Accessibility.";
        return last_;
    }

    WindowInfo resolved;
    AXUIElementRef root = locateAxRoot(wm_, window_match, resolved);
    if (!root) {
        last_.error = "Target macOS window not found.";
        return last_;
    }

    last_.window    = resolved;
    last_.backend   = "macos-ax";
    last_.coords_ok = true;

    int visited = 0;
    std::function<void(AXUIElementRef, int, const std::string&)> walk =
        [&](AXUIElementRef node, int depth, const std::string& path) {
            if (!node || depth > kMaxDepth || visited >= kMaxNodes) return;
            ++visited;

            std::string ax_role = axStringAttr(node, kAXRoleAttribute);
            std::string name    = axStringAttr(node, kAXTitleAttribute);
            if (name.empty()) name = axStringAttr(node, kAXDescriptionAttribute);
            std::string role = mapAxRole(ax_role);

            if (isInterestingAxRole(ax_role) && static_cast<int>(last_.elements.size()) < kMaxElements) {
                UiElement el;
                el.role     = role;
                el.name     = name;
                el.label    = name.empty() ? ("(unnamed) [" + role + "]") : name;
                el.path     = path;
                el.is_input = isInputAxRole(ax_role);
                if (el.is_input) el.value = axStringAttr(node, kAXValueAttribute);
                if (auto rc = axRect(node)) {
                    el.has_coords = true;
                    el.bbox = *rc;
                    el.cx = rc->x + rc->w / 2;
                    el.cy = rc->y + rc->h / 2;
                }
                last_.elements.push_back(std::move(el));
            } else if (ax_role == "AXStaticText" && last_.texts.size() < 120) {
                std::string val = axStringAttr(node, kAXValueAttribute);
                if (val.empty()) val = name;
                if (!val.empty()) last_.texts.push_back(UiTextItem{"label", val});
            }

            CFTypeRef ch = nullptr;
            if (AXUIElementCopyAttributeValue(node, kAXChildrenAttribute, &ch) == kAXErrorSuccess && ch) {
                if (CFGetTypeID(ch) == CFArrayGetTypeID()) {
                    CFArrayRef arr = static_cast<CFArrayRef>(ch);
                    CFIndex n = CFArrayGetCount(arr);
                    for (CFIndex i = 0; i < n && visited < kMaxNodes; ++i) {
                        auto c = static_cast<AXUIElementRef>(const_cast<void*>(CFArrayGetValueAtIndex(arr, i)));
                        std::string cp = path.empty() ? std::to_string(i) : (path + "/" + std::to_string(i));
                        walk(c, depth + 1, cp);
                    }
                }
                CFRelease(ch);
            }
        };

    walk(root, 0, "");
    CFRelease(root);

    if (last_.window.app_class != id_space_window_) {
        stable_ids_.clear();
        next_stable_id_ = 1;
        id_space_window_ = last_.window.app_class;
    }
    std::unordered_map<std::string, int> occ;
    for (auto& e : last_.elements) {
        std::string key = e.role + "|" + e.name + "|#" + std::to_string(occ[e.role + "|" + e.name]++);
        auto it = stable_ids_.find(key);
        if (it == stable_ids_.end()) it = stable_ids_.emplace(key, next_stable_id_++).first;
        e.id = it->second;
    }
    last_.ok = true;
    return last_;
}

std::optional<UiElement> MacAxTree::byId(int id) const {
    for (const auto& e : last_.elements) if (e.id == id) return e;
    return std::nullopt;
}

std::optional<UiElement> MacAxTree::byName(const std::string& name,
                                           const std::vector<std::string>& preferred_roles,
                                           std::vector<std::string>* ambiguous_out) const {
    const std::string want = toLower(name);
    if (want.empty()) return std::nullopt;
    std::vector<const UiElement*> hits;
    for (const auto& e : last_.elements) if (toLower(e.name) == want) hits.push_back(&e);
    if (hits.empty()) {
        for (const auto& e : last_.elements) if (toLower(e.name).find(want) != std::string::npos) hits.push_back(&e);
    }
    if (hits.size() == 1) return *hits.front();
    if (!hits.empty() && !preferred_roles.empty()) {
        std::vector<const UiElement*> narrow;
        for (auto* e : hits) {
            if (std::find(preferred_roles.begin(), preferred_roles.end(), e->role) != preferred_roles.end())
                narrow.push_back(e);
        }
        if (narrow.size() == 1) return *narrow.front();
    }
    if (hits.size() > 1 && ambiguous_out) {
        for (size_t i = 0; i < hits.size() && i < 8; ++i)
            ambiguous_out->push_back("id=" + std::to_string(hits[i]->id) + " \"" + hits[i]->label + "\"");
    }
    return std::nullopt;
}

std::optional<std::string> MacAxTree::readText(const std::string& window_match) {
    auto s = refresh(window_match);
    return s.ok ? std::optional<std::string>(renderState()) : std::nullopt;
}

bool MacAxTree::grabFocus(const UiElement& el, const std::string& window_match) {
    WindowInfo resolved;
    AXUIElementRef root = locateAxRoot(wm_, window_match, resolved);
    if (!root) return false;
    AXUIElementRef node = locateByPath(root, el.path);
    CFRelease(root);
    if (!node) return false;
    bool ok = (AXUIElementSetAttributeValue(node, kAXFocusedAttribute, kCFBooleanTrue) == kAXErrorSuccess);
    CFRelease(node);
    return ok;
}

ActionResult MacAxTree::clickElement(const UiElement& el, const std::string& window_match) {
    WindowInfo resolved;
    AXUIElementRef root = locateAxRoot(wm_, window_match, resolved);
    if (!root) return {false, "", "Window not found."};
    AXUIElementRef node = locateByPath(root, el.path);
    CFRelease(root);
    if (!node) return {false, "", "Element not found in AX tree."};
    bool ok = (AXUIElementPerformAction(node, kAXPressAction) == kAXErrorSuccess);
    CFRelease(node);
    return ok ? ActionResult{true, "Triggered AXPress on " + el.label, ""}
              : ActionResult{false, "", "AXPress failed."};
}

ActionResult MacAxTree::setText(const UiElement& el, const std::string& text,
                                bool clear, const std::string& window_match) {
    WindowInfo resolved;
    AXUIElementRef root = locateAxRoot(wm_, window_match, resolved);
    if (!root) return {false, "", "Window not found."};
    AXUIElementRef node = locateByPath(root, el.path);
    CFRelease(root);
    if (!node) return {false, "", "Element not found in AX tree."};

    std::string final_text = clear ? text : (axStringAttr(node, kAXValueAttribute) + text);
    CFStringRef val = CFStringCreateWithCString(kCFAllocatorDefault, final_text.c_str(), kCFStringEncodingUTF8);
    bool ok = (AXUIElementSetAttributeValue(node, kAXValueAttribute, val) == kAXErrorSuccess);
    CFRelease(val);
    CFRelease(node);
    return ok ? ActionResult{true, "Set AXValue on " + el.label, ""}
              : ActionResult{false, "", "AXValue set failed."};
}

std::string MacAxTree::renderList(bool diff_only) const {
    if (!last_.ok) return "[UI Tree Error] " + last_.error;
    std::set<std::string> prev(prev_names_.begin(), prev_names_.end());
    std::ostringstream oss;
    oss << "[UI Elements — window=\"" << last_.window.app_class << "\" title=\""
        << last_.window.title << "\" focused=" << (last_.window.focused ? "true" : "false")
        << " coords=true]\n";
    for (const auto& e : last_.elements) {
        if (diff_only && !prev.empty() && !e.name.empty() && prev.count(e.name)) continue;
        oss << std::format("  id={:<3} role=\"{}\" name=\"{}\"", e.id, e.role, e.label);
        if (e.is_input) oss << (e.value.empty() ? " [empty]" : (" [value=\"" + e.value + "\"]"));
        if (e.has_coords) oss << " @(" << e.cx << "," << e.cy << ")";
        oss << "\n";
    }
    return oss.str();
}

std::string MacAxTree::renderState() const {
    if (!last_.ok) return "";
    std::ostringstream oss;
    oss << "[Window Title] " << last_.window.title << "\n";
    for (const auto& t : last_.texts) oss << "  [" << t.role << "] " << t.text << "\n";
    return oss.str();
}

std::string MacAxTree::renderChanges() const {
    if (!last_.ok || (prev_names_.empty() && prev_texts_.empty())) return "";
    std::vector<std::string> now_t;
    for (const auto& t : last_.texts) now_t.push_back(t.text);
    return (now_t != prev_texts_) ? "[Diff] UI text changed.\n" : "[Diff] No text change detected.\n";
}

std::string MacAxTree::diagnose() {
    return AXIsProcessTrusted()
        ? "macOS AXUIElement Accessibility active (native in-process)"
        : "macOS Accessibility NOT GRANTED (System Settings -> Privacy & Security -> Accessibility)";
}

} // namespace pc::mac_os
