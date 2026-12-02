#pragma once

#include <filesystem>
#include <istream>
#include <mutex>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>

namespace rrsk::mcp {

/// Zero-dependency JSON-RPC 2.0 Model Context Protocol (MCP) server over stdio.
/// All operations delegate directly to rrsk::contract::execute_json without logic duplication.
class McpServer {
public:
    explicit McpServer(std::filesystem::path store_path);

    /// Handles a single JSON-RPC 2.0 message line; returns std::nullopt for notifications.
    [[nodiscard]] std::optional<std::string> handle_message(std::string_view json_line);

    /// Runs the newline-delimited JSON-RPC 2.0 stdio loop until EOF.
    int run_stdio(std::istream& in, std::ostream& out);

private:
    std::filesystem::path store_path_;
    std::mutex mu_;
};

}  // namespace rrsk::mcp

