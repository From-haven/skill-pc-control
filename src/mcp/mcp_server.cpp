#include "mcp/mcp_server.h"

#include <iostream>
#include <string>

#ifndef _WIN32
#include <array>
#include <cerrno>
#include <poll.h>
#include <unistd.h>
#endif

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

    auto processLine = [&](std::string& line) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) return;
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
        ctrl_.pumpEvents();
    };

#ifndef _WIN32
    // Use poll() with a 100ms timeout so that while waiting on stdin we continuously
    // drain AT-SPI / GLib / D-Bus events on the same thread (zero thread races, zero
    // dbus-daemon queue bloat / RAM leak).
    std::string pending;
    std::array<char, 8192> buf{};

    while (true) {
        struct pollfd pfd{};
        pfd.fd = STDIN_FILENO;
        pfd.events = POLLIN;

        int rc = poll(&pfd, 1, 100);
        if (rc < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (rc == 0) {
            ctrl_.pumpEvents();
            continue;
        }

        if (pfd.revents & (POLLIN | POLLHUP)) {
            ssize_t n = read(STDIN_FILENO, buf.data(), buf.size());
            if (n <= 0) {
                if (!pending.empty()) processLine(pending);
                break; // EOF or error
            }
            pending.append(buf.data(), static_cast<size_t>(n));
            size_t pos = 0;
            while ((pos = pending.find('\n')) != std::string::npos) {
                std::string line = pending.substr(0, pos);
                pending.erase(0, pos + 1);
                processLine(line);
            }
        } else if (pfd.revents & (POLLERR | POLLNVAL)) {
            break;
        }
    }
#else
    std::string line;
    while (std::getline(std::cin, line)) {
        processLine(line);
    }
#endif
    return 0;
}

} // namespace pc
