#pragma once

#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <vector>

namespace pc {

class SafetyPolicy {
public:
    SafetyPolicy();

    // Check if interacting with `app_class` / `title` is permitted.
    // Returns error message if denied, std::nullopt if allowed.
    std::optional<std::string> checkAppAllowed(const std::string& app_class,
                                               const std::string& title = "") const;

    const std::vector<std::string>& allowList() const { return allow_apps_; }
    const std::vector<std::string>& denyList() const { return deny_apps_; }

private:
    std::vector<std::string> allow_apps_;
    std::vector<std::string> deny_apps_;
};

class AuditLogger {
public:
    AuditLogger();

    void log(const std::string& tool_name,
             const nlohmann::json& args,
             const std::string& target_window,
             bool ok,
             long long latency_ms,
             const std::string& summary);

    const std::string& path() const { return log_path_; }
    bool enabled() const { return enabled_; }

private:
    std::string log_path_;
    bool enabled_ = true;
};

} // namespace pc
