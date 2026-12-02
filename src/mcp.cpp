#include "rrsk/mcp.hpp"
#include "rrsk/contract.hpp"
#include "rrsk/json.hpp"
#include "rrsk/persistence.hpp"

#include <format>
#include <vector>

namespace rrsk::mcp {
namespace {

struct ToolSpec {
    std::string_view mcp_name;
    std::string_view contract_op;
    std::string_view description;
    std::vector<std::string_view> required_fields;
};

[[nodiscard]] const std::vector<ToolSpec>& tool_catalog() {
    static const std::vector<ToolSpec> catalog = {
        {"rrsk_create_space", "create_space", "Constitute a new representation space at r0.", {"space_id", "provenance"}},
        {"rrsk_register_materiality", "register_materiality", "Register grounding materiality in a space.", {"space_id", "kind", "locator", "digest", "provenance"}},
        {"rrsk_constitute_identity", "constitute_identity", "Constitute a persistent identity grounded in materiality.", {"space_id", "provenance"}},
        {"rrsk_characterize", "characterize", "Attach an open-dimension descriptor to an existing resource.", {"space_id", "target_id", "dimension", "value", "provenance"}},
        {"rrsk_relate", "relate", "Create an open-kind directed relation between two resources.", {"space_id", "kind", "source_id", "target_id", "provenance"}},
        {"rrsk_define_context", "define_context", "Define an explicit context over existing resources.", {"space_id", "kind", "member_ids", "provenance"}},
        {"rrsk_transition_status", "transition_status", "Transition epistemic status (active/superseded/contested/retracted) of a mutable resource.", {"space_id", "target_id", "new_status", "provenance"}},
        {"rrsk_compose_spaces", "compose_spaces", "Compose >= 2 representation states into a new space preserving identity, provenance, and origins.", {"new_space_id", "constituent_state_ids", "provenance"}},
        {"rrsk_correspond", "correspond", "Assert an explicit cross-state correspondence between two resources.", {"space_id", "kind", "left_state_id", "left_resource_id", "right_state_id", "right_resource_id", "provenance"}},
        {"rrsk_list_spaces", "list_spaces", "List all representation spaces and their head revisions.", {}},
        {"rrsk_get_state", "get_state", "Inspect a RepresentationState by state_id or space_id head.", {}},
        {"rrsk_get_trajectory", "get_trajectory", "Inspect the full immutable state trajectory of a space.", {"space_id"}},
        {"rrsk_trace_provenance", "trace_provenance", "Trace provenance, resolved materialities, and origins of a resource.", {"state_id", "resource_id"}},
        {"rrsk_project_constituent", "project_constituent", "Project resource IDs contributed by origin_space_id inside a composed state.", {"composed_state_id", "origin_space_id"}},
        {"rrsk_verify_invariants", "verify_invariants", "Verify all 9 founding invariants across the store.", {}},
        {"rrsk_verify_replay", "verify_replay", "Verify bit-for-bit deterministic replay over transition_log.", {}},
        {"rrsk_export_space_bundle", "export_space_bundle", "Export a self-contained portable SpaceBundle with transitive causal closure.", {"space_id"}},
        {"rrsk_import_space_bundle", "import_space_bundle", "Verify and atomically import a portable SpaceBundle into this store.", {"bundle"}},
        {"rrsk_list_migrations", "list_migrations", "List format/digest migration records and their cryptographic state correspondences.", {}},
    };
    return catalog;
}

[[nodiscard]] json::Value make_tool_schema(const ToolSpec& spec) {
    json::Array req;
    for (const auto f : spec.required_fields) {
        req.emplace_back(std::string(f));
    }
    json::Object schema;
    schema.emplace("additionalProperties", true);
    schema.emplace("properties", json::Object{});
    if (!req.empty()) {
        schema.emplace("required", json::Value{std::move(req)});
    }
    schema.emplace("type", "object");

    json::Object tool;
    tool.emplace("description", std::string(spec.description));
    tool.emplace("inputSchema", json::Value{std::move(schema)});
    tool.emplace("name", std::string(spec.mcp_name));
    return json::Value{std::move(tool)};
}

[[nodiscard]] std::string rpc_result(const json::Value& id, json::Value result) {
    json::Object resp;
    resp.emplace("id", id);
    resp.emplace("jsonrpc", "2.0");
    resp.emplace("result", std::move(result));
    return json::dump(json::Value{std::move(resp)}, false);
}

[[nodiscard]] std::string rpc_error(const json::Value& id, int code, std::string message) {
    json::Object err;
    err.emplace("code", code);
    err.emplace("message", std::move(message));

    json::Object resp;
    resp.emplace("error", json::Value{std::move(err)});
    resp.emplace("id", id);
    resp.emplace("jsonrpc", "2.0");
    return json::dump(json::Value{std::move(resp)}, false);
}

[[nodiscard]] json::Value make_tool_text_result(std::string text, bool is_error) {
    json::Object item;
    item.emplace("text", std::move(text));
    item.emplace("type", "text");

    json::Array content;
    content.emplace_back(std::move(item));

    json::Object out;
    out.emplace("content", json::Value{std::move(content)});
    out.emplace("isError", is_error);
    return json::Value{std::move(out)};
}

}  // namespace

McpServer::McpServer(std::filesystem::path store_path) : store_path_(std::move(store_path)) {}

std::optional<std::string> McpServer::handle_message(std::string_view json_line) {
    auto parsed = json::parse(json_line);
    if (!parsed) {
        return rpc_error(json::Value{nullptr}, -32700, std::format("Parse error: {}", parsed.error()));
    }

    const auto* obj = parsed->as_object();
    if (!obj) {
        return rpc_error(json::Value{nullptr}, -32600, "Invalid JSON-RPC request: expected object");
    }

    const auto id_it = obj->find("id");
    const bool has_id = (id_it != obj->end());
    const json::Value req_id = has_id ? id_it->second : json::Value{nullptr};

    const auto jrpc_it = obj->find("jsonrpc");
    const auto meth_it = obj->find("method");
    if (jrpc_it == obj->end() || jrpc_it->second.as_string() != "2.0" ||
        meth_it == obj->end() || !meth_it->second.as_string()) {
        if (!has_id) {
            return std::nullopt;
        }
        return rpc_error(req_id, -32600, "Invalid JSON-RPC 2.0 request envelope");
    }

    const std::string method{*meth_it->second.as_string()};
    const json::Object empty_params;
    const json::Object* params = &empty_params;
    if (const auto p_it = obj->find("params"); p_it != obj->end() && !p_it->second.is_null()) {
        if (!p_it->second.is_object()) {
            if (!has_id) return std::nullopt;
            return rpc_error(req_id, -32602, "JSON-RPC 'params' must be an object");
        }
        params = p_it->second.as_object();
    }

    // Notifications produce no response
    if (!has_id || method.starts_with("notifications/")) {
        return std::nullopt;
    }

    if (method == "initialize") {
        std::string proto = "2024-11-05";
        if (const auto pv_it = params->find("protocolVersion"); pv_it != params->end()) {
            if (const auto s = pv_it->second.as_string()) {
                proto = std::string(*s);
            }
        }
        json::Object caps;
        caps.emplace("resources", json::Object{});
        caps.emplace("tools", json::Object{});

        json::Object info;
        info.emplace("name", "rrsk-mcp");
        info.emplace("version", "0.2.0");

        json::Object res;
        res.emplace("capabilities", json::Value{std::move(caps)});
        res.emplace("protocolVersion", std::move(proto));
        res.emplace("serverInfo", json::Value{std::move(info)});
        return rpc_result(req_id, json::Value{std::move(res)});
    }

    if (method == "ping") {
        return rpc_result(req_id, json::Value{json::Object{}});
    }

    if (method == "tools/list") {
        json::Array tools;
        for (const auto& spec : tool_catalog()) {
            tools.push_back(make_tool_schema(spec));
        }
        json::Object res;
        res.emplace("tools", json::Value{std::move(tools)});
        return rpc_result(req_id, json::Value{std::move(res)});
    }

    if (method == "tools/call") {
        const auto name_it = params->find("name");
        if (name_it == params->end() || !name_it->second.as_string()) {
            return rpc_error(req_id, -32602, "tools/call requires string 'name'");
        }
        const std::string_view tool_name = *name_it->second.as_string();
        std::string_view contract_op;
        for (const auto& spec : tool_catalog()) {
            if (spec.mcp_name == tool_name) {
                contract_op = spec.contract_op;
                break;
            }
        }
        if (contract_op.empty()) {
            return rpc_error(req_id, -32602, std::format("Unknown MCP tool '{}'", tool_name));
        }

        json::Value arguments{json::Object{}};
        if (const auto arg_it = params->find("arguments"); arg_it != params->end() && !arg_it->second.is_null()) {
            if (!arg_it->second.is_object()) {
                return rpc_error(req_id, -32602, "tools/call 'arguments' must be an object");
            }
            arguments = arg_it->second;
        }

        std::lock_guard lock(mu_);
        auto ks = load_store(store_path_);
        if (!ks) {
            return rpc_result(
                req_id,
                make_tool_text_result(
                    std::format("Store error [{}]: {}", to_string(ks.error().code), ks.error().message),
                    true));
        }

        json::Object contract_req;
        contract_req.emplace("contract", std::string(contract::kContractVersion));
        contract_req.emplace("op", std::string(contract_op));
        contract_req.emplace("params", std::move(arguments));

        const auto outcome = contract::execute_json(*ks, json::Value{std::move(contract_req)});
        if (outcome.ok && outcome.updated_state.has_value()) {
            if (auto saved = save_store(*outcome.updated_state, store_path_); !saved) {
                return rpc_result(
                    req_id,
                    make_tool_text_result(
                        std::format("Persistence error [{}]: {}",
                                    to_string(saved.error().code), saved.error().message),
                        true));
            }
        }
        return rpc_result(req_id, make_tool_text_result(json::dump(outcome.response, false), !outcome.ok));
    }

    if (method == "resources/list") {
        std::lock_guard lock(mu_);
        auto ks = load_store(store_path_);
        if (!ks) {
            return rpc_error(req_id, -32603, std::format("Failed to load store: {}", ks.error().message));
        }
        json::Array resources;
        for (const auto& [sid, sp] : ks->spaces) {
            auto add_res = [&](std::string uri, std::string name, std::string desc) {
                json::Object item;
                item.emplace("description", std::move(desc));
                item.emplace("mimeType", "application/json");
                item.emplace("name", std::move(name));
                item.emplace("uri", std::move(uri));
                resources.emplace_back(std::move(item));
            };
            add_res(
                std::format("rrsk://spaces/{}", sid),
                std::format("{} (head {})", sid, sp.head_state_id),
                "Current head RepresentationState snapshot");
            add_res(
                std::format("rrsk://spaces/{}/trajectory", sid),
                std::format("{} trajectory", sid),
                "Immutable revision trajectory of the representation space");
            add_res(
                std::format("rrsk://spaces/{}/bundle", sid),
                std::format("{} portable bundle", sid),
                "Self-contained portable SpaceBundle with transitive causal closure");
        }
        {
            json::Object mig_res;
            mig_res.emplace("description", "Auditable format and digest migration records");
            mig_res.emplace("mimeType", "application/json");
            mig_res.emplace("name", "Store migration records");
            mig_res.emplace("uri", "rrsk://migrations");
            resources.emplace_back(std::move(mig_res));
        }
        json::Object res;
        res.emplace("resources", json::Value{std::move(resources)});
        return rpc_result(req_id, json::Value{std::move(res)});
    }

    if (method == "resources/read") {
        const auto uri_it = params->find("uri");
        if (uri_it == params->end() || !uri_it->second.as_string()) {
            return rpc_error(req_id, -32602, "resources/read requires string 'uri'");
        }
        const std::string uri{*uri_it->second.as_string()};
        if (uri == "rrsk://migrations") {
            std::lock_guard lock(mu_);
            auto ks = load_store(store_path_);
            if (!ks) {
                return rpc_error(req_id, -32603, std::format("Failed to load store: {}", ks.error().message));
            }
            json::Object req;
            req.emplace("contract", std::string(contract::kContractVersion));
            req.emplace("op", "list_migrations");
            req.emplace("params", json::Object{});
            const auto outcome = contract::execute_json(*ks, json::Value{std::move(req)});
            const auto* res_val = outcome.response.find("result");
            json::Object item;
            item.emplace("mimeType", "application/json");
            item.emplace("text", json::dump(res_val ? *res_val : outcome.response, false));
            item.emplace("uri", uri);
            json::Array contents;
            contents.emplace_back(std::move(item));
            json::Object out;
            out.emplace("contents", json::Value{std::move(contents)});
            return rpc_result(req_id, json::Value{std::move(out)});
        }
        constexpr std::string_view kPrefix = "rrsk://spaces/";
        if (!uri.starts_with(kPrefix)) {
            return rpc_error(req_id, -32602, std::format("Unsupported resource URI '{}'", uri));
        }
        const std::string_view rest = std::string_view(uri).substr(kPrefix.size());
        std::string_view op = "get_state";
        std::string space_id;
        if (rest.ends_with("/trajectory")) {
            op = "get_trajectory";
            space_id = std::string(rest.substr(0, rest.size() - std::string_view("/trajectory").size()));
        } else if (rest.ends_with("/bundle")) {
            op = "export_space_bundle";
            space_id = std::string(rest.substr(0, rest.size() - std::string_view("/bundle").size()));
        } else {
            if (rest.find('/') != std::string_view::npos || rest.empty()) {
                return rpc_error(req_id, -32602, std::format("Malformed space resource URI '{}'", uri));
            }
            space_id = std::string(rest);
        }
        if (space_id.empty()) {
            return rpc_error(req_id, -32602, std::format("Empty space_id in URI '{}'", uri));
        }

        std::lock_guard lock(mu_);
        auto ks = load_store(store_path_);
        if (!ks) {
            return rpc_error(req_id, -32603, std::format("Failed to load store: {}", ks.error().message));
        }

        json::Object p;
        p.emplace("space_id", space_id);
        json::Object req;
        req.emplace("contract", std::string(contract::kContractVersion));
        req.emplace("op", std::string(op));
        req.emplace("params", json::Value{std::move(p)});

        const auto outcome = contract::execute_json(*ks, json::Value{std::move(req)});
        if (!outcome.ok) {
            return rpc_error(req_id, -32602, json::dump(outcome.response, false));
        }

        const auto* res_val = outcome.response.find("result");
        json::Object item;
        item.emplace("mimeType", "application/json");
        item.emplace("text", json::dump(res_val ? *res_val : outcome.response, false));
        item.emplace("uri", uri);

        json::Array contents;
        contents.emplace_back(std::move(item));
        json::Object out;
        out.emplace("contents", json::Value{std::move(contents)});
        return rpc_result(req_id, json::Value{std::move(out)});
    }

    return rpc_error(req_id, -32601, std::format("Method '{}' not found", method));
}

int McpServer::run_stdio(std::istream& in, std::ostream& out) {
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty()) {
            continue;
        }
        if (auto resp = handle_message(line); resp.has_value()) {
            out << *resp << '\n';
            out.flush();
        }
    }
    return 0;
}

}  // namespace rrsk::mcp

