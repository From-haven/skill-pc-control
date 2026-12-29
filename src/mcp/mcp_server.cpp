#include "mcp/mcp_server.h"

#include <iostream>
#include <string>

using json = nlohmann::json;

namespace pc {

McpServer::McpServer(ComputerController& controller) : ctrl_(controller) {}

void McpServer::sendResponse(const json& msg) {
    std::cout << msg.dump() << "\n" << std::flush;
}

void McpServer::handleMessage(const json& req) {
    const bool has_id = req.contains("id") && !req["id"].is_null();
    const std::string method = req.value("method", "");

    // Notifications (no id) require no response
    if (!has_id) {
        return;
    }

    const json id = req["id"];

    if (method == "initialize") {
        std::string proto = "2024-11-05";
        if (req.contains("params") && req["params"].is_object() && req["params"].contains("protocolVersion")) {
            proto = req["params"]["protocolVersion"].get<std::string>();
        }
        sendResponse({
            {"jsonrpc", "2.0"},
            {"id", id},
            {"result", {
                {"protocolVersion", proto},
                {"capabilities", {
                    {"tools", {{"listChanged", false}}}
                }},
                {"serverInfo", {
                    {"name", "pc-control"},
                    {"version", "1.0.0"}
                }}
            }}
        });
        return;
    }

    if (method == "ping") {
        sendResponse({{"jsonrpc", "2.0"}, {"id", id}, {"result", json::object()}});
        return;
    }

    if (method == "tools/list") {
        sendResponse({
            {"jsonrpc", "2.0"},
            {"id", id},
            {"result", {
                {"tools", ctrl_.listToolsSchema()}
            }}
        });
        return;
    }

    if (method == "tools/call") {
        if (!req.contains("params") || !req["params"].is_object()) {
            sendResponse({
                {"jsonrpc", "2.0"}, {"id", id},
                {"error", {{"code", -32602}, {"message", "Missing params"}}}
            });
            return;
        }
        const std::string name = req["params"].value("name", "");
        const json args = req["params"].contains("arguments") && req["params"]["arguments"].is_object()
                              ? req["params"]["arguments"]
                              : json::object();

        ToolOutput out = ctrl_.callTool(name, args);

        json content = json::array();
        if (!out.text.empty()) {
            content.push_back({{"type", "text"}, {"text", out.text}});
        }
        if (out.image_base64 && !out.image_base64->empty()) {
            content.push_back({
                {"type", "image"},
                {"data", *out.image_base64},
                {"mimeType", out.image_mime.empty() ? "image/jpeg" : out.image_mime}
            });
        }
        if (content.empty()) {
            content.push_back({{"type", "text"}, {"text", out.ok ? "OK" : "Error"}});
        }

        sendResponse({
            {"jsonrpc", "2.0"},
            {"id", id},
            {"result", {
                {"content", content},
                {"isError", !out.ok}
            }}
        });
        return;
    }

    sendResponse({
        {"jsonrpc", "2.0"},
        {"id", id},
        {"error", {{"code", -32601}, {"message", "Method not found: " + method}}}
    });
}

int McpServer::runStdio() {
    std::ios::sync_with_stdio(false);
    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.empty()) continue;
        // Trim CR if present
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        try {
            json req = json::parse(line);
            handleMessage(req);
        } catch (const std::exception& e) {
            sendResponse({
                {"jsonrpc", "2.0"},
                {"id", nullptr},
                {"error", {{"code", -32700}, {"message", std::string("Parse error: ") + e.what()}}}
            });
        }
    }
    return 0;
}

} // namespace pc
