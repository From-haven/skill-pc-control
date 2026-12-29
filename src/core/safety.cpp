#include "core/safety.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace pc {
namespace {

std::string toLower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::vector<std::string> parseCsvEnv(const char* name) {
    std::vector<std::string> out;
    const char* raw = std::getenv(name);
    if (!raw || !*raw) return out;
    std::stringstream ss(raw);
    std::string item;
    while (std::getline(ss, item, ',')) {
        size_t a = item.find_first_not_of(" \t");
        size_t b = item.find_last_not_of(" \t");
        if (a != std::string::npos) {
            out.push_back(toLower(item.substr(a, b - a + 1)));
        }
    }
    return out;
}

std::string isoTimestamp() {
    auto now = std::chrono::system_clock::now();
    std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tm_buf{};
#ifdef _WIN32
    localtime_s(&tm_buf, &t);
#else
    localtime_r(&t, &tm_buf);
#endif
    char buf[40];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%S%z", &tm_buf);
    return buf;
}

std::string homeDir() {
#ifdef _WIN32
    if (const char* h = std::getenv("USERPROFILE"); h && *h) return h;
#else
    if (const char* h = std::getenv("HOME"); h && *h) return h;
#endif
    return "";
}

} // namespace

SafetyPolicy::SafetyPolicy() {
    allow_apps_ = parseCsvEnv("PC_CONTROL_ALLOW_APPS");
    deny_apps_  = parseCsvEnv("PC_CONTROL_DENY_APPS");

    // Optional JSON config file at ~/.config/pc-control/policy.json or PC_CONTROL_POLICY_FILE
    std::string cfg_path;
    if (const char* p = std::getenv("PC_CONTROL_POLICY_FILE"); p && *p) {
        cfg_path = p;
    } else if (auto h = homeDir(); !h.empty()) {
        cfg_path = h + "/.config/pc-control/policy.json";
    }
    if (!cfg_path.empty() && fs::exists(cfg_path)) {
        try {
            std::ifstream ifs(cfg_path);
            auto j = nlohmann::json::parse(ifs);
            if (j.contains("allow_apps") && j["allow_apps"].is_array()) {
                for (const auto& v : j["allow_apps"]) {
                    if (v.is_string()) allow_apps_.push_back(toLower(v.get<std::string>()));
                }
            }
            if (j.contains("deny_apps") && j["deny_apps"].is_array()) {
                for (const auto& v : j["deny_apps"]) {
                    if (v.is_string()) deny_apps_.push_back(toLower(v.get<std::string>()));
                }
            }
        } catch (...) {
            // Ignore malformed optional config file
        }
    }
}

std::optional<std::string> SafetyPolicy::checkAppAllowed(const std::string& app_class,
                                                         const std::string& title) const {
    if (allow_apps_.empty() && deny_apps_.empty()) return std::nullopt;
    const std::string cls = toLower(app_class);
    const std::string ttl = toLower(title);
    if (cls.empty() && ttl.empty()) return std::nullopt;

    auto matches = [&](const std::string& pat) {
        return (!cls.empty() && cls.find(pat) != std::string::npos) ||
               (!ttl.empty() && ttl.find(pat) != std::string::npos);
    };

    // Deny always wins over allow
    for (const auto& pat : deny_apps_) {
        if (matches(pat)) {
            return "Blocked by PC_CONTROL_DENY_APPS policy: target app '" +
                   app_class + "' matches denied pattern '" + pat + "'.";
        }
    }

    if (!allow_apps_.empty()) {
        bool ok = false;
        for (const auto& pat : allow_apps_) {
            if (matches(pat)) { ok = true; break; }
        }
        if (!ok) {
            return "Blocked by PC_CONTROL_ALLOW_APPS policy: target app '" +
                   app_class + "' is not in the allowlist.";
        }
    }
    return std::nullopt;
}

AuditLogger::AuditLogger() {
    if (const char* dis = std::getenv("PC_CONTROL_AUDIT_DISABLE"); dis && std::string(dis) == "1") {
        enabled_ = false;
        return;
    }
    if (const char* p = std::getenv("PC_CONTROL_AUDIT_LOG"); p && *p) {
        log_path_ = p;
    } else if (auto h = homeDir(); !h.empty()) {
        log_path_ = h + "/.local/share/pc-control/audit.jsonl";
    } else {
        log_path_ = "pc-control-audit.jsonl";
    }
}

void AuditLogger::log(const std::string& tool_name,
                      const nlohmann::json& args,
                      const std::string& target_window,
                      bool ok,
                      long long latency_ms,
                      const std::string& summary) {
    if (!enabled_ || log_path_.empty()) return;
    try {
        fs::path p(log_path_);
        if (p.has_parent_path()) fs::create_directories(p.parent_path());
        std::ofstream ofs(log_path_, std::ios::app);
        if (!ofs) return;

        std::string short_sum = summary;
        if (short_sum.size() > 240) short_sum = short_sum.substr(0, 240) + "...";

        nlohmann::json entry = {
            {"ts", isoTimestamp()},
            {"tool", tool_name},
            {"args", args},
            {"window", target_window},
            {"ok", ok},
            {"latency_ms", latency_ms},
            {"summary", short_sum},
        };
        ofs << entry.dump() << "\n";
    } catch (...) {
        // Never break tool execution due to logging error
    }
}

} // namespace pc
