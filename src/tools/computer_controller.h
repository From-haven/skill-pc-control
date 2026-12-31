#pragma once

#include "core/safety.h"
#include "platform/interfaces.h"

#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <vector>

namespace pc {

struct ToolOutput {
    bool ok = true;
    std::string text;
    std::optional<std::string> image_base64;
    std::string image_mime; // "image/jpeg" or "image/png"
};

class ComputerController {
public:
    ComputerController();

    // Return MCP tools/list JSON array
    nlohmann::json listToolsSchema() const;

    // Dispatch a tool call by name with JSON arguments (applies SafetyPolicy + AuditLogger)
    ToolOutput callTool(const std::string& name, const nlohmann::json& args);

    // Drain any pending OS accessibility/IPC events so queues never build up while idle
    void pumpEvents();

private:
    PlatformBundle plat_;
    SafetyPolicy safety_;
    AuditLogger audit_;
    int last_shot_w_ = 0;
    int last_shot_h_ = 0;

    std::pair<int, int> mapCoords(int x, int y, const nlohmann::json& args) const;

    // Target resolution & verification helpers
    std::optional<UiElement> resolveElement(const nlohmann::json& args,
                                            const std::string& window_match,
                                            bool want_input,
                                            std::string& err_out);
    std::optional<std::string> checkWindowSafety(const std::string& window_match);
    void waitForUiSettle(const std::string& window_match,
                         const std::string& before_text,
                         int max_wait_ms);
    void attachOptionalScreenshot(ToolOutput& out,
                                  const nlohmann::json& args,
                                  const std::string& window_match);
    ToolOutput encodeImageOutput(RawImage raw,
                                 const std::string& header_text,
                                 const nlohmann::json& args);

    // Atomic tool handlers
    ToolOutput toolObserve(const nlohmann::json& args);
    ToolOutput toolScreenshot(const nlohmann::json& args);
    ToolOutput toolScreenshotRegion(const nlohmann::json& args);
    ToolOutput toolGetUiTree(const nlohmann::json& args);
    ToolOutput toolReadUiText(const nlohmann::json& args);
    ToolOutput toolClick(const nlohmann::json& args, const std::string& default_btn, int default_clicks);
    ToolOutput toolHover(const nlohmann::json& args);
    ToolOutput toolDrag(const nlohmann::json& args);
    ToolOutput toolScroll(const nlohmann::json& args);
    ToolOutput toolTypeText(const nlohmann::json& args);
    ToolOutput toolPressKey(const nlohmann::json& args);
    ToolOutput toolClipboard(const nlohmann::json& args);
    ToolOutput toolWindow(const nlohmann::json& args);
    ToolOutput toolWait(const nlohmann::json& args);
    ToolOutput toolBatch(const nlohmann::json& args);
    ToolOutput toolDoctor();
    ToolOutput dispatchTool(const std::string& name, const nlohmann::json& args);
};

} // namespace pc
