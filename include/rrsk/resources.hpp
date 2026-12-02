#pragma once

#include "rrsk/types.hpp"

#include <optional>
#include <string>
#include <vector>

namespace rrsk {

/// Grounding material evidence referenced by constituted knowledge resources.
struct Materiality {
    ResourceId id;
    std::string kind;
    std::string locator;
    std::string digest;
    Provenance provenance;
    Attributes metadata;

    [[nodiscard]] friend bool operator==(const Materiality&, const Materiality&) = default;
};

/// Persistent identity whose continuity is independent of labels or descriptors.
struct Identity {
    ResourceId id;
    std::optional<ResourceId> context_id;
    AssertionStatus status = AssertionStatus::Active;
    Provenance provenance;
    Attributes metadata;

    [[nodiscard]] friend bool operator==(const Identity&, const Identity&) = default;
};

/// Open-dimension characterization attached to any existing resource in a state.
struct Descriptor {
    ResourceId id;
    ResourceId target_id;
    std::string dimension;
    std::string value;
    std::optional<ResourceId> context_id;
    std::optional<ResourceId> supersedes;
    AssertionStatus status = AssertionStatus::Active;
    Provenance provenance;
    Attributes metadata;

    [[nodiscard]] friend bool operator==(const Descriptor&, const Descriptor&) = default;
};

/// Open-kind directed relation between two existing resources in a state.
struct Relation {
    ResourceId id;
    std::string kind;
    ResourceId source_id;
    ResourceId target_id;
    std::optional<ResourceId> context_id;
    std::optional<ResourceId> supersedes;
    AssertionStatus status = AssertionStatus::Active;
    Provenance provenance;
    Attributes metadata;

    [[nodiscard]] friend bool operator==(const Relation&, const Relation&) = default;
};

/// Explicit contextual framing grouping existing resources in a state.
struct Context {
    ResourceId id;
    std::string kind;
    std::vector<ResourceId> member_ids;
    AssertionStatus status = AssertionStatus::Active;
    Provenance provenance;
    Attributes metadata;

    [[nodiscard]] friend bool operator==(const Context&, const Context&) = default;
};

/// Explicit cross-state correspondence linking resources from two distinct states.
struct Correspondence {
    ResourceId id;
    std::string kind;
    StateId left_state_id;
    ResourceId left_resource_id;
    StateId right_state_id;
    ResourceId right_resource_id;
    AssertionStatus status = AssertionStatus::Active;
    Provenance provenance;
    Attributes metadata;

    [[nodiscard]] friend bool operator==(const Correspondence&, const Correspondence&) = default;
};

}  // namespace rrsk

