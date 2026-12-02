#pragma once

#include "rrsk/operations.hpp"

#include <atomic>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <string_view>

namespace rrsk::rest {

struct HttpRequest {
    std::string method;
    std::string target;
    std::map<std::string, std::string> headers;
    std::string body;
};

struct HttpResponse {
    int status = 200;
    std::string reason = "OK";
    std::map<std::string, std::string> headers;
    std::string body;
};

/// Thread-safe HTTP router delegating all /v0.1/* endpoints to rrsk::contract::execute_json.
class RestRouter {
public:
    explicit RestRouter(std::filesystem::path store_path);

    [[nodiscard]] HttpResponse handle(const HttpRequest& req);

private:
    std::filesystem::path store_path_;
    std::mutex mu_;
};

/// Lightweight POSIX HTTP/1.1 server hosting a RestRouter.
class RestServer {
public:
    explicit RestServer(std::filesystem::path store_path);
    ~RestServer();

    RestServer(const RestServer&) = delete;
    RestServer& operator=(const RestServer&) = delete;

    /// Binds and starts listening on `host:port` (port 0 picks an ephemeral port) and returns the bound port.
    [[nodiscard]] std::expected<std::uint16_t, KernelError> start(
        std::string_view host, std::uint16_t port);

    /// Serves incoming HTTP/1.1 connections until request_stop() is called.
    void serve_loop();

    void request_stop() noexcept;

    [[nodiscard]] std::uint16_t bound_port() const noexcept { return bound_port_; }

private:
    RestRouter router_;
    int listen_fd_ = -1;
    std::uint16_t bound_port_ = 0;
    std::atomic<bool> stop_requested_{false};
};

/// Minimal HTTP/1.1 client helper against 127.0.0.1 for live server verification and tests.
[[nodiscard]] std::expected<HttpResponse, std::string> http_request_localhost(
    std::uint16_t port, const HttpRequest& req);

}  // namespace rrsk::rest

