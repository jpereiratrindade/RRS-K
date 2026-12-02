#include "rrsk/persistence.hpp"
#include "rrsk/invariants.hpp"
#include "rrsk/json.hpp"

#include <format>
#include <fstream>
#include <sstream>
#include <system_error>

namespace rrsk {
namespace {

[[nodiscard]] std::expected<void, KernelError> write_atomic_file(
    const std::filesystem::path& target_path, std::string_view content) {
    std::error_code ec;
    const auto parent = target_path.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            return std::unexpected(KernelError{
                KernelErrorCode::IOError,
                std::format("Failed to create parent directory '{}': {}", parent.string(), ec.message()),
                target_path.string()});
        }
    }

    const auto tmp_path = std::filesystem::path(target_path.string() + ".tmp");
    {
        std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
        if (!out) {
            return std::unexpected(KernelError{
                KernelErrorCode::IOError,
                std::format("Failed to open temporary file '{}'", tmp_path.string()),
                tmp_path.string()});
        }
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        out.flush();
        if (!out.good()) {
            out.close();
            std::filesystem::remove(tmp_path, ec);
            return std::unexpected(KernelError{
                KernelErrorCode::IOError,
                std::format("Failed while writing temporary file '{}'", tmp_path.string()),
                tmp_path.string()});
        }
    }

    std::filesystem::rename(tmp_path, target_path, ec);
    if (ec) {
        std::error_code rm_ec;
        std::filesystem::remove(tmp_path, rm_ec);
        return std::unexpected(KernelError{
            KernelErrorCode::IOError,
            std::format("Failed to atomically rename '{}' to '{}': {}",
                        tmp_path.string(), target_path.string(), ec.message()),
            target_path.string()});
    }
    return {};
}

[[nodiscard]] std::filesystem::path companion_transitions_path(const std::filesystem::path& snapshot_path) {
    auto p = snapshot_path;
    p.replace_extension(".transitions.ndjson");
    return p;
}

}  // namespace

std::expected<void, KernelError> save_store(
    const KernelState& state, const std::filesystem::path& snapshot_path) {
    const auto snapshot_json = json::dump(to_json(state), true, 2) + "\n";
    if (auto res = write_atomic_file(snapshot_path, snapshot_json); !res) {
        return res;
    }

    std::string ndjson;
    for (const auto& tr : state.transition_log) {
        ndjson += json::dump(to_json(tr), false);
        ndjson.push_back('\n');
    }
    if (auto res = write_atomic_file(companion_transitions_path(snapshot_path), ndjson); !res) {
        return res;
    }
    return {};
}

std::expected<KernelState, KernelError> load_store(const std::filesystem::path& snapshot_path) {
    std::ifstream in(snapshot_path, std::ios::binary);
    if (!in) {
        return std::unexpected(KernelError{
            KernelErrorCode::IOError,
            std::format("Failed to open store '{}'", snapshot_path.string()),
            snapshot_path.string()});
    }

    std::ostringstream buf;
    buf << in.rdbuf();
    if (!in.good() && !in.eof()) {
        return std::unexpected(KernelError{
            KernelErrorCode::IOError,
            std::format("Failed to read store '{}'", snapshot_path.string()),
            snapshot_path.string()});
    }

    auto parsed = json::parse(buf.str());
    if (!parsed) {
        return std::unexpected(KernelError{
            KernelErrorCode::SerializationError,
            std::format("Invalid JSON in store '{}': {}", snapshot_path.string(), parsed.error()),
            snapshot_path.string()});
    }

    auto ks = kernel_state_from_json(*parsed);
    if (!ks) {
        return std::unexpected(KernelError{
            KernelErrorCode::SerializationError,
            std::format("Invalid store payload in '{}': {}", snapshot_path.string(), ks.error()),
            snapshot_path.string()});
    }

    const auto report = verify_invariants(*ks);
    if (!report.ok()) {
        const auto& first = report.violations.front();
        return std::unexpected(KernelError{
            KernelErrorCode::InvariantViolation,
            std::format("Loaded store failed invariant '{}': {}",
                        to_string(first.invariant), first.message),
            first.resource_id.empty() ? first.state_id : first.resource_id});
    }

    return std::move(*ks);
}

}  // namespace rrsk

