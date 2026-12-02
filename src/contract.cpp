#include "rrsk/contract.hpp"
#include "rrsk/bundle.hpp"
#include "rrsk/invariants.hpp"
#include "rrsk/kernel.hpp"
#include "rrsk/operations.hpp"

#include <format>

namespace rrsk::contract {
namespace {

[[nodiscard]] ContractResult make_error(
    std::string_view op_name, KernelErrorCode code, std::string message, std::string detail = "") {
    json::Object err;
    err.emplace("code", std::string(to_string(code)));
    err.emplace("detail", std::move(detail));
    err.emplace("message", std::move(message));

    json::Object env;
    env.emplace("contract", std::string(kContractVersion));
    env.emplace("error", json::Value{std::move(err)});
    env.emplace("ok", false);
    env.emplace("op", std::string(op_name));
    return ContractResult{json::Value{std::move(env)}, std::nullopt, false};
}

[[nodiscard]] ContractResult make_error(std::string_view op_name, const KernelError& err) {
    return make_error(op_name, err.code, err.message, err.detail);
}

[[nodiscard]] ContractResult make_success(
    std::string_view op_name, json::Value result, std::optional<KernelState> updated = std::nullopt) {
    json::Object env;
    env.emplace("contract", std::string(kContractVersion));
    env.emplace("ok", true);
    env.emplace("op", std::string(op_name));
    env.emplace("result", std::move(result));
    return ContractResult{json::Value{std::move(env)}, std::move(updated), true};
}

[[nodiscard]] std::optional<std::string> opt_string_param(
    const json::Object& params, std::string_view key) {
    const auto it = params.find(std::string(key));
    if (it == params.end() || it->second.is_null()) {
        return std::nullopt;
    }
    if (const auto s = it->second.as_string()) {
        return std::string(*s);
    }
    return std::nullopt;
}

}  // namespace

ContractResult execute_json(const KernelState& state, const json::Value& request) {
    const auto* req_obj = request.as_object();
    if (!req_obj) {
        return make_error("", KernelErrorCode::InvalidParameter, "Contract request must be a JSON object");
    }

    const auto contract_it = req_obj->find("contract");
    if (contract_it == req_obj->end()) {
        return make_error("", KernelErrorCode::UnsupportedContractVersion, "Missing 'contract' version field");
    }
    const auto contract_str = contract_it->second.as_string();
    if (!contract_str || *contract_str != kContractVersion) {
        return make_error(
            "",
            KernelErrorCode::UnsupportedContractVersion,
            std::format("Expected contract version '{}'", kContractVersion),
            contract_str ? std::string(*contract_str) : "");
    }

    const auto op_it = req_obj->find("op");
    if (op_it == req_obj->end() || !op_it->second.as_string()) {
        return make_error("", KernelErrorCode::UnknownOperation, "Missing or non-string 'op' field");
    }
    const std::string op_name{*op_it->second.as_string()};

    json::Object empty_params;
    const json::Object* params_obj = &empty_params;
    json::Value params_val{json::Object{}};
    if (const auto p_it = req_obj->find("params"); p_it != req_obj->end()) {
        if (!p_it->second.is_object()) {
            return make_error(op_name, KernelErrorCode::InvalidParameter, "'params' must be a JSON object");
        }
        params_val = p_it->second;
        params_obj = p_it->second.as_object();
    }

    // Read operations
    if (op_name == "list_spaces") {
        json::Array arr;
        for (const auto& [sid, sp] : state.spaces) {
            json::Object item;
            item.emplace("head_state_id", sp.head_state_id);
            item.emplace("revisions", static_cast<std::int64_t>(sp.history.size()));
            item.emplace("space_id", sp.space_id);
            arr.emplace_back(std::move(item));
        }
        json::Object res;
        res.emplace("spaces", json::Value{std::move(arr)});
        return make_success(op_name, json::Value{std::move(res)});
    }

    if (op_name == "get_state") {
        const auto stid = opt_string_param(*params_obj, "state_id");
        const auto spid = opt_string_param(*params_obj, "space_id");
        std::expected<std::shared_ptr<const RepresentationState>, KernelError> got;
        if (stid.has_value()) {
            got = Kernel::get_state(state, *stid);
        } else if (spid.has_value()) {
            got = Kernel::get_head_state(state, *spid);
        } else {
            return make_error(
                op_name, KernelErrorCode::InvalidParameter, "get_state requires 'state_id' or 'space_id'");
        }
        if (!got) {
            return make_error(op_name, got.error());
        }
        return make_success(op_name, to_json(**got));
    }

    if (op_name == "get_trajectory") {
        const auto spid = opt_string_param(*params_obj, "space_id");
        if (!spid.has_value()) {
            return make_error(op_name, KernelErrorCode::InvalidParameter, "get_trajectory requires 'space_id'");
        }
        auto traj = Kernel::get_trajectory(state, *spid);
        if (!traj) {
            return make_error(op_name, traj.error());
        }
        json::Array arr;
        arr.reserve(traj->size());
        for (const auto& st : *traj) {
            json::Object item;
            item.emplace("operation", st->transition.operation);
            item.emplace("revision", static_cast<std::int64_t>(st->revision));
            item.emplace("state_digest", st->state_digest);
            item.emplace("state_id", st->state_id);
            item.emplace("transition_seq", static_cast<std::int64_t>(st->transition.sequence));
            arr.emplace_back(std::move(item));
        }
        json::Object res;
        res.emplace("space_id", *spid);
        res.emplace("trajectory", json::Value{std::move(arr)});
        return make_success(op_name, json::Value{std::move(res)});
    }

    if (op_name == "trace_provenance") {
        const auto stid = opt_string_param(*params_obj, "state_id");
        const auto rid = opt_string_param(*params_obj, "resource_id");
        if (!stid.has_value() || !rid.has_value()) {
            return make_error(
                op_name,
                KernelErrorCode::InvalidParameter,
                "trace_provenance requires 'state_id' and 'resource_id'");
        }
        auto trace = Kernel::trace_provenance(state, *stid, *rid);
        if (!trace) {
            return make_error(op_name, trace.error());
        }
        json::Array mats;
        for (const auto& m : trace->resolved_materialities) {
            mats.push_back(to_json(m));
        }
        json::Array origs;
        for (const auto& o : trace->origins) {
            origs.push_back(to_json(o));
        }
        json::Object res;
        res.emplace("kind", std::string(to_string(trace->kind)));
        res.emplace("origins", json::Value{std::move(origs)});
        res.emplace("provenance", to_json(trace->provenance));
        res.emplace("resolved_materialities", json::Value{std::move(mats)});
        res.emplace("resource_id", trace->resource_id);
        res.emplace("state_id", trace->state_id);
        return make_success(op_name, json::Value{std::move(res)});
    }

    if (op_name == "project_constituent") {
        const auto cstid = opt_string_param(*params_obj, "composed_state_id");
        const auto ospid = opt_string_param(*params_obj, "origin_space_id");
        if (!cstid.has_value() || !ospid.has_value()) {
            return make_error(
                op_name,
                KernelErrorCode::InvalidParameter,
                "project_constituent requires 'composed_state_id' and 'origin_space_id'");
        }
        auto projected = Kernel::project_constituent(state, *cstid, *ospid);
        if (!projected) {
            return make_error(op_name, projected.error());
        }
        json::Array rids;
        for (const auto& rid : *projected) {
            rids.emplace_back(rid);
        }
        json::Object res;
        res.emplace("composed_state_id", *cstid);
        res.emplace("origin_space_id", *ospid);
        res.emplace("resource_ids", json::Value{std::move(rids)});
        return make_success(op_name, json::Value{std::move(res)});
    }

    if (op_name == "verify_invariants") {
        const auto report = verify_invariants(state);
        auto payload = to_json(report);
        auto* obj = payload.as_object();
        obj->emplace("digest_scheme", std::string(to_string(state.digest_scheme)));
        obj->emplace("migrations_count", static_cast<std::int64_t>(state.migrations.size()));
        obj->emplace("store_format", state.store_format);
        obj->emplace(
            "verification_scope",
            "Cryptographic and structural consistency verified; external historical authenticity and institutional authorization depend on external custody/governance.");
        return make_success(op_name, payload);
    }

    if (op_name == "verify_replay") {
        const auto replay = Kernel::verify_replay_predictability(state);
        if (!replay) {
            return make_error(op_name, replay.error());
        }
        json::Object res;
        res.emplace("deterministic_replay_ok", *replay);
        res.emplace("digest_scheme", std::string(to_string(state.digest_scheme)));
        res.emplace("store_format", state.store_format);
        res.emplace("transitions_replayed", static_cast<std::int64_t>(state.transition_log.size()));
        return make_success(op_name, json::Value{std::move(res)});
    }

    if (op_name == "list_migrations") {
        json::Array arr;
        arr.reserve(state.migrations.size());
        for (const auto& mr : state.migrations) {
            arr.push_back(to_json(mr));
        }
        json::Object res;
        res.emplace("digest_scheme", std::string(to_string(state.digest_scheme)));
        res.emplace("migrations", json::Value{std::move(arr)});
        res.emplace("store_format", state.store_format);
        res.emplace(
            "verification_scope",
            "Migration records prove cryptographic digest continuity under original sequences; external authenticity relies on source archive custody.");
        return make_success(op_name, json::Value{std::move(res)});
    }

    if (op_name == "export_space_bundle") {
        const auto spid = opt_string_param(*params_obj, "space_id");
        if (!spid.has_value()) {
            return make_error(
                op_name, KernelErrorCode::InvalidParameter, "export_space_bundle requires 'space_id'");
        }
        auto bundle = export_space_bundle(state, *spid);
        if (!bundle) {
            return make_error(op_name, bundle.error());
        }
        return make_success(op_name, to_json(*bundle));
    }

    if (op_name == "import_space_bundle") {
        if (state.store_format != kStoreFormatV2 || state.digest_scheme != DigestScheme::V2_Intrinsic) {
            return make_error(
                op_name,
                KernelErrorCode::MigrationRequired,
                std::format("Store uses legacy format '{}' ({}); explicit migration via 'rrsk migrate-store' is required before mutating",
                            state.store_format, to_string(state.digest_scheme)));
        }
        const auto bundle_it = params_obj->find("bundle");
        if (bundle_it == params_obj->end() || !bundle_it->second.is_object()) {
            return make_error(
                op_name,
                KernelErrorCode::InvalidParameter,
                "import_space_bundle requires 'bundle' object");
        }
        auto bundle = space_bundle_from_json(bundle_it->second);
        if (!bundle) {
            return make_error(op_name, bundle.error());
        }
        auto imported = import_space_bundle(state, *bundle);
        if (!imported) {
            return make_error(op_name, imported.error());
        }
        const auto& head_digest =
            imported->state.states.at(imported->head_state_id)->state_digest;
        json::Object res;
        res.emplace("applied_transitions", static_cast<std::int64_t>(imported->applied_transitions));
        res.emplace("head_state_id", imported->head_state_id);
        res.emplace("root_space_id", imported->root_space_id);
        res.emplace(
            "skipped_identical_states", static_cast<std::int64_t>(imported->skipped_identical_states));
        res.emplace("state_digest", head_digest);
        return make_success(op_name, json::Value{std::move(res)}, std::move(imported->state));
    }

    // Write operations: guard against silent mutation of legacy rrsk-store/0.1 stores
    auto parsed_op = operation_from_json(op_name, params_val);
    if (!parsed_op) {
        return make_error(op_name, parsed_op.error());
    }
    if (state.store_format != kStoreFormatV2 || state.digest_scheme != DigestScheme::V2_Intrinsic) {
        return make_error(
            op_name,
            KernelErrorCode::MigrationRequired,
            std::format("Store uses legacy format '{}' ({}); explicit migration via 'rrsk migrate-store' is required before mutating",
                        state.store_format, to_string(state.digest_scheme)));
    }

    auto outcome = Kernel::apply(state, *parsed_op);
    if (!outcome) {
        return make_error(op_name, outcome.error());
    }

    const auto& resulting_state = outcome->state.states.at(outcome->resulting_state_id);
    json::Object res;
    res.emplace(
        "affected_resource_id",
        outcome->resource_id ? json::Value{*outcome->resource_id} : json::Value{nullptr});
    res.emplace("resulting_state_id", outcome->resulting_state_id);
    res.emplace("state_digest", resulting_state->state_digest);
    res.emplace("transition_seq", static_cast<std::int64_t>(outcome->transition.sequence));

    return make_success(op_name, json::Value{std::move(res)}, std::move(outcome->state));
}

}  // namespace rrsk::contract

