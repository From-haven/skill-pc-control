#pragma once

#include "platform/interfaces.h"
#include "platform/macos/mac_wm.h"
#include <unordered_map>

namespace pc::mac_os {

class MacAxTree final : public IAccessibilityTree {
public:
    explicit MacAxTree(MacWindowManager* wm);

    bool isAvailable() const override { return AXIsProcessTrusted(); }
    UiSnapshot refresh(const std::string& window_match = "") override;
    const UiSnapshot& lastSnapshot() const override { return last_; }
    std::optional<UiElement> byId(int id) const override;
    std::optional<UiElement> byName(const std::string& name,
                                    const std::vector<std::string>& preferred_roles,
                                    std::vector<std::string>* ambiguous_out = nullptr) const override;
    std::optional<std::string> readText(const std::string& window_match = "") override;
    bool grabFocus(const UiElement& el, const std::string& window_match = "") override;
    ActionResult clickElement(const UiElement& el, const std::string& window_match = "") override;
    ActionResult setText(const UiElement& el, const std::string& text,
                         bool clear, const std::string& window_match = "") override;
    std::string renderList(bool diff_only = false) const override;
    std::string renderState() const override;
    std::string renderChanges() const override;
    std::string diagnose() override;

private:
    MacWindowManager* wm_ = nullptr;
    UiSnapshot last_;

    std::string id_space_window_;
    int next_stable_id_ = 1;
    std::unordered_map<std::string, int> stable_ids_;
    std::vector<std::string> prev_names_;
    std::vector<std::string> prev_texts_;
};

} // namespace pc::mac_os
