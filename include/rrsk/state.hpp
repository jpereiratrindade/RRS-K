#pragma once

#include "rrsk/json.hpp"
#include "rrsk/resources.hpp"
#include "rrsk/types.hpp"

#include <cstdint>
#include <expected>
#include <flat_map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace rrsk {

/// Immutable log record of a single valid state transition for deterministic replay.
struct TransitionRecord {
    std::uint64_t sequence = 0;
    std::string operation;
    SpaceId space_id;
    StateId resulting_state_id;
    std::vector<StateId> parent_state_ids;
    std::optional<ResourceId> affected_resource_id;
    json::Value parameters;
    Provenance provenance;

    [[nodiscard]] friend bool operator==(const TransitionRecord&, const TransitionRecord&) = default;
};

/// Immutable snapshot of a representation space at a given revision.
struct RepresentationState {
    StateId state_id;
    SpaceId space_id;
    std::uint64_t revision = 0;
    std::vector<StateId> parent_state_ids;
    std::vector<StateId> constituent_states;
    std::uint64_t next_resource_seq = 1;
    Attributes metadata;

    std::flat_map<ResourceId, Materiality> materialities;
    std::flat_map<ResourceId, Identity> identities;
    std::flat_map<ResourceId, Descriptor> descriptors;
    std::flat_map<ResourceId, Relation> relations;
    std::flat_map<ResourceId, Context> contexts;
    std::flat_map<ResourceId, Correspondence> correspondences;
    std::flat_map<ResourceId, std::vector<OriginContribution>> origins;

    TransitionRecord transition;
    std::string state_digest;

    [[nodiscard]] bool has_resource(const ResourceId& id) const noexcept;
    [[nodiscard]] std::optional<ResourceKind> resource_kind(const ResourceId& id) const noexcept;
    [[nodiscard]] std::optional<Provenance> resource_provenance(const ResourceId& id) const;
    [[nodiscard]] std::optional<AssertionStatus> resource_status(const ResourceId& id) const noexcept;
    [[nodiscard]] std::vector<ResourceId> all_resource_ids() const;
};

/// Trajectory index for one representation space.
struct SpaceRecord {
    SpaceId space_id;
    StateId head_state_id;
    std::vector<StateId> history;

    [[nodiscard]] friend bool operator==(const SpaceRecord&, const SpaceRecord&) = default;
};

/// Cryptographically verifiable correspondence between a legacy digest and a migrated digest.
struct StateDigestCorrespondence {
    StateId state_id;
    std::uint64_t original_sequence = 0;
    DigestScheme from_digest_scheme = DigestScheme::V1_SequenceBound;
    std::string from_digest;
    DigestScheme to_digest_scheme = DigestScheme::V2_Intrinsic;
    std::string to_digest;

    [[nodiscard]] friend bool operator==(
        const StateDigestCorrespondence&, const StateDigestCorrespondence&) = default;
};

/// Auditable migration record stored at store/bundle envelope level (not a knowledge transition).
struct MigrationRecord {
    std::string migration_id;
    std::string from_format;
    std::string to_format;
    DigestScheme from_digest_scheme = DigestScheme::V1_SequenceBound;
    DigestScheme to_digest_scheme = DigestScheme::V2_Intrinsic;
    std::string source_store_sha256;
    std::optional<std::string> source_transitions_sha256;
    std::string source_store_locator;
    Provenance provenance;
    std::vector<StateDigestCorrespondence> state_correspondences;
    std::string record_digest;

    [[nodiscard]] friend bool operator==(const MigrationRecord&, const MigrationRecord&) = default;
};

/// Complete kernel state holding all spaces, immutable snapshots, transition log, and format metadata.
struct KernelState {
    std::string store_format = std::string(kStoreFormatV2);
    DigestScheme digest_scheme = DigestScheme::V2_Intrinsic;
    bool has_inconsistent_digest_scheme = false;
    std::uint64_t next_transition_seq = 1;
    std::flat_map<SpaceId, SpaceRecord> spaces;
    std::flat_map<StateId, std::shared_ptr<const RepresentationState>> states;
    std::vector<TransitionRecord> transition_log;
    std::vector<MigrationRecord> migrations;
};

/// Builds the canonical JSON payload of a RepresentationState for a given DigestScheme.
[[nodiscard]] json::Value canonical_state_payload(
    const RepresentationState& state,
    DigestScheme scheme = DigestScheme::V2_Intrinsic,
    std::optional<std::uint64_t> sequence_override = std::nullopt);

/// Computes the deterministic SHA-256 hex digest of a RepresentationState under `scheme`.
[[nodiscard]] std::string compute_state_digest(
    const RepresentationState& state,
    DigestScheme scheme = DigestScheme::V2_Intrinsic,
    std::optional<std::uint64_t> sequence_override = std::nullopt);

/// Computes the SHA-256 digest of a MigrationRecord's immutable header fields (invariant under bundle scoping).
[[nodiscard]] std::string compute_migration_header_digest(const MigrationRecord& mr);

[[nodiscard]] json::Value to_json(const StateDigestCorrespondence& corr);
[[nodiscard]] std::expected<StateDigestCorrespondence, std::string> state_digest_correspondence_from_json(
    const json::Value& v);

[[nodiscard]] json::Value to_json(const MigrationRecord& mr);
[[nodiscard]] std::expected<MigrationRecord, std::string> migration_record_from_json(const json::Value& v);

// JSON serialization / deserialization helpers
[[nodiscard]] json::Value to_json(const Attributes& attrs);
[[nodiscard]] std::expected<Attributes, std::string> attributes_from_json(const json::Value& v);

[[nodiscard]] json::Value to_json(const Provenance& prov);
[[nodiscard]] std::expected<Provenance, std::string> provenance_from_json(const json::Value& v);

[[nodiscard]] json::Value to_json(const OriginContribution& origin);
[[nodiscard]] std::expected<OriginContribution, std::string> origin_from_json(const json::Value& v);

[[nodiscard]] json::Value to_json(const Materiality& m);
[[nodiscard]] std::expected<Materiality, std::string> materiality_from_json(const json::Value& v);

[[nodiscard]] json::Value to_json(const Identity& id);
[[nodiscard]] std::expected<Identity, std::string> identity_from_json(const json::Value& v);

[[nodiscard]] json::Value to_json(const Descriptor& d);
[[nodiscard]] std::expected<Descriptor, std::string> descriptor_from_json(const json::Value& v);

[[nodiscard]] json::Value to_json(const Relation& r);
[[nodiscard]] std::expected<Relation, std::string> relation_from_json(const json::Value& v);

[[nodiscard]] json::Value to_json(const Context& c);
[[nodiscard]] std::expected<Context, std::string> context_from_json(const json::Value& v);

[[nodiscard]] json::Value to_json(const Correspondence& c);
[[nodiscard]] std::expected<Correspondence, std::string> correspondence_from_json(const json::Value& v);

[[nodiscard]] json::Value to_json(const TransitionRecord& tr);
[[nodiscard]] std::expected<TransitionRecord, std::string> transition_record_from_json(const json::Value& v);

[[nodiscard]] json::Value to_json(const RepresentationState& state);
[[nodiscard]] std::expected<RepresentationState, std::string> representation_state_from_json(
    const json::Value& v);

[[nodiscard]] json::Value to_json(const SpaceRecord& space);
[[nodiscard]] std::expected<SpaceRecord, std::string> space_record_from_json(const json::Value& v);

[[nodiscard]] json::Value to_json(const KernelState& state);
[[nodiscard]] std::expected<KernelState, std::string> kernel_state_from_json(const json::Value& v);

}  // namespace rrsk

