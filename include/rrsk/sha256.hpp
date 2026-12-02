#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace rrsk {

/// Computes the raw 256-bit SHA-256 digest of a byte span.
[[nodiscard]] std::array<std::uint8_t, 32> sha256_bytes(std::span<const std::byte> data);

/// Computes the lowercase hexadecimal SHA-256 digest of a byte span.
[[nodiscard]] std::string sha256_hex(std::span<const std::byte> data);

/// Computes the lowercase hexadecimal SHA-256 digest of a UTF-8 text view.
[[nodiscard]] std::string sha256_hex(std::string_view text);

}  // namespace rrsk

