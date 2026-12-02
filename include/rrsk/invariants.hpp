#pragma once

#include "rrsk/json.hpp"
#include "rrsk/state.hpp"
#include "rrsk/types.hpp"

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace rrsk {

enum class InvariantId {
    Identity,
    Multiplicity,
    Extensibility,
    Integrity,
    Provenance,
    Continuity,
    Composition,
    Recoverability,
    Predictability,
};

[[nodiscard]] constexpr std::string_view to_string(InvariantId id) noexcept {
    switch (id) {
        case InvariantId::Identity: return "identity";
        case InvariantId::Multiplicity: return "multiplicity";
        case InvariantId::Extensibility: return "extensibility";
        case InvariantId::Integrity: return "integrity";
        case InvariantId::Provenance: return "provenance";
        case InvariantId::Continuity: return "continuity";
        case InvariantId::Composition: return "composition";
        case InvariantId::Recoverability: return "recoverability";
        case InvariantId::Predictability: return "predictability";
    }
    return "unknown";
}

struct InvariantViolation {
    InvariantId invariant = InvariantId::Integrity;
    StateId state_id;
    ResourceId resource_id;
    std::string message;
};

struct InvariantReport {
    std::vector<InvariantViolation> violations;
    std::map<InvariantId, bool> summary;

    [[nodiscard]] bool ok() const noexcept { return violations.empty(); }
};

/// Verifies all 9 founding invariants over the entire KernelState.
[[nodiscard]] InvariantReport verify_invariants(const KernelState& state);

[[nodiscard]] json::Value to_json(const InvariantReport& report);

}  // namespace rrsk

