#include "rrsk/migration.hpp"
#include "rrsk/invariants.hpp"
#include "rrsk/json.hpp"
#include "rrsk/kernel.hpp"
#include "rrsk/persistence.hpp"
#include "rrsk/sha256.hpp"

#include <algorithm>
#include <format>
#include <fstream>
#include <sstream>
#include <system_error>

namespace rrsk {
namespace {

[[nodiscard]] std::expected<std::string, KernelError> read_file_bytes(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) {
        return std::unexpected(KernelError{
            KernelErrorCode::IOError,
            std::format("Failed to open file '{}'", p.string()),
            p.string()});
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    if (!in.good() && !in.eof()) {
        return std::unexpected(KernelError{
            KernelErrorCode::IOError,
            std::format("Failed while reading file '{}'", p.string()),
            p.string()});
    }
    return ss.str();
}

[[nodiscard]] bool states_structurally_equal(
    const RepresentationState& a, const RepresentationState& b) noexcept {
    return a.state_id == b.state_id &&
           a.space_id == b.space_id &&
           a.revision == b.revision &&
           a.parent_state_ids == b.parent_state_ids &&
           a.constituent_states == b.constituent_states &&
           a.next_resource_seq == b.next_resource_seq &&
           a.metadata == b.metadata &&
           a.materialities == b.materialities &&
           a.identities == b.identities &&
           a.descriptors == b.descriptors &&
           a.relations == b.relations &&
           a.contexts == b.contexts &&
           a.correspondences == b.correspondences &&
           a.origins == b.origins &&
           a.transition == b.transition;
}

}  // namespace

std::expected<MigrationOutcome, KernelError> migrate_store_file(const MigrationOptions& opts) {
    if (opts.input_path.empty() || opts.output_path.empty()) {
        return std::unexpected(KernelError{
            KernelErrorCode::InvalidParameter,
            "Migration requires both input_path and output_path",
            ""});
    }

    std::error_code ec;
    const auto canon_in = std::filesystem::weakly_canonical(opts.input_path, ec);
    const auto canon_out = std::filesystem::weakly_canonical(opts.output_path, ec);
    if (canon_in == canon_out) {
        return std::unexpected(KernelError{
            KernelErrorCode::InvalidParameter,
            "Migration output_path must be distinct from input_path to preserve the original store",
            opts.output_path.string()});
    }
    if (!std::filesystem::exists(opts.input_path)) {
        return std::unexpected(KernelError{
            KernelErrorCode::IOError,
            std::format("Source store '{}' does not exist", opts.input_path.string()),
            opts.input_path.string()});
    }
    if (std::filesystem::exists(opts.output_path)) {
        return std::unexpected(KernelError{
            KernelErrorCode::InvalidParameter,
            std::format("Target store '{}' already exists; refusing to overwrite",
                        opts.output_path.string()),
            opts.output_path.string()});
    }

    Provenance mig_prov = opts.provenance;
    if (!is_non_empty_text(mig_prov.method)) {
        mig_prov.method = "rrsk_store_migration_v1_to_v2";
    }
    if (!is_non_empty_text(mig_prov.elaborated_by) ||
        !is_non_empty_text(mig_prov.authorized_by) ||
        !is_non_empty_text(mig_prov.timestamp)) {
        return std::unexpected(KernelError{
            KernelErrorCode::MissingProvenance,
            "Migration requires non-empty elaborated_by, authorized_by, and timestamp",
            ""});
    }

    const auto raw_store = read_file_bytes(opts.input_path);
    if (!raw_store) return std::unexpected(raw_store.error());
    const std::string source_store_sha256 = sha256_hex(*raw_store);

    const auto source_ks = load_store(opts.input_path);
    if (!source_ks) {
        return std::unexpected(source_ks.error());
    }
    if (source_ks->store_format == kStoreFormatV2 &&
        source_ks->digest_scheme == DigestScheme::V2_Intrinsic) {
        return std::unexpected(KernelError{
            KernelErrorCode::InvalidTransition,
            "Source store is already in 'rrsk-store/0.2' with 'rrsk-digest/0.2'",
            opts.input_path.string()});
    }
    if (auto replay = Kernel::verify_replay_predictability(*source_ks); !replay) {
        return std::unexpected(replay.error());
    }

    std::optional<std::string> source_transitions_sha256;
    auto companion_path = opts.input_path;
    companion_path.replace_extension(".transitions.ndjson");
    if (std::filesystem::exists(companion_path)) {
        const auto raw_ndjson = read_file_bytes(companion_path);
        if (!raw_ndjson) return std::unexpected(raw_ndjson.error());
        source_transitions_sha256 = sha256_hex(*raw_ndjson);

        std::vector<TransitionRecord> companion_log;
        std::istringstream iss(*raw_ndjson);
        std::string line;
        while (std::getline(iss, line)) {
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            if (line.empty()) {
                continue;
            }
            auto parsed = json::parse(line);
            if (!parsed) {
                return std::unexpected(KernelError{
                    KernelErrorCode::SerializationError,
                    std::format("Corrupted JSON in companion journal '{}': {}",
                                companion_path.string(), parsed.error()),
                    companion_path.string()});
            }
            auto tr = transition_record_from_json(*parsed);
            if (!tr) {
                return std::unexpected(KernelError{
                    KernelErrorCode::SerializationError,
                    std::format("Invalid transition record in companion journal '{}': {}",
                                companion_path.string(), tr.error()),
                    companion_path.string()});
            }
            companion_log.push_back(std::move(*tr));
        }
        if (companion_log != source_ks->transition_log) {
            return std::unexpected(KernelError{
                KernelErrorCode::InvariantViolation,
                "Companion .transitions.ndjson does not match store transition_log",
                companion_path.string()});
        }
    }

    // Reconstruct every state under rrsk-store/0.2 + rrsk-digest/0.2 preserving 100% of resources & transitions
    KernelState migrated;
    migrated.store_format = std::string(kStoreFormatV2);
    migrated.digest_scheme = DigestScheme::V2_Intrinsic;
    migrated.migrations = source_ks->migrations;

    for (const auto& tr : source_ks->transition_log) {
        auto op = operation_from_json(tr.operation, tr.parameters);
        if (!op) {
            return std::unexpected(op.error());
        }
        auto outcome = Kernel::apply(migrated, *op);
        if (!outcome) {
            return std::unexpected(outcome.error());
        }
        migrated = std::move(outcome->state);
    }

    if (migrated.spaces != source_ks->spaces ||
        migrated.states.size() != source_ks->states.size() ||
        migrated.transition_log != source_ks->transition_log) {
        return std::unexpected(KernelError{
            KernelErrorCode::InvariantViolation,
            "Migrated trajectory structure diverges from source store",
            ""});
    }

    std::vector<StateDigestCorrespondence> correspondences;
    correspondences.reserve(migrated.states.size());
    for (const auto& [stid, new_ptr] : migrated.states) {
        const auto orig_it = source_ks->states.find(stid);
        if (orig_it == source_ks->states.end() || !orig_it->second || !new_ptr) {
            return std::unexpected(KernelError{
                KernelErrorCode::StateNotFound,
                std::format("State '{}' missing during migration correspondence check", stid),
                stid});
        }
        if (!states_structurally_equal(*orig_it->second, *new_ptr)) {
            return std::unexpected(KernelError{
                KernelErrorCode::InvariantViolation,
                std::format("Migrated state '{}' content diverges from original state", stid),
                stid});
        }
        correspondences.push_back(StateDigestCorrespondence{
            stid,
            orig_it->second->transition.sequence,
            source_ks->digest_scheme,
            orig_it->second->state_digest,
            DigestScheme::V2_Intrinsic,
            new_ptr->state_digest,
        });
    }
    std::ranges::sort(correspondences, [](const auto& a, const auto& b) {
        return a.state_id < b.state_id;
    });

    MigrationRecord mr;
    mr.from_format = source_ks->store_format;
    mr.to_format = std::string(kStoreFormatV2);
    mr.from_digest_scheme = source_ks->digest_scheme;
    mr.to_digest_scheme = DigestScheme::V2_Intrinsic;
    mr.source_store_sha256 = source_store_sha256;
    mr.source_transitions_sha256 = source_transitions_sha256;
    mr.source_store_locator = opts.input_path.filename().string();
    mr.provenance = std::move(mig_prov);
    mr.state_correspondences = std::move(correspondences);

    const std::string seed = std::format(
        "{}|{}|{}|{}|{}",
        mr.source_store_sha256,
        mr.from_digest_scheme == DigestScheme::V1_SequenceBound ? "v1" : "v2",
        mr.provenance.timestamp,
        mr.provenance.elaborated_by,
        mr.provenance.authorized_by);
    mr.migration_id = "mig_" + sha256_hex(seed).substr(0, 16);
    mr.record_digest = compute_migration_header_digest(mr);

    migrated.migrations.push_back(mr);

    const auto post_inv = verify_invariants(migrated);
    if (!post_inv.ok()) {
        const auto& first = post_inv.violations.front();
        return std::unexpected(KernelError{
            KernelErrorCode::InvariantViolation,
            std::format("Migrated store failed invariant '{}': {}",
                        to_string(first.invariant), first.message),
            first.resource_id.empty() ? first.state_id : first.resource_id});
    }
    if (auto replay = Kernel::verify_replay_predictability(migrated); !replay) {
        return std::unexpected(replay.error());
    }

    if (auto saved = save_store(migrated, opts.output_path); !saved) {
        return std::unexpected(saved.error());
    }

    const auto states_count = migrated.states.size();
    const auto trans_count = migrated.transition_log.size();
    return MigrationOutcome{
        std::move(migrated),
        std::move(mr),
        states_count,
        trans_count,
    };
}

}  // namespace rrsk

