#pragma once

#include "rrsk/operations.hpp"
#include "rrsk/state.hpp"

#include <expected>
#include <filesystem>

namespace rrsk {

/// Atomically persists the KernelState snapshot and companion NDJSON transition log.
[[nodiscard]] std::expected<void, KernelError> save_store(
    const KernelState& state, const std::filesystem::path& snapshot_path);

/// Loads a KernelState snapshot and verifies all 9 invariants including SHA-256 state digests.
[[nodiscard]] std::expected<KernelState, KernelError> load_store(
    const std::filesystem::path& snapshot_path);

}  // namespace rrsk

