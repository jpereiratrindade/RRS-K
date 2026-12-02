#pragma once

#include "rrsk/operations.hpp"
#include "rrsk/state.hpp"
#include "rrsk/types.hpp"

#include <cstddef>
#include <expected>
#include <filesystem>

namespace rrsk {

struct MigrationOptions {
    std::filesystem::path input_path;
    std::filesystem::path output_path;
    Provenance provenance;
};

struct MigrationOutcome {
    KernelState migrated_state;
    MigrationRecord record;
    std::size_t states_migrated = 0;
    std::size_t transitions_preserved = 0;
};

/// Explicitly migrates a verified legacy/transitional store (rrsk-store/0.1) into a new
/// rrsk-store/0.2 file with explicit rrsk-digest/0.2 and portable cryptographic MigrationRecord proofs.
/// Never modifies or overwrites `input_path` or its companion journal.
[[nodiscard]] std::expected<MigrationOutcome, KernelError> migrate_store_file(
    const MigrationOptions& opts);

}  // namespace rrsk

