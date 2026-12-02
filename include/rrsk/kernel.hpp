#pragma once

#include "rrsk/invariants.hpp"
#include "rrsk/operations.hpp"
#include "rrsk/state.hpp"

#include <expected>
#include <memory>
#include <vector>

namespace rrsk {

struct ProvenanceTrace {
    StateId state_id;
    ResourceId resource_id;
    ResourceKind kind = ResourceKind::Identity;
    Provenance provenance;
    std::vector<Materiality> resolved_materialities;
    std::vector<OriginContribution> origins;
};

/// Pure, deterministic representation kernel engine.
class Kernel {
public:
    /// Applies an operation atomically to `current`, preserving `current` on any failure.
    [[nodiscard]] static std::expected<TransitionOutcome, KernelError> apply(
        const KernelState& current, const Operation& op);

    [[nodiscard]] static std::expected<std::shared_ptr<const RepresentationState>, KernelError> get_head_state(
        const KernelState& state, const SpaceId& space_id);

    [[nodiscard]] static std::expected<std::shared_ptr<const RepresentationState>, KernelError> get_state(
        const KernelState& state, const StateId& state_id);

    [[nodiscard]] static std::expected<std::vector<std::shared_ptr<const RepresentationState>>, KernelError>
    get_trajectory(const KernelState& state, const SpaceId& space_id);

    [[nodiscard]] static std::expected<ProvenanceTrace, KernelError> trace_provenance(
        const KernelState& state, const StateId& state_id, const ResourceId& resource_id);

    [[nodiscard]] static std::expected<std::vector<ResourceId>, KernelError> project_constituent(
        const KernelState& state, const StateId& composed_state_id, const SpaceId& origin_space_id);

    /// Replays transition_log from an empty KernelState and verifies exact digest equivalence.
    [[nodiscard]] static std::expected<bool, KernelError> verify_replay_predictability(
        const KernelState& state);
};

}  // namespace rrsk

