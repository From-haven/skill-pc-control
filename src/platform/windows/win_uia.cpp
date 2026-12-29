#include "platform/windows/win_uia.h"

#include <UIAutomation.h>
#include <algorithm>
#include <format>
#include <functional>
#include <oleauto.h>
#include <set>
#include <sstream>

namespace pc::win_os {
namespace {

constexpr int kMaxNodes    = 15000;
constexpr int kMaxElements = 150;
constexpr int kMaxDepth    = 25;

std::string bstrToUtf8(BSTR b) {
    if (!b) return "";
    std::string out = wideToUtf8(std::wstring(b, SysStringLen(b)));
    SysFreeString(b);
    return out;
}

std::string controlTypeToRole(CONTROLTYPEID ct) {
    switch (ct) {
        case UIA_ButtonControlTypeId:      return "push button";
        case UIA_CheckBoxControlTypeId:    return "check box";
        case UIA_ComboBoxControlTypeId:    return "combo box";
        case UIA_EditControlTypeId:        return "entry";
        case UIA_HyperlinkControlTypeId:   return "link";
        case UIA_ListItemControlTypeId:    return "list item";
        case UIA_MenuItemControlTypeId:    return "menu item";
        case UIA_RadioButtonControlTypeId: return "radio button";
        case UIA_SliderControlTypeId:      return "slider";
        case UIA_TabItemControlTypeId:     return "page tab";
        case UIA_TextControlTypeId:        return "label";
        case UIA_DocumentControlTypeId:    return "document web";
        default:                           return "widget";
    }
}

bool isInterestingType(CONTROLTYPEID ct) {
    switch (ct) {
        case UIA_ButtonControlTypeId:
        case UIA_CheckBoxControlTypeId:
        case UIA_ComboBoxControlTypeId:
        case UIA_EditControlTypeId:
        case UIA_HyperlinkControlTypeId:
        case UIA_ListItemControlTypeId:
        case UIA_MenuItemControlTypeId:
        case UIA_RadioButtonControlTypeId:
        case UIA_SliderControlTypeId:
        case UIA_TabItemControlTypeId:
        case UIA_DocumentControlTypeId:
            return true;
        default:
            return false;
    }
}

bool isInputType(CONTROLTYPEID ct) {
    return ct == UIA_EditControlTypeId || ct == UIA_ComboBoxControlTypeId ||
           ct == UIA_DocumentControlTypeId;
}

IUIAutomationElement* locateByPath(IUIAutomationTreeWalker* walker,
                                   IUIAutomationElement* root,
                                   const std::string& path) {
    if (!root || path.empty()) return nullptr;
    root->AddRef();
    IUIAutomationElement* cur = root;
    std::stringstream ss(path);
    std::string seg;
    while (std::getline(ss, seg, '/')) {
        if (seg.empty()) continue;
        int idx = 0;
        try { idx = std::stoi(seg); } catch (...) { cur->Release(); return nullptr; }
        IUIAutomationElement* child = nullptr;
        walker->GetFirstChildElement(cur, &child);
        for (int i = 0; i < idx && child; ++i) {
            IUIAutomationElement* nxt = nullptr;
            walker->GetNextSiblingElement(child, &nxt);
            child->Release();
            child = nxt;
        }
        cur->Release();
        if (!child) return nullptr;
        cur = child;
    }
    return cur;
}

} // namespace

WinUiaTree::WinUiaTree(WinWindowManager* wm) : wm_(wm) {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (SUCCEEDED(hr)) com_init_ = true;
    CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER,
                     __uuidof(IUIAutomation), reinterpret_cast<void**>(&uia_));
}

WinUiaTree::~WinUiaTree() {
    if (uia_) uia_->Release();
    if (com_init_) CoUninitialize();
}

UiSnapshot WinUiaTree::refresh(const std::string& window_match) {
    prev_names_.clear();
    for (const auto& e : last_.elements) if (!e.name.empty()) prev_names_.push_back(e.name);
    prev_texts_.clear();
    for (const auto& t : last_.texts) prev_texts_.push_back(t.text);

    last_ = UiSnapshot{};
    if (!uia_ || !wm_) {
        last_.error = "Windows UIAutomation not initialized.";
        return last_;
    }

    HWND hwnd = wm_->resolveHwnd(window_match);
    if (!hwnd) {
        last_.error = "Target window not found.";
        return last_;
    }
    if (auto w = window_match.empty() ? wm_->activeWindow() : wm_->findWindow(window_match)) {
        last_.window = *w;
    }
    last_.backend   = "win32-uia";
    last_.coords_ok = true;

    IUIAutomationElement* root = nullptr;
    if (FAILED(uia_->ElementFromHandle(hwnd, &root)) || !root) {
        last_.error = "ElementFromHandle failed.";
        return last_;
    }
    IUIAutomationTreeWalker* walker = nullptr;
    if (FAILED(uia_->get_ControlViewWalker(&walker)) || !walker) {
        root->Release();
        last_.error = "get_ControlViewWalker failed.";
        return last_;
    }

    int visited = 0;
    std::function<void(IUIAutomationElement*, int, const std::string&)> walk =
        [&](IUIAutomationElement* el, int depth, const std::string& path) {
            if (!el || depth > kMaxDepth || visited >= kMaxNodes) return;
            ++visited;

            BOOL offscreen = FALSE;
            el->get_CurrentIsOffscreen(&offscreen);
            if (offscreen) return;

            CONTROLTYPEID ct = 0;
            el->get_CurrentControlType(&ct);
            BSTR bname = nullptr;
            el->get_CurrentName(&bname);
            std::string name = bstrToUtf8(bname);
            std::string role = controlTypeToRole(ct);

            if (isInterestingType(ct) && static_cast<int>(last_.elements.size()) < kMaxElements) {
                RECT rc{};
                el->get_CurrentBoundingRectangle(&rc);
                UiElement item;
                item.role     = role;
                item.name     = name;
                item.label    = name.empty() ? ("(unnamed) [" + role + "]") : name;
                item.path     = path;
                item.is_input = isInputType(ct);
                if (item.is_input) {
                    IUIAutomationValuePattern* vp = nullptr;
                    if (SUCCEEDED(el->GetCurrentPatternAs(UIA_ValuePatternId, __uuidof(IUIAutomationValuePattern),
                                                          reinterpret_cast<void**>(&vp))) && vp) {
                        BSTR bval = nullptr;
                        if (SUCCEEDED(vp->get_CurrentValue(&bval))) item.value = bstrToUtf8(bval);
                        vp->Release();
                    }
                }
                if (rc.right > rc.left && rc.bottom > rc.top) {
                    item.has_coords = true;
                    item.bbox = Rect{rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top};
                    item.cx = rc.left + item.bbox.w / 2;
                    item.cy = rc.top + item.bbox.h / 2;
                }
                last_.elements.push_back(std::move(item));
            } else if (ct == UIA_TextControlTypeId && !name.empty() && last_.texts.size() < 120) {
                last_.texts.push_back(UiTextItem{"label", name});
            }

            IUIAutomationElement* child = nullptr;
            walker->GetFirstChildElement(el, &child);
            int idx = 0;
            while (child && visited < kMaxNodes) {
                std::string cp = path.empty() ? std::to_string(idx) : (path + "/" + std::to_string(idx));
                walk(child, depth + 1, cp);
                IUIAutomationElement* nxt = nullptr;
                walker->GetNextSiblingElement(child, &nxt);
                child->Release();
                child = nxt;
                ++idx;
            }
        };

    walk(root, 0, "");
    walker->Release();
    root->Release();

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

std::optional<UiElement> WinUiaTree::byId(int id) const {
    for (const auto& e : last_.elements) if (e.id == id) return e;
    return std::nullopt;
}

std::optional<UiElement> WinUiaTree::byName(const std::string& name,
                                            const std::vector<std::string>& preferred_roles,
                                            std::vector<std::string>* ambiguous_out) const {
    const std::string want = toLower(name);
    if (want.empty()) return std::nullopt;
    std::vector<const UiElement*> hits;
    for (const auto& e : last_.elements) {
        if (toLower(e.name) == want) hits.push_back(&e);
    }
    if (hits.empty()) {
        for (const auto& e : last_.elements) {
            if (toLower(e.name).find(want) != std::string::npos) hits.push_back(&e);
        }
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

std::optional<std::string> WinUiaTree::readText(const std::string& window_match) {
    auto s = refresh(window_match);
    return s.ok ? std::optional<std::string>(renderState()) : std::nullopt;
}

bool WinUiaTree::grabFocus(const UiElement& el, const std::string& window_match) {
    if (!uia_ || !wm_) return false;
    HWND hwnd = wm_->resolveHwnd(window_match);
    IUIAutomationElement* root = nullptr;
    IUIAutomationTreeWalker* walker = nullptr;
    if (!hwnd || FAILED(uia_->ElementFromHandle(hwnd, &root)) || FAILED(uia_->get_ControlViewWalker(&walker))) {
        if (root) root->Release();
        return false;
    }
    IUIAutomationElement* node = locateByPath(walker, root, el.path);
    bool ok = node && SUCCEEDED(node->SetFocus());
    if (node) node->Release();
    walker->Release();
    root->Release();
    return ok;
}

ActionResult WinUiaTree::clickElement(const UiElement& el, const std::string& window_match) {
    if (!uia_ || !wm_) return {false, "", "UIAutomation unavailable."};
    HWND hwnd = wm_->resolveHwnd(window_match);
    IUIAutomationElement* root = nullptr;
    IUIAutomationTreeWalker* walker = nullptr;
    if (!hwnd || FAILED(uia_->ElementFromHandle(hwnd, &root)) || FAILED(uia_->get_ControlViewWalker(&walker))) {
        if (root) root->Release();
        return {false, "", "Window not found in UIA."};
    }
    IUIAutomationElement* node = locateByPath(walker, root, el.path);
    ActionResult res{false, "", "Element does not support InvokePattern."};
    if (node) {
        IUIAutomationInvokePattern* inv = nullptr;
        if (SUCCEEDED(node->GetCurrentPatternAs(UIA_InvokePatternId, __uuidof(IUIAutomationInvokePattern),
                                                reinterpret_cast<void**>(&inv))) && inv) {
            if (SUCCEEDED(inv->Invoke())) res = {true, "Invoked via UIAutomation: " + el.label, ""};
            inv->Release();
        }
        node->Release();
    }
    walker->Release();
    root->Release();
    return res;
}

ActionResult WinUiaTree::setText(const UiElement& el, const std::string& text,
                                 bool clear, const std::string& window_match) {
    if (!uia_ || !wm_) return {false, "", "UIAutomation unavailable."};
    HWND hwnd = wm_->resolveHwnd(window_match);
    IUIAutomationElement* root = nullptr;
    IUIAutomationTreeWalker* walker = nullptr;
    if (!hwnd || FAILED(uia_->ElementFromHandle(hwnd, &root)) || FAILED(uia_->get_ControlViewWalker(&walker))) {
        if (root) root->Release();
        return {false, "", "Window not found in UIA."};
    }
    IUIAutomationElement* node = locateByPath(walker, root, el.path);
    ActionResult res{false, "", "Element does not support ValuePattern."};
    if (node) {
        IUIAutomationValuePattern* vp = nullptr;
        if (SUCCEEDED(node->GetCurrentPatternAs(UIA_ValuePatternId, __uuidof(IUIAutomationValuePattern),
                                                reinterpret_cast<void**>(&vp))) && vp) {
            std::string val = text;
            if (!clear) {
                BSTR cur = nullptr;
                if (SUCCEEDED(vp->get_CurrentValue(&cur))) val = bstrToUtf8(cur) + text;
            }
            std::wstring ws = utf8ToWide(val);
            BSTR b = SysAllocString(ws.c_str());
            if (SUCCEEDED(vp->SetValue(b))) res = {true, "Set value via UIAutomation: " + el.label, ""};
            SysFreeString(b);
            vp->Release();
        }
        node->Release();
    }
    walker->Release();
    root->Release();
    return res;
}

std::string WinUiaTree::renderList(bool diff_only) const {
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

std::string WinUiaTree::renderState() const {
    if (!last_.ok) return "";
    std::ostringstream oss;
    oss << "[Window Title] " << last_.window.title << "\n";
    for (const auto& t : last_.texts) oss << "  [" << t.role << "] " << t.text << "\n";
    return oss.str();
}

std::string WinUiaTree::renderChanges() const {
    if (!last_.ok || (prev_names_.empty() && prev_texts_.empty())) return "";
    std::vector<std::string> now_t;
    for (const auto& t : last_.texts) now_t.push_back(t.text);
    return (now_t != prev_texts_) ? "[Diff] UI text changed.\n" : "[Diff] No text change detected.\n";
}

std::string WinUiaTree::diagnose() {
    return uia_ ? "Windows UIAutomation COM active (native in-process)" : "Windows UIAutomation failed to initialize";
}

} // namespace pc::win_os
