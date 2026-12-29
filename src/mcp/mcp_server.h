#pragma once

#include "tools/computer_controller.h"

namespace pc {

class McpServer {
public:
    explicit McpServer(ComputerController& controller);

    // Run JSON-RPC 2.0 MCP server loop over stdin/stdout until EOF.
    int runStdio();

private:
    ComputerController& ctrl_;
    void handleMessage(const nlohmann::json& req);
    void sendResponse(const nlohmann::json& msg);
};

} // namespace pc
