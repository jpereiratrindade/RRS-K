#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace rrsk::json {

struct Value;
using Array = std::vector<Value>;
using Object = std::map<std::string, Value>;

/// Canonical JSON value supporting null, boolean, 64-bit integer, string, array, and ordered object.
struct Value {
    using Storage = std::variant<std::nullptr_t, bool, std::int64_t, std::string, Array, Object>;

    Storage data{nullptr};

    Value() = default;
    Value(std::nullptr_t) noexcept : data(nullptr) {}
    Value(bool v) noexcept : data(v) {}
    Value(int v) noexcept : data(static_cast<std::int64_t>(v)) {}
    Value(std::int64_t v) noexcept : data(v) {}
    Value(std::uint64_t v) noexcept : data(static_cast<std::int64_t>(v)) {}
    Value(const char* v) : data(std::string(v)) {}
    Value(std::string_view v) : data(std::string(v)) {}
    Value(std::string v) : data(std::move(v)) {}
    Value(Array v) : data(std::move(v)) {}
    Value(Object v) : data(std::move(v)) {}

    [[nodiscard]] bool is_null() const noexcept { return std::holds_alternative<std::nullptr_t>(data); }
    [[nodiscard]] bool is_bool() const noexcept { return std::holds_alternative<bool>(data); }
    [[nodiscard]] bool is_int() const noexcept { return std::holds_alternative<std::int64_t>(data); }
    [[nodiscard]] bool is_string() const noexcept { return std::holds_alternative<std::string>(data); }
    [[nodiscard]] bool is_array() const noexcept { return std::holds_alternative<Array>(data); }
    [[nodiscard]] bool is_object() const noexcept { return std::holds_alternative<Object>(data); }

    [[nodiscard]] std::optional<bool> as_bool() const noexcept;
    [[nodiscard]] std::optional<std::int64_t> as_int() const noexcept;
    [[nodiscard]] std::optional<std::string_view> as_string() const noexcept;
    [[nodiscard]] const Array* as_array() const noexcept;
    [[nodiscard]] Array* as_array() noexcept;
    [[nodiscard]] const Object* as_object() const noexcept;
    [[nodiscard]] Object* as_object() noexcept;
    [[nodiscard]] const Value* find(std::string_view key) const noexcept;

    [[nodiscard]] friend bool operator==(const Value&, const Value&) = default;
};

/// Parses a strict RFC 8259 JSON document with 64-bit integer numbers.
[[nodiscard]] std::expected<Value, std::string> parse(std::string_view input);

/// Serializes a Value deterministically with sorted object keys.
[[nodiscard]] std::string dump(const Value& value, bool pretty = false, int indent = 2);

}  // namespace rrsk::json

