#include "rrsk/rest.hpp"
#include "rrsk/contract.hpp"
#include "rrsk/invariants.hpp"
#include "rrsk/json.hpp"
#include "rrsk/kernel.hpp"
#include "rrsk/persistence.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <cstring>
#include <format>
#include <vector>

namespace rrsk::rest {
namespace {

constexpr std::size_t kMaxRequestBodyBytes = 16u * 1024u * 1024u;

[[nodiscard]] std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (const unsigned char uc : s) {
        out.push_back(static_cast<char>(std::tolower(uc)));
    }
    return out;
}

[[nodiscard]] std::expected<std::string, std::string> url_decode(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%') {
            if (i + 2 >= s.size()) {
                return std::unexpected("Truncated percent-encoding in URL");
            }
            auto hex_val = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            const int hi = hex_val(s[i + 1]);
            const int lo = hex_val(s[i + 2]);
            if (hi < 0 || lo < 0) {
                return std::unexpected("Invalid hex digit in URL percent-encoding");
            }
            out.push_back(static_cast<char>((hi << 4) | lo));
            i += 2;
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

[[nodiscard]] std::expected<std::vector<std::string>, std::string> split_path(std::string_view target) {
    const auto q = target.find('?');
    const auto path = (q == std::string_view::npos) ? target : target.substr(0, q);
    std::vector<std::string> segments;
    std::size_t pos = 0;
    while (pos < path.size()) {
        if (path[pos] == '/') {
            ++pos;
            continue;
        }
        const auto next = path.find('/', pos);
        const auto raw_seg =
            (next == std::string_view::npos) ? path.substr(pos) : path.substr(pos, next - pos);
        auto dec = url_decode(raw_seg);
        if (!dec) {
            return std::unexpected(dec.error());
        }
        segments.push_back(std::move(*dec));
        if (next == std::string_view::npos) {
            break;
        }
        pos = next + 1;
    }
    return segments;
}

[[nodiscard]] std::pair<int, std::string> map_error_status(std::string_view error_code) {
    if (error_code == "SPACE_NOT_FOUND" || error_code == "STATE_NOT_FOUND" ||
        error_code == "RESOURCE_NOT_FOUND") {
        return {404, "Not Found"};
    }
    if (error_code == "SPACE_ALREADY_EXISTS" || error_code == "RESOURCE_ALREADY_EXISTS" ||
        error_code == "COMPOSITION_CONFLICT" || error_code == "IMMUTABLE_RESOURCE" ||
        error_code == "MIGRATION_REQUIRED") {
        return {409, "Conflict"};
    }
    if (error_code == "INVARIANT_VIOLATION") {
        return {422, "Unprocessable Entity"};
    }
    if (error_code == "IO_ERROR") {
        return {500, "Internal Server Error"};
    }
    return {400, "Bad Request"};
}

[[nodiscard]] HttpResponse json_response(int status, std::string reason, const json::Value& body) {
    HttpResponse resp;
    resp.status = status;
    resp.reason = std::move(reason);
    resp.headers.emplace("Content-Type", "application/json; charset=utf-8");
    resp.headers.emplace("Connection", "close");
    resp.body = json::dump(body, false) + "\n";
    return resp;
}

[[nodiscard]] HttpResponse error_json_response(
    int status, std::string reason, std::string_view op, KernelErrorCode code, std::string msg) {
    json::Object err;
    err.emplace("code", std::string(to_string(code)));
    err.emplace("detail", "");
    err.emplace("message", std::move(msg));

    json::Object env;
    env.emplace("contract", std::string(contract::kContractVersion));
    env.emplace("error", json::Value{std::move(err)});
    env.emplace("ok", false);
    env.emplace("op", std::string(op));
    return json_response(status, std::move(reason), json::Value{std::move(env)});
}

[[nodiscard]] std::expected<json::Object, HttpResponse> parse_body_object(
    std::string_view body, std::string_view op_name) {
    if (body.empty()) {
        return json::Object{};
    }
    auto parsed = json::parse(body);
    if (!parsed) {
        return std::unexpected(error_json_response(
            400, "Bad Request", op_name, KernelErrorCode::SerializationError, parsed.error()));
    }
    auto* obj = parsed->as_object();
    if (!obj) {
        return std::unexpected(error_json_response(
            400, "Bad Request", op_name, KernelErrorCode::InvalidParameter, "Request body must be a JSON object"));
    }
    return *obj;
}

[[nodiscard]] HttpResponse dispatch_contract_op(
    const std::filesystem::path& store_path,
    std::mutex& mu,
    std::string_view op_name,
    json::Object params,
    int success_status,
    std::string success_reason) {
    std::lock_guard lock(mu);
    auto ks = load_store(store_path);
    if (!ks) {
        const auto [st, rsn] = map_error_status(to_string(ks.error().code));
        return error_json_response(st, rsn, op_name, ks.error().code, ks.error().message);
    }

    json::Object req;
    req.emplace("contract", std::string(contract::kContractVersion));
    req.emplace("op", std::string(op_name));
    req.emplace("params", json::Value{std::move(params)});

    const auto outcome = contract::execute_json(*ks, json::Value{std::move(req)});
    if (!outcome.ok) {
        const auto* err_obj = outcome.response.find("error");
        const auto* code_val = err_obj ? err_obj->find("code") : nullptr;
        const auto code_str = code_val ? code_val->as_string().value_or("") : std::string_view{};
        const auto [st, rsn] = map_error_status(code_str);
        return json_response(st, rsn, outcome.response);
    }

    if (outcome.updated_state.has_value()) {
        if (auto saved = save_store(*outcome.updated_state, store_path); !saved) {
            return error_json_response(
                500, "Internal Server Error", op_name, saved.error().code, saved.error().message);
        }
    }
    return json_response(success_status, std::move(success_reason), outcome.response);
}

[[nodiscard]] bool send_all(int fd, std::string_view data) {
    std::size_t sent = 0;
    while (sent < data.size()) {
        const ssize_t n = ::send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        if (n == 0) {
            return false;
        }
        sent += static_cast<std::size_t>(n);
    }
    return true;
}

[[nodiscard]] std::expected<HttpRequest, std::pair<int, std::string>> read_http_request(int client_fd) {
    std::string raw;
    raw.reserve(4096);
    std::array<char, 4096> buf{};
    std::size_t header_end = std::string::npos;

    while (header_end == std::string::npos) {
        const ssize_t n = ::recv(client_fd, buf.data(), buf.size(), 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return std::unexpected(std::pair{400, std::string("Socket read error")});
        }
        if (n == 0) {
            break;
        }
        raw.append(buf.data(), static_cast<std::size_t>(n));
        if (raw.size() > 64u * 1024u) {
            return std::unexpected(std::pair{431, std::string("Request Header Fields Too Large")});
        }
        header_end = raw.find("\r\n\r\n");
    }

    if (header_end == std::string::npos) {
        return std::unexpected(std::pair{400, std::string("Malformed HTTP request headers")});
    }

    const std::string_view head_view(raw.data(), header_end);
    const auto first_crlf = head_view.find("\r\n");
    const std::string_view req_line =
        (first_crlf == std::string_view::npos) ? head_view : head_view.substr(0, first_crlf);

    const auto sp1 = req_line.find(' ');
    const auto sp2 = (sp1 == std::string_view::npos) ? std::string_view::npos : req_line.find(' ', sp1 + 1);
    if (sp1 == std::string_view::npos || sp2 == std::string_view::npos) {
        return std::unexpected(std::pair{400, std::string("Malformed HTTP request line")});
    }

    HttpRequest req;
    req.method = std::string(req_line.substr(0, sp1));
    req.target = std::string(req_line.substr(sp1 + 1, sp2 - sp1 - 1));

    std::size_t line_start = (first_crlf == std::string_view::npos) ? head_view.size() : (first_crlf + 2);
    while (line_start < head_view.size()) {
        const auto next_crlf = head_view.find("\r\n", line_start);
        const auto line = (next_crlf == std::string_view::npos)
                              ? head_view.substr(line_start)
                              : head_view.substr(line_start, next_crlf - line_start);
        if (const auto colon = line.find(':'); colon != std::string_view::npos) {
            auto key = to_lower_ascii(line.substr(0, colon));
            auto val = line.substr(colon + 1);
            while (!val.empty() && (val.front() == ' ' || val.front() == '\t')) {
                val.remove_prefix(1);
            }
            req.headers.insert_or_assign(std::move(key), std::string(val));
        }
        if (next_crlf == std::string_view::npos) break;
        line_start = next_crlf + 2;
    }

    std::size_t content_len = 0;
    if (const auto cl_it = req.headers.find("content-length"); cl_it != req.headers.end()) {
        const auto& s = cl_it->second;
        const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), content_len);
        if (ec != std::errc{} || ptr != s.data() + s.size()) {
            return std::unexpected(std::pair{400, std::string("Invalid Content-Length header")});
        }
        if (content_len > kMaxRequestBodyBytes) {
            return std::unexpected(std::pair{413, std::string("Payload Too Large")});
        }
    }

    const std::size_t body_offset = header_end + 4;
    if (raw.size() > body_offset) {
        req.body.append(raw.data() + body_offset, raw.size() - body_offset);
    }
    while (req.body.size() < content_len) {
        const ssize_t n = ::recv(client_fd, buf.data(), buf.size(), 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return std::unexpected(std::pair{400, std::string("Socket error reading body")});
        }
        if (n == 0) {
            return std::unexpected(std::pair{400, std::string("Unexpected EOF while reading HTTP body")});
        }
        req.body.append(buf.data(), static_cast<std::size_t>(n));
        if (req.body.size() > kMaxRequestBodyBytes) {
            return std::unexpected(std::pair{413, std::string("Payload Too Large")});
        }
    }
    if (req.body.size() > content_len) {
        req.body.resize(content_len);
    }
    return req;
}

[[nodiscard]] std::string serialize_http_response(const HttpResponse& resp) {
    std::string out = std::format("HTTP/1.1 {} {}\r\n", resp.status, resp.reason);
    bool has_cl = false;
    bool has_ct = false;
    bool has_conn = false;
    for (const auto& [k, v] : resp.headers) {
        const auto lk = to_lower_ascii(k);
        if (lk == "content-length") has_cl = true;
        if (lk == "content-type") has_ct = true;
        if (lk == "connection") has_conn = true;
        out += std::format("{}: {}\r\n", k, v);
    }
    if (!has_ct) out += "Content-Type: application/json; charset=utf-8\r\n";
    if (!has_cl) out += std::format("Content-Length: {}\r\n", resp.body.size());
    if (!has_conn) out += "Connection: close\r\n";
    out += "\r\n";
    out += resp.body;
    return out;
}

}  // namespace

RestRouter::RestRouter(std::filesystem::path store_path) : store_path_(std::move(store_path)) {}

HttpResponse RestRouter::handle(const HttpRequest& req) {
    auto segs_res = split_path(req.target);
    if (!segs_res) {
        return error_json_response(
            400, "Bad Request", "", KernelErrorCode::InvalidParameter, segs_res.error());
    }
    const auto& segs = *segs_res;

    if (req.method == "GET" && segs.size() == 1 && segs[0] == "health") {
        json::Object out;
        out.emplace("contract", std::string(contract::kContractVersion));
        out.emplace("ok", true);
        out.emplace("status", "healthy");
        return json_response(200, "OK", json::Value{std::move(out)});
    }

    if (segs.empty() || segs[0] != "v0.1") {
        return error_json_response(
            404, "Not Found", "", KernelErrorCode::UnknownOperation, "Endpoint not found");
    }

    // POST /v0.1/exec -> direct contract envelope
    if (req.method == "POST" && segs.size() == 2 && segs[1] == "exec") {
        auto parsed = json::parse(req.body);
        if (!parsed) {
            return error_json_response(
                400, "Bad Request", "", KernelErrorCode::SerializationError, parsed.error());
        }
        std::lock_guard lock(mu_);
        auto ks = load_store(store_path_);
        if (!ks) {
            const auto [st, rsn] = map_error_status(to_string(ks.error().code));
            return error_json_response(st, rsn, "", ks.error().code, ks.error().message);
        }
        const auto outcome = contract::execute_json(*ks, *parsed);
        if (!outcome.ok) {
            const auto* err_obj = outcome.response.find("error");
            const auto* code_val = err_obj ? err_obj->find("code") : nullptr;
            const auto code_str = code_val ? code_val->as_string().value_or("") : std::string_view{};
            const auto [st, rsn] = map_error_status(code_str);
            return json_response(st, rsn, outcome.response);
        }
        if (outcome.updated_state.has_value()) {
            if (auto saved = save_store(*outcome.updated_state, store_path_); !saved) {
                return error_json_response(
                    500, "Internal Server Error", "", saved.error().code, saved.error().message);
            }
        }
        return json_response(200, "OK", outcome.response);
    }

    // GET /v0.1/spaces
    if (req.method == "GET" && segs.size() == 2 && segs[1] == "spaces") {
        return dispatch_contract_op(store_path_, mu_, "list_spaces", {}, 200, "OK");
    }

    // POST /v0.1/spaces
    if (req.method == "POST" && segs.size() == 2 && segs[1] == "spaces") {
        auto params = parse_body_object(req.body, "create_space");
        if (!params) return params.error();
        return dispatch_contract_op(store_path_, mu_, "create_space", std::move(*params), 201, "Created");
    }

    // GET /v0.1/spaces/{space_id}
    if (req.method == "GET" && segs.size() == 3 && segs[1] == "spaces") {
        json::Object params;
        params.emplace("space_id", segs[2]);
        return dispatch_contract_op(store_path_, mu_, "get_state", std::move(params), 200, "OK");
    }

    // /v0.1/spaces/{space_id}/{action}
    if (segs.size() == 4 && segs[1] == "spaces") {
        const auto& space_id = segs[2];
        const auto& sub = segs[3];
        if (req.method == "GET" && sub == "trajectory") {
            json::Object params;
            params.emplace("space_id", space_id);
            return dispatch_contract_op(store_path_, mu_, "get_trajectory", std::move(params), 200, "OK");
        }
        if (req.method == "GET" && sub == "bundle") {
            json::Object params;
            params.emplace("space_id", space_id);
            return dispatch_contract_op(
                store_path_, mu_, "export_space_bundle", std::move(params), 200, "OK");
        }
        if (req.method == "POST") {
            std::string_view op_name;
            int status = 201;
            std::string reason = "Created";
            if (sub == "materialities") op_name = "register_materiality";
            else if (sub == "identities") op_name = "constitute_identity";
            else if (sub == "descriptors") op_name = "characterize";
            else if (sub == "relations") op_name = "relate";
            else if (sub == "contexts") op_name = "define_context";
            else if (sub == "correspondences") op_name = "correspond";
            else if (sub == "status") {
                op_name = "transition_status";
                status = 200;
                reason = "OK";
            }
            if (!op_name.empty()) {
                auto params = parse_body_object(req.body, op_name);
                if (!params) return params.error();
                params->insert_or_assign("space_id", json::Value{space_id});
                return dispatch_contract_op(
                    store_path_, mu_, op_name, std::move(*params), status, std::move(reason));
            }
        }
    }

    // POST /v0.1/compose
    if (req.method == "POST" && segs.size() == 2 && segs[1] == "compose") {
        auto params = parse_body_object(req.body, "compose_spaces");
        if (!params) return params.error();
        return dispatch_contract_op(store_path_, mu_, "compose_spaces", std::move(*params), 201, "Created");
    }

    // POST /v0.1/bundles/import
    if (req.method == "POST" && segs.size() == 3 && segs[1] == "bundles" && segs[2] == "import") {
        auto params = parse_body_object(req.body, "import_space_bundle");
        if (!params) return params.error();
        if (!params->contains("bundle") && params->contains("format")) {
            json::Object wrapped;
            wrapped.emplace("bundle", json::Value{std::move(*params)});
            params = std::move(wrapped);
        }
        return dispatch_contract_op(
            store_path_, mu_, "import_space_bundle", std::move(*params), 200, "OK");
    }

    // GET /v0.1/states/{state_id}
    if (req.method == "GET" && segs.size() == 3 && segs[1] == "states") {
        json::Object params;
        params.emplace("state_id", segs[2]);
        return dispatch_contract_op(store_path_, mu_, "get_state", std::move(params), 200, "OK");
    }

    // GET /v0.1/states/{state_id}/provenance/{resource_id}
    if (req.method == "GET" && segs.size() == 5 && segs[1] == "states" && segs[3] == "provenance") {
        json::Object params;
        params.emplace("resource_id", segs[4]);
        params.emplace("state_id", segs[2]);
        return dispatch_contract_op(store_path_, mu_, "trace_provenance", std::move(params), 200, "OK");
    }

    // GET /v0.1/states/{state_id}/constituents/{origin_space_id}
    if (req.method == "GET" && segs.size() == 5 && segs[1] == "states" && segs[3] == "constituents") {
        json::Object params;
        params.emplace("composed_state_id", segs[2]);
        params.emplace("origin_space_id", segs[4]);
        return dispatch_contract_op(
            store_path_, mu_, "project_constituent", std::move(params), 200, "OK");
    }

    // GET /v0.1/migrations
    if (req.method == "GET" && segs.size() == 2 && segs[1] == "migrations") {
        return dispatch_contract_op(store_path_, mu_, "list_migrations", {}, 200, "OK");
    }

    // GET /v0.1/verify
    if (req.method == "GET" && segs.size() == 2 && segs[1] == "verify") {
        std::lock_guard lock(mu_);
        auto ks = load_store(store_path_);
        if (!ks) {
            const auto [st, rsn] = map_error_status(to_string(ks.error().code));
            return error_json_response(st, rsn, "verify", ks.error().code, ks.error().message);
        }
        const auto inv_res = contract::execute_json(
            *ks, json::Value{json::Object{
                     {"contract", std::string(contract::kContractVersion)},
                     {"op", "verify_invariants"},
                     {"params", json::Object{}}}});
        const auto rep_res = contract::execute_json(
            *ks, json::Value{json::Object{
                     {"contract", std::string(contract::kContractVersion)},
                     {"op", "verify_replay"},
                     {"params", json::Object{}}}});
        const auto* inv_body = inv_res.response.find("result");
        const auto* inv_ok = inv_body ? inv_body->find("ok") : nullptr;
        const bool invariants_ok = inv_ok && inv_ok->as_bool().value_or(false);
        const bool all_ok = invariants_ok && rep_res.ok;

        json::Object combined;
        combined.emplace("contract", std::string(contract::kContractVersion));
        combined.emplace("digest_scheme", std::string(to_string(ks->digest_scheme)));
        combined.emplace("invariants", inv_body ? *inv_body : inv_res.response);
        combined.emplace("migration_records_verified", static_cast<std::int64_t>(ks->migrations.size()));
        combined.emplace("ok", all_ok);
        if (const auto* rep_body = rep_res.response.find("result")) {
            combined.emplace("replay", *rep_body);
        } else {
            combined.emplace("replay", rep_res.response);
        }
        combined.emplace("store_format", ks->store_format);
        combined.emplace(
            "verification_scope",
            "Cryptographic and structural consistency verified; external historical authenticity and institutional authorization depend on external custody/governance.");
        return json_response(
            all_ok ? 200 : 422, all_ok ? "OK" : "Unprocessable Entity", json::Value{std::move(combined)});
    }

    return error_json_response(
        404, "Not Found", "", KernelErrorCode::UnknownOperation, "Endpoint not found");
}

RestServer::RestServer(std::filesystem::path store_path) : router_(std::move(store_path)) {}

RestServer::~RestServer() {
    if (listen_fd_ >= 0) {
        ::close(listen_fd_);
        listen_fd_ = -1;
    }
}

std::expected<std::uint16_t, KernelError> RestServer::start(
    std::string_view host, std::uint16_t port) {
    if (listen_fd_ >= 0) {
        return bound_port_;
    }

    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return std::unexpected(KernelError{
            KernelErrorCode::IOError,
            std::format("Failed to create TCP socket: {}", std::strerror(errno)),
            ""});
    }

    const int opt = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (host == "0.0.0.0") {
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
    } else {
        const std::string host_str{host == "localhost" ? "127.0.0.1" : host};
        if (::inet_pton(AF_INET, host_str.c_str(), &addr.sin_addr) != 1) {
            ::close(fd);
            return std::unexpected(KernelError{
                KernelErrorCode::InvalidParameter,
                std::format("Invalid IPv4 bind address '{}'", host),
                std::string(host)});
        }
    }

    if (::bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
        const int err = errno;
        ::close(fd);
        return std::unexpected(KernelError{
            KernelErrorCode::IOError,
            std::format("Failed to bind {}:{}: {}", host, port, std::strerror(err)),
            ""});
    }

    if (::listen(fd, 64) != 0) {
        const int err = errno;
        ::close(fd);
        return std::unexpected(KernelError{
            KernelErrorCode::IOError,
            std::format("Failed to listen on socket: {}", std::strerror(err)),
            ""});
    }

    sockaddr_in bound{};
    socklen_t bound_len = sizeof(bound);
    if (::getsockname(fd, reinterpret_cast<sockaddr*>(&bound), &bound_len) != 0) {
        ::close(fd);
        return std::unexpected(KernelError{
            KernelErrorCode::IOError, "Failed to inspect bound socket port", ""});
    }

    listen_fd_ = fd;
    bound_port_ = ntohs(bound.sin_port);
    stop_requested_.store(false);
    return bound_port_;
}

void RestServer::serve_loop() {
    if (listen_fd_ < 0) {
        return;
    }

    while (!stop_requested_.load()) {
        pollfd pfd{};
        pfd.fd = listen_fd_;
        pfd.events = POLLIN;
        const int ready = ::poll(&pfd, 1, 100);
        if (ready < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (ready == 0 || (pfd.revents & POLLIN) == 0) {
            continue;
        }

        sockaddr_in client_addr{};
        socklen_t client_len = sizeof(client_addr);
        const int client_fd =
            ::accept(listen_fd_, reinterpret_cast<sockaddr*>(&client_addr), &client_len);
        if (client_fd < 0) {
            if (errno == EINTR) continue;
            break;
        }

        timeval tv{};
        tv.tv_sec = 5;
        tv.tv_usec = 0;
        ::setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        ::setsockopt(client_fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

        auto req = read_http_request(client_fd);
        HttpResponse resp;
        if (!req) {
            resp = error_json_response(
                req.error().first, "Error", "", KernelErrorCode::InvalidParameter, req.error().second);
        } else {
            resp = router_.handle(*req);
        }
        const auto wire = serialize_http_response(resp);
        (void)send_all(client_fd, wire);
        ::close(client_fd);
    }
}

void RestServer::request_stop() noexcept {
    stop_requested_.store(true);
}

std::expected<HttpResponse, std::string> http_request_localhost(
    std::uint16_t port, const HttpRequest& req) {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return std::unexpected(std::format("socket() failed: {}", std::strerror(errno)));
    }

    timeval tv{};
    tv.tv_sec = 5;
    tv.tv_usec = 0;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

    if (::connect(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
        const std::string err = std::strerror(errno);
        ::close(fd);
        return std::unexpected(std::format("connect(127.0.0.1:{}) failed: {}", port, err));
    }

    std::string wire = std::format("{} {} HTTP/1.1\r\n", req.method, req.target);
    wire += std::format("Host: 127.0.0.1:{}\r\n", port);
    wire += "Connection: close\r\n";
    if (!req.body.empty()) {
        wire += "Content-Type: application/json\r\n";
        wire += std::format("Content-Length: {}\r\n", req.body.size());
    }
    for (const auto& [k, v] : req.headers) {
        wire += std::format("{}: {}\r\n", k, v);
    }
    wire += "\r\n";
    wire += req.body;

    if (!send_all(fd, wire)) {
        ::close(fd);
        return std::unexpected("Failed to send HTTP request");
    }

    std::string raw;
    std::array<char, 4096> buf{};
    while (true) {
        const ssize_t n = ::recv(fd, buf.data(), buf.size(), 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            ::close(fd);
            return std::unexpected(std::format("recv() failed: {}", std::strerror(errno)));
        }
        if (n == 0) break;
        raw.append(buf.data(), static_cast<std::size_t>(n));
    }
    ::close(fd);

    const auto hdr_end = raw.find("\r\n\r\n");
    if (hdr_end == std::string::npos) {
        return std::unexpected("Malformed HTTP response from server");
    }
    const std::string_view head_view(raw.data(), hdr_end);
    const auto first_crlf = head_view.find("\r\n");
    const auto status_line =
        (first_crlf == std::string_view::npos) ? head_view : head_view.substr(0, first_crlf);
    const auto sp1 = status_line.find(' ');
    if (sp1 == std::string_view::npos) {
        return std::unexpected("Malformed HTTP status line");
    }
    const auto sp2 = status_line.find(' ', sp1 + 1);
    const auto code_sv = (sp2 == std::string_view::npos)
                             ? status_line.substr(sp1 + 1)
                             : status_line.substr(sp1 + 1, sp2 - sp1 - 1);
    int status_code = 0;
    const auto [ptr, ec] = std::from_chars(code_sv.data(), code_sv.data() + code_sv.size(), status_code);
    if (ec != std::errc{} || ptr != code_sv.data() + code_sv.size()) {
        return std::unexpected("Invalid HTTP status code");
    }

    HttpResponse resp;
    resp.status = status_code;
    if (sp2 != std::string_view::npos) {
        resp.reason = std::string(status_line.substr(sp2 + 1));
    }
    std::size_t line_start = (first_crlf == std::string_view::npos) ? head_view.size() : (first_crlf + 2);
    while (line_start < head_view.size()) {
        const auto next_crlf = head_view.find("\r\n", line_start);
        const auto line = (next_crlf == std::string_view::npos)
                              ? head_view.substr(line_start)
                              : head_view.substr(line_start, next_crlf - line_start);
        if (const auto colon = line.find(':'); colon != std::string_view::npos) {
            auto key = to_lower_ascii(line.substr(0, colon));
            auto val = line.substr(colon + 1);
            while (!val.empty() && (val.front() == ' ' || val.front() == '\t')) val.remove_prefix(1);
            resp.headers.insert_or_assign(std::move(key), std::string(val));
        }
        if (next_crlf == std::string_view::npos) break;
        line_start = next_crlf + 2;
    }
    resp.body = raw.substr(hdr_end + 4);
    return resp;
}

}  // namespace rrsk::rest
