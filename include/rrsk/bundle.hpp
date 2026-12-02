#pragma once

#include "rrsk/json.hpp"
#include "rrsk/operations.hpp"
#include "rrsk/state.hpp"
#include "rrsk/types.hpp"

#include <cstddef>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>

namespace rrsk {

inline constexpr std::string_view kBundleFormat = "rrsk-space-bundle/0.1";

/// Self-contained portable artifact encapsulating a space and its transitive causal closure.
struct SpaceBundle {
    std::string format = std::string(kBundleFormat);
    SpaceId root_space_id;
    StateId exported_head_state_id;
    KernelState payload;
    std::string bundle_digest;
};

struct ImportBundleOutcome {
    KernelState state;
    SpaceId root_space_id;
    StateId head_state_id;
    std::size_t applied_transitions = 0;
    std::size_t skipped_identical_states = 0;
};

/// Exports `space_id` together with its minimal transitive dependency closure as a verified SpaceBundle.
[[nodiscard]] std::expected<SpaceBundle, KernelError> export_space_bundle(
    const KernelState& state, const SpaceId& space_id);

/// Verifies bundle format, SHA-256 bundle_digest, all 9 invariants, and deterministic replay.
[[nodiscard]] std::expected<void, KernelError> verify_space_bundle(const SpaceBundle& bundle);

/// Atomically imports a verified SpaceBundle into `target` (idempotent on identical states, rejects conflicts).
[[nodiscard]] std::expected<ImportBundleOutcome, KernelError> import_space_bundle(
    const KernelState& target, const SpaceBundle& bundle);

[[nodiscard]] json::Value to_json(const SpaceBundle& bundle);
[[nodiscard]] std::expected<SpaceBundle, KernelError> space_bundle_from_json(const json::Value& v);

[[nodiscard]] std::expected<void, KernelError> save_space_bundle(
    const SpaceBundle& bundle, const std::filesystem::path& path);
[[nodiscard]] std::expected<SpaceBundle, KernelError> load_space_bundle(
    const std::filesystem::path& path);

}  // namespace rrsk

