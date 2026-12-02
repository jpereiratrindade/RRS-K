#pragma once

#include "rrsk/json.hpp"
#include "rrsk/state.hpp"

#include <optional>
#include <string_view>

namespace rrsk::contract {

inline constexpr std::string_view kContractVersion = "rrsk/0.1";

struct ContractResult {
    json::Value response;
    std::optional<KernelState> updated_state;
    bool ok = false;
};

/// Executes a single versioned "rrsk/0.1" JSON request against the kernel without duplicating logic.
[[nodiscard]] ContractResult execute_json(const KernelState& state, const json::Value& request);

}  // namespace rrsk::contract

