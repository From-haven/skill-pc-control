#include "mcp/mcp_server.h"
#include "tools/computer_controller.h"

#include <iostream>
#include <nlohmann/json.hpp>
#include <string>

using json = nlohmann::json;

namespace {

void printUsage() {
    std::cerr <<
        "pc-control — Native C++ Computer Control MCP Server & CLI\n\n"
        "Usage:\n"
        "  pc-control mcp                       Run as MCP stdio server (default when no args)\n"
        "  pc-control list-tools                Print MCP tool schemas as JSON\n"
        "  pc-control <tool> [JSON | --k=v ...] Invoke any tool directly from CLI\n\n"
        "Examples:\n"
        "  pc-control doctor\n"
        "  pc-control window --action=list\n"
        "  pc-control get_ui_tree --window=firefox\n"
        "  pc-control screenshot --save_path=/tmp/screen.jpg\n"
        "  pc-control click '{\"name\":\"Send\",\"window\":\"firefox\",\"background\":true}'\n";
}

json parseCliArgs(int argc, char** argv, int start_idx) {
    if (start_idx < argc && argv[start_idx][0] == '{') {
        return json::parse(argv[start_idx]);
    }
    json j = json::object();
    for (int i = start_idx; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg.rfind("--", 0) != 0) continue;
        arg = arg.substr(2);
        auto eq = arg.find('=');
        std::string key = (eq == std::string::npos) ? arg : arg.substr(0, eq);
        std::string val = (eq == std::string::npos) ? "true" : arg.substr(eq + 1);

        if (val == "true")       j[key] = true;
        else if (val == "false") j[key] = false;
        else {
            try {
                size_t pos = 0;
                int iv = std::stoi(val, &pos);
                if (pos == val.size()) { j[key] = iv; continue; }
            } catch (...) {}
            j[key] = val;
        }
    }
    return j;
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 1 || (argc >= 2 && std::string(argv[1]) == "mcp")) {
        pc::ComputerController ctrl;
        pc::McpServer server(ctrl);
        return server.runStdio();
    }

    std::string cmd = argv[1];
    if (cmd == "-h" || cmd == "--help" || cmd == "help") {
        printUsage();
        return 0;
    }

    pc::ComputerController ctrl;
    if (cmd == "list-tools") {
        std::cout << ctrl.listToolsSchema().dump(2) << "\n";
        return 0;
    }

    json args = json::object();
    try {
        args = parseCliArgs(argc, argv, 2);
    } catch (const std::exception& e) {
        std::cerr << "Invalid JSON/CLI arguments: " << e.what() << "\n";
        return 2;
    }

    auto out = ctrl.callTool(cmd, args);
    if (!out.text.empty()) {
        std::cout << out.text << "\n";
    }
    if (out.image_base64 && !args.contains("save_path")) {
        std::cout << "[Image captured: " << out.image_mime << ", base64_len="
                  << out.image_base64->size() << " — pass --save_path=/tmp/out.jpg to save]\n";
    }
    return out.ok ? 0 : 1;
}
