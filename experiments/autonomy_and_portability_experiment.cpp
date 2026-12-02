#include "rrsk/bundle.hpp"
#include "rrsk/invariants.hpp"
#include "rrsk/json.hpp"
#include "rrsk/kernel.hpp"
#include "rrsk/mcp.hpp"
#include "rrsk/persistence.hpp"
#include "rrsk/rest.hpp"
#include "rrsk/sha256.hpp"

#include <filesystem>
#include <format>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace rrsk;

namespace {

void require(bool cond, std::string_view msg) {
    if (!cond) {
        throw std::runtime_error(std::string(msg));
    }
}

Provenance make_prov(
    std::vector<ResourceId> mats,
    std::string method,
    std::string elaborated_by,
    std::string authorized_by,
    std::string ts) {
    return Provenance{
        std::move(mats),
        std::move(method),
        std::move(elaborated_by),
        std::move(authorized_by),
        "",
        std::move(ts),
        {},
    };
}

KernelState must_apply(const KernelState& ks, const Operation& op) {
    auto res = Kernel::apply(ks, op);
    if (!res) {
        throw std::runtime_error(std::format(
            "Kernel::apply failed [{}]: {}", to_string(res.error().code), res.error().message));
    }
    return res->state;
}

json::Value parse_json_or_throw(std::string_view s, std::string_view ctx) {
    auto p = json::parse(s);
    if (!p) {
        throw std::runtime_error(std::format("JSON parse failed ({}): {}", ctx, p.error()));
    }
    return *p;
}

}  // namespace

int main() {
    const auto scratch = std::filesystem::temp_directory_path() / "rrsk_autonomy_portability_exp";
    std::error_code ec;
    std::filesystem::remove_all(scratch, ec);
    std::filesystem::create_directories(scratch, ec);

    try {
        std::cout << "=== Phase 1: Independent Constitution & Autonomous Bundle Export ===\n";

        // Store Alpha -> espaco_alpha
        KernelState store_alpha;
        store_alpha = must_apply(store_alpha, CreateSpaceOp{
            "espaco_alpha", {{"origem", "node_alpha"}},
            make_prov({}, "constituicao_local", "agente_alpha", "curadoria_alpha", "2026-12-01T18:00:00Z")});
        store_alpha = must_apply(store_alpha, RegisterMaterialityOp{
            "espaco_alpha", "mat_alpha_1", "documento", "urn:alpha:doc1", sha256_hex("Alpha corpus"), {},
            make_prov({}, "registro_local", "agente_alpha", "curadoria_alpha", "2026-12-01T18:01:00Z")});
        const auto pa = make_prov({"mat_alpha_1"}, "analise_alpha", "agente_alpha", "curadoria_alpha", "2026-12-01T18:02:00Z");
        store_alpha = must_apply(store_alpha, ConstituteIdentityOp{"espaco_alpha", "id_alpha_1", std::nullopt, {}, pa});
        store_alpha = must_apply(store_alpha, CharacterizeOp{
            "espaco_alpha", "desc_alpha_1", "id_alpha_1", "tema", "Autonomia estrutural",
            std::nullopt, std::nullopt, {}, pa});

        const auto alpha_head = Kernel::get_head_state(store_alpha, "espaco_alpha").value();
        const auto bundle_alpha_path = scratch / "espaco_alpha.bundle.json";
        const auto bundle_alpha = export_space_bundle(store_alpha, "espaco_alpha").value();
        require(save_space_bundle(bundle_alpha, bundle_alpha_path).has_value(), "save bundle alpha failed");
        require(load_space_bundle(bundle_alpha_path).has_value(), "load/verify bundle alpha failed");

        // Store Beta -> espaco_beta
        KernelState store_beta;
        store_beta = must_apply(store_beta, CreateSpaceOp{
            "espaco_beta", {{"origem", "node_beta"}},
            make_prov({}, "constituicao_local", "agente_beta", "curadoria_beta", "2026-12-01T19:00:00Z")});
        store_beta = must_apply(store_beta, RegisterMaterialityOp{
            "espaco_beta", "mat_beta_1", "observacao", "urn:beta:obs1", sha256_hex("Beta corpus"), {},
            make_prov({}, "registro_local", "agente_beta", "curadoria_beta", "2026-12-01T19:01:00Z")});
        const auto pb = make_prov({"mat_beta_1"}, "analise_beta", "agente_beta", "curadoria_beta", "2026-12-01T19:02:00Z");
        store_beta = must_apply(store_beta, ConstituteIdentityOp{"espaco_beta", "id_beta_1", std::nullopt, {}, pb});
        store_beta = must_apply(store_beta, CharacterizeOp{
            "espaco_beta", "desc_beta_1", "id_beta_1", "mecanismo", "Portabilidade verificavel",
            std::nullopt, std::nullopt, {}, pb});

        const auto beta_head = Kernel::get_head_state(store_beta, "espaco_beta").value();
        const auto bundle_beta_path = scratch / "espaco_beta.bundle.json";
        const auto bundle_beta = export_space_bundle(store_beta, "espaco_beta").value();
        require(save_space_bundle(bundle_beta, bundle_beta_path).has_value(), "save bundle beta failed");
        require(load_space_bundle(bundle_beta_path).has_value(), "load/verify bundle beta failed");

        std::cout << std::format(
            "  OK: alpha_digest={}, beta_digest={}\n",
            alpha_head->state_digest, beta_head->state_digest);

        std::cout << "=== Phase 2: Live REST API Server (Store Gamma) Import, Compose & Export ===\n";
        const auto store_gamma_path = scratch / "store_gamma.json";
        require(save_store(KernelState{}, store_gamma_path).has_value(), "init store gamma failed");

        rest::RestServer server(store_gamma_path);
        const auto port_res = server.start("127.0.0.1", 0);
        require(port_res.has_value(), "RestServer::start failed");
        const std::uint16_t port = *port_res;

        std::jthread server_thread([&](std::stop_token) { server.serve_loop(); });

        auto http_call = [&](std::string method, std::string target, std::string body = "") {
            auto r = rest::http_request_localhost(
                port, rest::HttpRequest{std::move(method), std::move(target), {}, std::move(body)});
            require(r.has_value(), r ? "" : r.error());
            return *r;
        };

        const auto health = http_call("GET", "/health");
        require(health.status == 200, "GET /health must return 200");

        const auto imp_a = http_call(
            "POST", "/v0.1/bundles/import", json::dump(to_json(bundle_alpha), false));
        require(imp_a.status == 200, "Import bundle alpha via REST must return 200");
        const auto imp_a_json = parse_json_or_throw(imp_a.body, "imp_a");
        require(imp_a_json.find("result")->find("state_digest")->as_string() == alpha_head->state_digest,
                "Store Gamma alpha state_digest must be bit-for-bit identical to Store Alpha");

        const auto imp_b = http_call(
            "POST", "/v0.1/bundles/import", json::dump(to_json(bundle_beta), false));
        require(imp_b.status == 200, "Import bundle beta via REST must return 200");
        const auto imp_b_json = parse_json_or_throw(imp_b.body, "imp_b");
        require(imp_b_json.find("result")->find("state_digest")->as_string() == beta_head->state_digest,
                "Store Gamma beta state_digest must be bit-for-bit identical to Store Beta");

        const std::string compose_body = json::dump(json::Value{json::Object{
            {"constituent_state_ids", json::Array{alpha_head->state_id, beta_head->state_id}},
            {"new_space_id", "espaco_gamma_ab"},
            {"provenance", to_json(make_prov({}, "composicao_rest", "gateway", "curadoria_gamma", "2026-12-01T20:00:00Z"))},
        }}, false);
        const auto comp_resp = http_call("POST", "/v0.1/compose", compose_body);
        require(comp_resp.status == 201, "POST /v0.1/compose must return 201");

        const std::string corr_body = json::dump(json::Value{json::Object{
            {"id", "corr_gamma_1"},
            {"kind", "complementa"},
            {"left_resource_id", "id_alpha_1"},
            {"left_state_id", alpha_head->state_id},
            {"provenance", to_json(make_prov({"mat_alpha_1", "mat_beta_1"}, "articulacao_rest", "gateway", "curadoria_gamma", "2026-12-01T20:01:00Z"))},
            {"right_resource_id", "id_beta_1"},
            {"right_state_id", beta_head->state_id},
        }}, false);
        const auto corr_resp = http_call("POST", "/v0.1/spaces/espaco_gamma_ab/correspondences", corr_body);
        require(corr_resp.status == 201, "POST correspondence via REST must return 201");

        const auto verify_resp = http_call("GET", "/v0.1/verify");
        require(verify_resp.status == 200, "GET /v0.1/verify must return 200");
        const auto verify_json = parse_json_or_throw(verify_resp.body, "verify_resp");
        require(verify_json.find("ok")->as_bool() == true, "REST /v0.1/verify ok must be true");

        const auto gamma_bundle_resp = http_call("GET", "/v0.1/spaces/espaco_gamma_ab/bundle");
        require(gamma_bundle_resp.status == 200, "GET /v0.1/spaces/espaco_gamma_ab/bundle must return 200");
        const auto gamma_bundle_env = parse_json_or_throw(gamma_bundle_resp.body, "gamma_bundle");
        const auto* gamma_bundle_val = gamma_bundle_env.find("result");
        require(gamma_bundle_val != nullptr, "REST bundle export missing result");

        server.request_stop();
        server_thread.join();
        std::cout << "  OK: Store Gamma imported alpha & beta with identical digests, composed & exported over HTTP\n";

        std::cout << "=== Phase 3: MCP Stdio Server (Store Delta) Import, Resources & Projection ===\n";
        const auto store_delta_path = scratch / "store_delta.json";
        require(save_store(KernelState{}, store_delta_path).has_value(), "init store delta failed");

        mcp::McpServer mcp_srv(store_delta_path);

        auto rpc = [&](const std::string& req_json) -> json::Value {
            auto resp = mcp_srv.handle_message(req_json);
            require(resp.has_value(), "Expected JSON-RPC response");
            return parse_json_or_throw(*resp, "mcp_resp");
        };

        const auto init_resp = rpc(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2024-11-05"}})");
        require(init_resp.find("result") != nullptr, "MCP initialize must succeed");

        const auto notif_resp = mcp_srv.handle_message(R"({"jsonrpc":"2.0","method":"notifications/initialized"})");
        require(!notif_resp.has_value(), "MCP notification must not return a response");

        const auto tools_resp = rpc(R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})");
        require(tools_resp.find("result")->find("tools")->as_array()->size() == 19,
                "MCP tools/list must expose all 19 kernel tools");

        const std::string import_call = json::dump(json::Value{json::Object{
            {"id", 3},
            {"jsonrpc", "2.0"},
            {"method", "tools/call"},
            {"params", json::Object{
                {"arguments", json::Object{{"bundle", *gamma_bundle_val}}},
                {"name", "rrsk_import_space_bundle"},
            }},
        }}, false);
        const auto imp_delta = rpc(import_call);
        require(imp_delta.find("result")->find("isError")->as_bool() == false,
                "MCP rrsk_import_space_bundle must succeed");

        const auto res_list = rpc(R"({"jsonrpc":"2.0","id":4,"method":"resources/list"})");
        require(res_list.find("result")->find("resources")->as_array()->size() == 10,
                "3 spaces x 3 resource templates + rrsk://migrations must expose 10 MCP resources in Store Delta");

        const auto res_read = rpc(R"({"jsonrpc":"2.0","id":5,"method":"resources/read","params":{"uri":"rrsk://spaces/espaco_gamma_ab"}})");
        require(res_read.find("result")->find("contents")->as_array()->size() == 1,
                "MCP resources/read must return composed head state");

        const auto proj_call = rpc(R"({"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":"rrsk_project_constituent","arguments":{"composed_state_id":"espaco_gamma_ab@r1","origin_space_id":"espaco_alpha"}}})");
        require(proj_call.find("result")->find("isError")->as_bool() == false,
                "MCP project_constituent must succeed");

        const auto ver_inv_call = rpc(R"({"jsonrpc":"2.0","id":7,"method":"tools/call","params":{"name":"rrsk_verify_invariants","arguments":{}}})");
        require(ver_inv_call.find("result")->find("isError")->as_bool() == false,
                "MCP verify_invariants must succeed");

        const auto ver_rep_call = rpc(R"({"jsonrpc":"2.0","id":8,"method":"tools/call","params":{"name":"rrsk_verify_replay","arguments":{}}})");
        require(ver_rep_call.find("result")->find("isError")->as_bool() == false,
                "MCP verify_replay must succeed");

        const auto delta_loaded = load_store(store_delta_path).value();
        require(delta_loaded.states.at(alpha_head->state_id)->state_digest == alpha_head->state_digest,
                "Store Delta alpha digest must match Store Alpha");
        require(delta_loaded.states.at(beta_head->state_id)->state_digest == beta_head->state_digest,
                "Store Delta beta digest must match Store Beta");
        const auto gamma_loaded = load_store(store_gamma_path).value();
        require(delta_loaded.states.at("espaco_gamma_ab@r1")->state_digest ==
                    gamma_loaded.states.at("espaco_gamma_ab@r1")->state_digest,
                "Store Delta composed state digest must match Store Gamma");

        std::cout << "  OK: Store Delta imported composed closure via MCP with identical SHA-256 digests across all 4 stores\n";

        std::cout << "=== Phase 4: Negative Portability Controls & Idempotency ===\n";
        // 1. Tampered bundle rejected atomically
        auto tampered = bundle_alpha;
        tampered.payload.states.begin()->second.get();
        auto cloned_payload_json = to_json(tampered);
        auto raw_str = json::dump(cloned_payload_json, false);
        const auto pos = raw_str.find("Autonomia estrutural");
        require(pos != std::string::npos, "Expected descriptor value in bundle JSON");
        raw_str.replace(pos, 20, "Autonomia adulterada");
        auto parsed_tampered = space_bundle_from_json(parse_json_or_throw(raw_str, "tampered")).value();
        auto tam_res = import_space_bundle(delta_loaded, parsed_tampered);
        require(!tam_res.has_value() && tam_res.error().code == KernelErrorCode::InvariantViolation,
                "Tampered bundle must be rejected with InvariantViolation");

        // 2. Conflicting space_id with divergent history rejected with CompositionConflict
        KernelState conflict_src;
        conflict_src = must_apply(conflict_src, CreateSpaceOp{
            "espaco_alpha", {},
            make_prov({}, "divergente", "outro", "curadoria_x", "2026-12-01T21:00:00Z")});
        const auto conflict_bundle = export_space_bundle(conflict_src, "espaco_alpha").value();
        auto conf_res = import_space_bundle(delta_loaded, conflict_bundle);
        require(!conf_res.has_value() && conf_res.error().code == KernelErrorCode::CompositionConflict,
                "Divergent bundle for existing space must fail with CompositionConflict");

        // 3. Idempotent re-import succeeds with 0 applied transitions
        auto idem_res = import_space_bundle(delta_loaded, bundle_alpha);
        require(idem_res.has_value() && idem_res->applied_transitions == 0 && idem_res->skipped_identical_states > 0,
                "Idempotent re-import must skip identical states without applying duplicate transitions");

        std::cout << "  OK: Tamper rejection, conflict rejection, and idempotent re-import verified\n";
        std::cout << "AUTONOMY AND PORTABILITY EXPERIMENT PASSED\n";

        std::filesystem::remove_all(scratch, ec);
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "EXPERIMENT FAILED: " << ex.what() << "\n";
        std::filesystem::remove_all(scratch, ec);
        return 1;
    }
}

