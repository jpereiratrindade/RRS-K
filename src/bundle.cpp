#include "rrsk/bundle.hpp"
#include "rrsk/invariants.hpp"
#include "rrsk/kernel.hpp"
#include "rrsk/sha256.hpp"

#include <algorithm>
#include <flat_map>
#include <format>
#include <fstream>
#include <sstream>
#include <system_error>
#include <vector>

namespace rrsk {
namespace {

[[nodiscard]] json::Value canonical_bundle_payload(
    std::string_view format,
    const SpaceId& root_space_id,
    const StateId& exported_head_state_id,
    const KernelState& payload) {
    json::Object obj;
    obj.emplace("exported_head_state_id", exported_head_state_id);
    obj.emplace("format", std::string(format));
    obj.emplace("payload", to_json(payload));
    obj.emplace("root_space_id", root_space_id);
    return json::Value{std::move(obj)};
}

[[nodiscard]] std::string compute_bundle_digest(
    std::string_view format,
    const SpaceId& root_space_id,
    const StateId& exported_head_state_id,
    const KernelState& payload) {
    return sha256_hex(
        json::dump(canonical_bundle_payload(format, root_space_id, exported_head_state_id, payload), false));
}

[[nodiscard]] std::expected<void, KernelError> write_atomic_file(
    const std::filesystem::path& target_path, std::string_view content) {
    std::error_code ec;
    const auto parent = target_path.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            return std::unexpected(KernelError{
                KernelErrorCode::IOError,
                std::format("Failed to create parent directory '{}': {}", parent.string(), ec.message()),
                target_path.string()});
        }
    }
    const auto tmp_path = std::filesystem::path(target_path.string() + ".tmp");
    {
        std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
        if (!out) {
            return std::unexpected(KernelError{
                KernelErrorCode::IOError,
                std::format("Failed to open temporary bundle file '{}'", tmp_path.string()),
                tmp_path.string()});
        }
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        out.flush();
        if (!out.good()) {
            out.close();
            std::filesystem::remove(tmp_path, ec);
            return std::unexpected(KernelError{
                KernelErrorCode::IOError,
                std::format("Failed while writing temporary bundle file '{}'", tmp_path.string()),
                tmp_path.string()});
        }
    }
    std::filesystem::rename(tmp_path, target_path, ec);
    if (ec) {
        std::error_code rm_ec;
        std::filesystem::remove(tmp_path, rm_ec);
        return std::unexpected(KernelError{
            KernelErrorCode::IOError,
            std::format("Failed to atomically write bundle '{}': {}", target_path.string(), ec.message()),
            target_path.string()});
    }
    return {};
}

}  // namespace

std::expected<SpaceBundle, KernelError> export_space_bundle(
    const KernelState& state, const SpaceId& space_id) {
    if (state.store_format != kStoreFormatV2 || state.digest_scheme != DigestScheme::V2_Intrinsic) {
        return std::unexpected(KernelError{
            KernelErrorCode::MigrationRequired,
            std::format("Cannot export portable SpaceBundle from store format '{}' ({}); run explicit 'rrsk migrate-store' first",
                        state.store_format, to_string(state.digest_scheme)),
            space_id});
    }

    const auto head_res = Kernel::get_head_state(state, space_id);
    if (!head_res) {
        return std::unexpected(head_res.error());
    }
    const auto& head_state = **head_res;

    // Compute minimal transitive causal closure: map from SpaceId -> max needed revision
    std::flat_map<SpaceId, std::uint64_t> needed_max_rev;
    std::vector<StateId> queue;

    auto enqueue_state = [&](const StateId& stid) -> std::expected<void, KernelError> {
        const auto st = Kernel::get_state(state, stid);
        if (!st) {
            return std::unexpected(st.error());
        }
        const auto& s = **st;
        const auto it = needed_max_rev.find(s.space_id);
        if (it == needed_max_rev.end() || it->second < s.revision) {
            const std::uint64_t start_rev = (it == needed_max_rev.end()) ? 0 : (it->second + 1);
            needed_max_rev.insert_or_assign(s.space_id, s.revision);
            const auto sp_it = state.spaces.find(s.space_id);
            if (sp_it == state.spaces.end()) {
                return std::unexpected(KernelError{
                    KernelErrorCode::SpaceNotFound,
                    std::format("Dependency space '{}' not found in store", s.space_id),
                    s.space_id});
            }
            for (std::uint64_t r = start_rev; r <= s.revision; ++r) {
                if (r < sp_it->second.history.size()) {
                    queue.push_back(sp_it->second.history[static_cast<std::size_t>(r)]);
                }
            }
        }
        return {};
    };

    if (auto ok = enqueue_state(head_state.state_id); !ok) {
        return std::unexpected(ok.error());
    }

    for (std::size_t idx = 0; idx < queue.size(); ++idx) {
        const auto st = Kernel::get_state(state, queue[idx]);
        if (!st) {
            return std::unexpected(st.error());
        }
        const auto& s = **st;
        for (const auto& pid : s.parent_state_ids) {
            if (auto ok = enqueue_state(pid); !ok) return std::unexpected(ok.error());
        }
        for (const auto& cid : s.constituent_states) {
            if (auto ok = enqueue_state(cid); !ok) return std::unexpected(ok.error());
        }
        for (const auto& [_, corr] : s.correspondences) {
            if (auto ok = enqueue_state(corr.left_state_id); !ok) return std::unexpected(ok.error());
            if (auto ok = enqueue_state(corr.right_state_id); !ok) return std::unexpected(ok.error());
        }
    }

    // Replay filtered causal transitions into an autonomous KernelState payload
    KernelState payload;
    for (const auto& tr : state.transition_log) {
        const auto rev_it = needed_max_rev.find(tr.space_id);
        if (rev_it == needed_max_rev.end()) {
            continue;
        }
        const auto orig_st = Kernel::get_state(state, tr.resulting_state_id);
        if (!orig_st) {
            return std::unexpected(orig_st.error());
        }
        if ((*orig_st)->revision > rev_it->second) {
            continue;
        }

        auto parsed_op = operation_from_json(tr.operation, tr.parameters);
        if (!parsed_op) {
            return std::unexpected(parsed_op.error());
        }
        auto outcome = Kernel::apply(payload, *parsed_op);
        if (!outcome) {
            return std::unexpected(outcome.error());
        }
        const auto& exported_st = outcome->state.states.at(outcome->resulting_state_id);
        if (exported_st->state_digest != (*orig_st)->state_digest) {
            return std::unexpected(KernelError{
                KernelErrorCode::InvariantViolation,
                std::format("Exported digest mismatch at '{}': expected {}, got {}",
                            tr.resulting_state_id, (*orig_st)->state_digest, exported_st->state_digest),
                tr.resulting_state_id});
        }
        payload = std::move(outcome->state);
    }

    // Scope and preserve verifiable migration proofs for all exported states
    for (const auto& mr : state.migrations) {
        std::vector<StateDigestCorrespondence> scoped_corrs;
        for (const auto& corr : mr.state_correspondences) {
            if (payload.states.contains(corr.state_id)) {
                scoped_corrs.push_back(corr);
            }
        }
        if (!scoped_corrs.empty()) {
            MigrationRecord scoped = mr;
            scoped.state_correspondences = std::move(scoped_corrs);
            payload.migrations.push_back(std::move(scoped));
        }
    }

    SpaceBundle bundle;
    bundle.format = std::string(kBundleFormat);
    bundle.root_space_id = space_id;
    bundle.exported_head_state_id = head_state.state_id;
    bundle.payload = std::move(payload);
    bundle.bundle_digest = compute_bundle_digest(
        bundle.format, bundle.root_space_id, bundle.exported_head_state_id, bundle.payload);

    if (auto verified = verify_space_bundle(bundle); !verified) {
        return std::unexpected(verified.error());
    }
    return bundle;
}

std::expected<void, KernelError> verify_space_bundle(const SpaceBundle& bundle) {
    if (bundle.format != kBundleFormat) {
        return std::unexpected(KernelError{
            KernelErrorCode::UnsupportedContractVersion,
            std::format("Unsupported bundle format '{}'", bundle.format),
            bundle.format});
    }
    const auto expected_digest = compute_bundle_digest(
        bundle.format, bundle.root_space_id, bundle.exported_head_state_id, bundle.payload);
    if (bundle.bundle_digest != expected_digest) {
        return std::unexpected(KernelError{
            KernelErrorCode::InvariantViolation,
            std::format("Bundle digest mismatch: expected {}, got {}", expected_digest, bundle.bundle_digest),
            bundle.root_space_id});
    }

    const auto head = Kernel::get_head_state(bundle.payload, bundle.root_space_id);
    if (!head) {
        return std::unexpected(head.error());
    }
    if (bundle.payload.store_format != kStoreFormatV2 ||
        bundle.payload.digest_scheme != DigestScheme::V2_Intrinsic) {
        return std::unexpected(KernelError{
            KernelErrorCode::InvariantViolation,
            "SpaceBundle payload must use rrsk-store/0.2 and rrsk-digest/0.2",
            bundle.root_space_id});
    }
    if ((*head)->state_id != bundle.exported_head_state_id) {
        return std::unexpected(KernelError{
            KernelErrorCode::InvariantViolation,
            std::format("Bundle exported_head_state_id '{}' mismatches payload head '{}'",
                        bundle.exported_head_state_id, (*head)->state_id),
            bundle.exported_head_state_id});
    }

    const auto inv = verify_invariants(bundle.payload);
    if (!inv.ok()) {
        const auto& first = inv.violations.front();
        return std::unexpected(KernelError{
            KernelErrorCode::InvariantViolation,
            std::format("Bundle failed invariant '{}': {}", to_string(first.invariant), first.message),
            first.resource_id.empty() ? first.state_id : first.resource_id});
    }

    const auto replay = Kernel::verify_replay_predictability(bundle.payload);
    if (!replay) {
        return std::unexpected(replay.error());
    }
    return {};
}

std::expected<ImportBundleOutcome, KernelError> import_space_bundle(
    const KernelState& target, const SpaceBundle& bundle) {
    if (target.store_format != kStoreFormatV2 || target.digest_scheme != DigestScheme::V2_Intrinsic) {
        return std::unexpected(KernelError{
            KernelErrorCode::MigrationRequired,
            std::format("Cannot import SpaceBundle into legacy store format '{}' ({}); run explicit 'rrsk migrate-store' first",
                        target.store_format, to_string(target.digest_scheme)),
            bundle.root_space_id});
    }
    if (auto ok = verify_space_bundle(bundle); !ok) {
        return std::unexpected(ok.error());
    }

    KernelState working = target;
    std::size_t applied = 0;
    std::size_t skipped = 0;

    for (const auto& tr : bundle.payload.transition_log) {
        const auto incoming_it = bundle.payload.states.find(tr.resulting_state_id);
        if (incoming_it == bundle.payload.states.end() || !incoming_it->second) {
            return std::unexpected(KernelError{
                KernelErrorCode::StateNotFound,
                std::format("Bundle payload missing state '{}'", tr.resulting_state_id),
                tr.resulting_state_id});
        }
        const auto& incoming_state = *incoming_it->second;

        if (const auto existing_it = working.states.find(tr.resulting_state_id);
            existing_it != working.states.end() && existing_it->second) {
            if (existing_it->second->state_digest == incoming_state.state_digest) {
                ++skipped;
                continue;
            }
            return std::unexpected(KernelError{
                KernelErrorCode::CompositionConflict,
                std::format("State '{}' already exists in target store with conflicting digest",
                            tr.resulting_state_id),
                tr.resulting_state_id});
        }

        auto parsed_op = operation_from_json(tr.operation, tr.parameters);
        if (!parsed_op) {
            return std::unexpected(parsed_op.error());
        }
        auto outcome = Kernel::apply(working, *parsed_op);
        if (!outcome) {
            if (outcome.error().code == KernelErrorCode::SpaceAlreadyExists) {
                return std::unexpected(KernelError{
                    KernelErrorCode::CompositionConflict,
                    outcome.error().message,
                    outcome.error().detail});
            }
            return std::unexpected(outcome.error());
        }
        const auto& applied_state = *outcome->state.states.at(outcome->resulting_state_id);
        if (applied_state.state_digest != incoming_state.state_digest) {
            return std::unexpected(KernelError{
                KernelErrorCode::CompositionConflict,
                std::format("Imported state '{}' produced divergent digest", tr.resulting_state_id),
                tr.resulting_state_id});
        }
        working = std::move(outcome->state);
        ++applied;
    }

    // Merge portable migration proof records into target store
    for (const auto& incoming_mr : bundle.payload.migrations) {
        const auto existing_it = std::ranges::find_if(working.migrations, [&](const MigrationRecord& m) {
            return m.migration_id == incoming_mr.migration_id;
        });
        if (existing_it == working.migrations.end()) {
            working.migrations.push_back(incoming_mr);
        } else {
            if (existing_it->record_digest != incoming_mr.record_digest ||
                existing_it->source_store_sha256 != incoming_mr.source_store_sha256 ||
                existing_it->from_format != incoming_mr.from_format ||
                existing_it->to_format != incoming_mr.to_format ||
                existing_it->provenance != incoming_mr.provenance) {
                return std::unexpected(KernelError{
                    KernelErrorCode::CompositionConflict,
                    std::format("Conflicting MigrationRecord header for '{}'", incoming_mr.migration_id),
                    incoming_mr.migration_id});
            }
            for (const auto& inc_corr : incoming_mr.state_correspondences) {
                const auto cit = std::ranges::find_if(
                    existing_it->state_correspondences,
                    [&](const StateDigestCorrespondence& c) { return c.state_id == inc_corr.state_id; });
                if (cit == existing_it->state_correspondences.end()) {
                    existing_it->state_correspondences.push_back(inc_corr);
                } else if (!(*cit == inc_corr)) {
                    return std::unexpected(KernelError{
                        KernelErrorCode::CompositionConflict,
                        std::format("Conflicting StateDigestCorrespondence for '{}' in migration '{}'",
                                    inc_corr.state_id, incoming_mr.migration_id),
                        inc_corr.state_id});
                }
            }
            std::ranges::sort(existing_it->state_correspondences, [](const auto& a, const auto& b) {
                return a.state_id < b.state_id;
            });
        }
    }

    const auto inv = verify_invariants(working);
    if (!inv.ok()) {
        const auto& first = inv.violations.front();
        return std::unexpected(KernelError{
            KernelErrorCode::InvariantViolation,
            std::format("Post-import invariant '{}' violated: {}", to_string(first.invariant), first.message),
            first.resource_id.empty() ? first.state_id : first.resource_id});
    }

    return ImportBundleOutcome{
        std::move(working),
        bundle.root_space_id,
        bundle.exported_head_state_id,
        applied,
        skipped,
    };
}

json::Value to_json(const SpaceBundle& bundle) {
    auto obj = canonical_bundle_payload(
        bundle.format, bundle.root_space_id, bundle.exported_head_state_id, bundle.payload);
    obj.as_object()->emplace("bundle_digest", bundle.bundle_digest);
    return obj;
}

std::expected<SpaceBundle, KernelError> space_bundle_from_json(const json::Value& v) {
    const auto* obj = v.as_object();
    if (!obj) {
        return std::unexpected(KernelError{
            KernelErrorCode::SerializationError, "SpaceBundle must be a JSON object", ""});
    }

    auto req_str = [&](std::string_view key) -> std::expected<std::string, KernelError> {
        const auto it = obj->find(std::string(key));
        if (it == obj->end() || !it->second.as_string()) {
            return std::unexpected(KernelError{
                KernelErrorCode::SerializationError,
                std::format("SpaceBundle missing string field '{}'", key),
                std::string(key)});
        }
        return std::string(*it->second.as_string());
    };

    auto fmt = req_str("format");
    if (!fmt) return std::unexpected(fmt.error());
    auto root_sp = req_str("root_space_id");
    if (!root_sp) return std::unexpected(root_sp.error());
    auto head_st = req_str("exported_head_state_id");
    if (!head_st) return std::unexpected(head_st.error());
    auto digest = req_str("bundle_digest");
    if (!digest) return std::unexpected(digest.error());

    const auto payload_it = obj->find("payload");
    if (payload_it == obj->end()) {
        return std::unexpected(KernelError{
            KernelErrorCode::SerializationError, "SpaceBundle missing 'payload'", "payload"});
    }
    auto ks = kernel_state_from_json(payload_it->second);
    if (!ks) {
        return std::unexpected(KernelError{
            KernelErrorCode::SerializationError,
            std::format("Invalid SpaceBundle payload: {}", ks.error()),
            "payload"});
    }

    return SpaceBundle{
        std::move(*fmt),
        std::move(*root_sp),
        std::move(*head_st),
        std::move(*ks),
        std::move(*digest),
    };
}

std::expected<void, KernelError> save_space_bundle(
    const SpaceBundle& bundle, const std::filesystem::path& path) {
    return write_atomic_file(path, json::dump(to_json(bundle), true, 2) + "\n");
}

std::expected<SpaceBundle, KernelError> load_space_bundle(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::unexpected(KernelError{
            KernelErrorCode::IOError,
            std::format("Failed to open bundle '{}'", path.string()),
            path.string()});
    }
    std::ostringstream buf;
    buf << in.rdbuf();
    auto parsed = json::parse(buf.str());
    if (!parsed) {
        return std::unexpected(KernelError{
            KernelErrorCode::SerializationError,
            std::format("Invalid JSON in bundle '{}': {}", path.string(), parsed.error()),
            path.string()});
    }
    auto bundle = space_bundle_from_json(*parsed);
    if (!bundle) {
        return std::unexpected(bundle.error());
    }
    if (auto verified = verify_space_bundle(*bundle); !verified) {
        return std::unexpected(verified.error());
    }
    return std::move(*bundle);
}

}  // namespace rrsk
