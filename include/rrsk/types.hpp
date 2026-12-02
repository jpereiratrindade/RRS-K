#pragma once

#include <compare>
#include <flat_map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rrsk {

using SpaceId = std::string;
using StateId = std::string;
using ResourceId = std::string;
using Attributes = std::flat_map<std::string, std::string>;

enum class ResourceKind {
    Materiality,
    Identity,
    Descriptor,
    Relation,
    Context,
    Correspondence,
};

enum class AssertionStatus {
    Active,
    Superseded,
    Contested,
    Retracted,
};

[[nodiscard]] constexpr std::string_view to_string(ResourceKind kind) noexcept {
    switch (kind) {
        case ResourceKind::Materiality: return "materiality";
        case ResourceKind::Identity: return "identity";
        case ResourceKind::Descriptor: return "descriptor";
        case ResourceKind::Relation: return "relation";
        case ResourceKind::Context: return "context";
        case ResourceKind::Correspondence: return "correspondence";
    }
    return "unknown";
}

[[nodiscard]] constexpr std::optional<ResourceKind> parse_resource_kind(std::string_view s) noexcept {
    if (s == "materiality") return ResourceKind::Materiality;
    if (s == "identity") return ResourceKind::Identity;
    if (s == "descriptor") return ResourceKind::Descriptor;
    if (s == "relation") return ResourceKind::Relation;
    if (s == "context") return ResourceKind::Context;
    if (s == "correspondence") return ResourceKind::Correspondence;
    return std::nullopt;
}

[[nodiscard]] constexpr std::string_view to_string(AssertionStatus status) noexcept {
    switch (status) {
        case AssertionStatus::Active: return "active";
        case AssertionStatus::Superseded: return "superseded";
        case AssertionStatus::Contested: return "contested";
        case AssertionStatus::Retracted: return "retracted";
    }
    return "unknown";
}

[[nodiscard]] constexpr std::optional<AssertionStatus> parse_assertion_status(std::string_view s) noexcept {
    if (s == "active") return AssertionStatus::Active;
    if (s == "superseded") return AssertionStatus::Superseded;
    if (s == "contested") return AssertionStatus::Contested;
    if (s == "retracted") return AssertionStatus::Retracted;
    return std::nullopt;
}

/// Epistemic and process provenance attached to every constituted resource and transition.
struct Provenance {
    std::vector<ResourceId> materiality_ids;
    std::string method;
    std::string elaborated_by;
    std::string authorized_by;
    std::string rationale_ref;
    std::string timestamp;
    Attributes metadata;

    [[nodiscard]] friend bool operator==(const Provenance&, const Provenance&) = default;
};

/// Tracks which constituent (space_id, state_id) contributed a resource across compositions.
struct OriginContribution {
    SpaceId space_id;
    StateId state_id;

    [[nodiscard]] friend auto operator<=>(const OriginContribution&, const OriginContribution&) = default;
};

/// Validates non-empty printable ASCII identifiers without whitespace [0x21..0x7E].
[[nodiscard]] constexpr bool is_valid_identifier(std::string_view s) noexcept {
    if (s.empty()) {
        return false;
    }
    for (const unsigned char uc : s) {
        if (uc < 0x21u || uc > 0x7Eu) {
            return false;
        }
    }
    return true;
}

/// Checks that a string is non-empty and not composed solely of ASCII whitespace.
[[nodiscard]] constexpr bool is_non_empty_text(std::string_view s) noexcept {
    for (const char c : s) {
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
            return true;
        }
    }
    return false;
}

}  // namespace rrsk

