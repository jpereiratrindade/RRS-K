#pragma once

#include "rrsk/json.hpp"
#include "rrsk/state.hpp"
#include "rrsk/types.hpp"

#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace rrsk {

struct CreateSpaceOp {
    SpaceId space_id;
    Attributes metadata;
    Provenance provenance;
};

struct RegisterMaterialityOp {
    SpaceId space_id;
    std::optional<ResourceId> id;
    std::string kind;
    std::string locator;
    std::string digest;
    Attributes metadata;
    Provenance provenance;
};

struct ConstituteIdentityOp {
    SpaceId space_id;
    std::optional<ResourceId> id;
    std::optional<ResourceId> context_id;
    Attributes metadata;
    Provenance provenance;
};

struct CharacterizeOp {
    SpaceId space_id;
    std::optional<ResourceId> id;
    ResourceId target_id;
    std::string dimension;
    std::string value;
    std::optional<ResourceId> context_id;
    std::optional<ResourceId> supersedes;
    Attributes metadata;
    Provenance provenance;
};

struct RelateOp {
    SpaceId space_id;
    std::optional<ResourceId> id;
    std::string kind;
    ResourceId source_id;
    ResourceId target_id;
    std::optional<ResourceId> context_id;
    std::optional<ResourceId> supersedes;
    Attributes metadata;
    Provenance provenance;
};

struct DefineContextOp {
    SpaceId space_id;
    std::optional<ResourceId> id;
    std::string kind;
    std::vector<ResourceId> member_ids;
    Attributes metadata;
    Provenance provenance;
};

struct TransitionStatusOp {
    SpaceId space_id;
    ResourceId target_id;
    AssertionStatus new_status;
    Provenance provenance;
};

struct ComposeSpacesOp {
    SpaceId new_space_id;
    std::vector<StateId> constituent_state_ids;
    Attributes metadata;
    Provenance provenance;
};

struct CorrespondOp {
    SpaceId space_id;
    std::optional<ResourceId> id;
    std::string kind;
    StateId left_state_id;
    ResourceId left_resource_id;
    StateId right_state_id;
    ResourceId right_resource_id;
    Attributes metadata;
    Provenance provenance;
};

using Operation = std::variant<
    CreateSpaceOp,
    RegisterMaterialityOp,
    ConstituteIdentityOp,
    CharacterizeOp,
    RelateOp,
    DefineContextOp,
    TransitionStatusOp,
    ComposeSpacesOp,
    CorrespondOp>;

enum class KernelErrorCode {
    InvalidIdentifier,
    InvalidParameter,
    SpaceAlreadyExists,
    SpaceNotFound,
    StateNotFound,
    ResourceAlreadyExists,
    ResourceNotFound,
    InvalidResourceKind,
    MissingProvenance,
    ImmutableResource,
    InvalidTransition,
    CompositionConflict,
    InvariantViolation,
    SerializationError,
    IOError,
    UnknownOperation,
    UnsupportedContractVersion,
    MigrationRequired,
};

[[nodiscard]] constexpr std::string_view to_string(KernelErrorCode code) noexcept {
    switch (code) {
        case KernelErrorCode::InvalidIdentifier: return "INVALID_IDENTIFIER";
        case KernelErrorCode::InvalidParameter: return "INVALID_PARAMETER";
        case KernelErrorCode::SpaceAlreadyExists: return "SPACE_ALREADY_EXISTS";
        case KernelErrorCode::SpaceNotFound: return "SPACE_NOT_FOUND";
        case KernelErrorCode::StateNotFound: return "STATE_NOT_FOUND";
        case KernelErrorCode::ResourceAlreadyExists: return "RESOURCE_ALREADY_EXISTS";
        case KernelErrorCode::ResourceNotFound: return "RESOURCE_NOT_FOUND";
        case KernelErrorCode::InvalidResourceKind: return "INVALID_RESOURCE_KIND";
        case KernelErrorCode::MissingProvenance: return "MISSING_PROVENANCE";
        case KernelErrorCode::ImmutableResource: return "IMMUTABLE_RESOURCE";
        case KernelErrorCode::InvalidTransition: return "INVALID_TRANSITION";
        case KernelErrorCode::CompositionConflict: return "COMPOSITION_CONFLICT";
        case KernelErrorCode::InvariantViolation: return "INVARIANT_VIOLATION";
        case KernelErrorCode::SerializationError: return "SERIALIZATION_ERROR";
        case KernelErrorCode::IOError: return "IO_ERROR";
        case KernelErrorCode::UnknownOperation: return "UNKNOWN_OPERATION";
        case KernelErrorCode::UnsupportedContractVersion: return "UNSUPPORTED_CONTRACT_VERSION";
        case KernelErrorCode::MigrationRequired: return "MIGRATION_REQUIRED";
    }
    return "UNKNOWN_ERROR";
}

struct KernelError {
    KernelErrorCode code = KernelErrorCode::InvalidParameter;
    std::string message;
    std::string detail;
};

struct TransitionOutcome {
    KernelState state;
    StateId resulting_state_id;
    std::optional<ResourceId> resource_id;
    TransitionRecord transition;
};

[[nodiscard]] std::string_view operation_name(const Operation& op) noexcept;
[[nodiscard]] json::Value operation_params_to_json(const Operation& op);
[[nodiscard]] std::expected<Operation, KernelError> operation_from_json(
    std::string_view op_name, const json::Value& params);

}  // namespace rrsk

