#include "rrsk/json.hpp"

#include <charconv>
#include <format>

namespace rrsk::json {

std::optional<bool> Value::as_bool() const noexcept {
    if (const auto* p = std::get_if<bool>(&data)) {
        return *p;
    }
    return std::nullopt;
}

std::optional<std::int64_t> Value::as_int() const noexcept {
    if (const auto* p = std::get_if<std::int64_t>(&data)) {
        return *p;
    }
    return std::nullopt;
}

std::optional<std::string_view> Value::as_string() const noexcept {
    if (const auto* p = std::get_if<std::string>(&data)) {
        return std::string_view(*p);
    }
    return std::nullopt;
}

const Array* Value::as_array() const noexcept { return std::get_if<Array>(&data); }
Array* Value::as_array() noexcept { return std::get_if<Array>(&data); }
const Object* Value::as_object() const noexcept { return std::get_if<Object>(&data); }
Object* Value::as_object() noexcept { return std::get_if<Object>(&data); }

const Value* Value::find(std::string_view key) const noexcept {
    const auto* obj = as_object();
    if (!obj) {
        return nullptr;
    }
    const auto it = obj->find(std::string(key));
    if (it == obj->end()) {
        return nullptr;
    }
    return &it->second;
}

namespace {

constexpr int kMaxNestingDepth = 256;

class Parser {
public:
    explicit Parser(std::string_view input) : input_(input) {}

    [[nodiscard]] std::expected<Value, std::string> parse_root() {
        skip_ws();
        auto val = parse_value(0);
        if (!val) {
            return std::unexpected(val.error());
        }
        skip_ws();
        if (pos_ != input_.size()) {
            return std::unexpected(error_at("Unexpected trailing characters in JSON input"));
        }
        return val;
    }

private:
    std::string_view input_;
    std::size_t pos_ = 0;

    [[nodiscard]] std::string error_at(std::string_view msg) const {
        return std::format("{} at byte offset {}", msg, pos_);
    }

    void skip_ws() noexcept {
        while (pos_ < input_.size()) {
            const char c = input_[pos_];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    [[nodiscard]] std::expected<Value, std::string> parse_value(int depth) {
        if (depth > kMaxNestingDepth) {
            return std::unexpected(error_at("Maximum JSON nesting depth exceeded"));
        }
        if (pos_ >= input_.size()) {
            return std::unexpected(error_at("Unexpected end of JSON input"));
        }

        const char c = input_[pos_];
        switch (c) {
            case 'n':
                return parse_literal("null", Value{nullptr});
            case 't':
                return parse_literal("true", Value{true});
            case 'f':
                return parse_literal("false", Value{false});
            case '"': {
                auto s = parse_string();
                if (!s) {
                    return std::unexpected(s.error());
                }
                return Value{std::move(*s)};
            }
            case '[':
                return parse_array(depth + 1);
            case '{':
                return parse_object(depth + 1);
            default:
                if (c == '-' || (c >= '0' && c <= '9')) {
                    return parse_integer();
                }
                return std::unexpected(error_at("Unexpected token in JSON"));
        }
    }

    [[nodiscard]] std::expected<Value, std::string> parse_literal(std::string_view literal, Value out) {
        if (input_.substr(pos_, literal.size()) != literal) {
            return std::unexpected(error_at(std::format("Invalid literal, expected '{}'", literal)));
        }
        pos_ += literal.size();
        return out;
    }

    [[nodiscard]] std::expected<std::uint32_t, std::string> parse_hex4() {
        if (pos_ + 4 > input_.size()) {
            return std::unexpected(error_at("Incomplete unicode escape sequence"));
        }
        std::uint32_t code = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = input_[pos_++];
            code <<= 4u;
            if (c >= '0' && c <= '9') {
                code |= static_cast<std::uint32_t>(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                code |= static_cast<std::uint32_t>(c - 'a' + 10);
            } else if (c >= 'A' && c <= 'F') {
                code |= static_cast<std::uint32_t>(c - 'A' + 10);
            } else {
                return std::unexpected(error_at("Invalid hex digit in unicode escape"));
            }
        }
        return code;
    }

    static void append_utf8(std::string& out, std::uint32_t cp) {
        if (cp <= 0x7Fu) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FFu) {
            out.push_back(static_cast<char>(0xC0u | (cp >> 6u)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0xFFFFu) {
            out.push_back(static_cast<char>(0xE0u | (cp >> 12u)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else {
            out.push_back(static_cast<char>(0xF0u | (cp >> 18u)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 12u) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }

    [[nodiscard]] std::expected<std::string, std::string> parse_string() {
        if (pos_ >= input_.size() || input_[pos_] != '"') {
            return std::unexpected(error_at("Expected '\"'"));
        }
        ++pos_;
        std::string out;
        while (pos_ < input_.size()) {
            const unsigned char uc = static_cast<unsigned char>(input_[pos_++]);
            if (uc == '"') {
                return out;
            }
            if (uc < 0x20u) {
                return std::unexpected(error_at("Unescaped control character in JSON string"));
            }
            if (uc != '\\') {
                out.push_back(static_cast<char>(uc));
                continue;
            }
            if (pos_ >= input_.size()) {
                return std::unexpected(error_at("Unterminated escape sequence"));
            }
            const char esc = input_[pos_++];
            switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    auto cp = parse_hex4();
                    if (!cp) {
                        return std::unexpected(cp.error());
                    }
                    std::uint32_t code = *cp;
                    if (code >= 0xD800u && code <= 0xDBFFu) {
                        if (pos_ + 2 > input_.size() || input_[pos_] != '\\' || input_[pos_ + 1] != 'u') {
                            return std::unexpected(error_at("Missing low surrogate in UTF-16 escape"));
                        }
                        pos_ += 2;
                        auto low = parse_hex4();
                        if (!low) {
                            return std::unexpected(low.error());
                        }
                        if (*low < 0xDC00u || *low > 0xDFFFu) {
                            return std::unexpected(error_at("Invalid low surrogate in UTF-16 escape"));
                        }
                        code = 0x10000u + (((code - 0xD800u) << 10u) | (*low - 0xDC00u));
                    } else if (code >= 0xDC00u && code <= 0xDFFFu) {
                        return std::unexpected(error_at("Unexpected lone low surrogate in UTF-16 escape"));
                    }
                    append_utf8(out, code);
                    break;
                }
                default:
                    return std::unexpected(error_at("Invalid escape sequence in JSON string"));
            }
        }
        return std::unexpected(error_at("Unterminated JSON string"));
    }

    [[nodiscard]] std::expected<Value, std::string> parse_integer() {
        const std::size_t start = pos_;
        if (input_[pos_] == '-') {
            ++pos_;
        }
        if (pos_ >= input_.size() || input_[pos_] < '0' || input_[pos_] > '9') {
            return std::unexpected(error_at("Invalid number literal"));
        }
        if (input_[pos_] == '0') {
            ++pos_;
            if (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') {
                return std::unexpected(error_at("Leading zeros are forbidden in JSON numbers"));
            }
        } else {
            while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') {
                ++pos_;
            }
        }
        if (pos_ < input_.size() &&
            (input_[pos_] == '.' || input_[pos_] == 'e' || input_[pos_] == 'E')) {
            return std::unexpected(
                error_at("Floating-point numbers are not supported in canonical integer JSON"));
        }
        std::int64_t val = 0;
        const auto [ptr, ec] = std::from_chars(input_.data() + start, input_.data() + pos_, val);
        if (ec != std::errc{} || ptr != input_.data() + pos_) {
            return std::unexpected(error_at("Integer out of 64-bit signed range"));
        }
        return Value{val};
    }

    [[nodiscard]] std::expected<Value, std::string> parse_array(int depth) {
        ++pos_;  // '['
        Array arr;
        skip_ws();
        if (pos_ < input_.size() && input_[pos_] == ']') {
            ++pos_;
            return Value{std::move(arr)};
        }
        while (true) {
            skip_ws();
            auto elem = parse_value(depth);
            if (!elem) {
                return std::unexpected(elem.error());
            }
            arr.push_back(std::move(*elem));
            skip_ws();
            if (pos_ >= input_.size()) {
                return std::unexpected(error_at("Unterminated JSON array"));
            }
            if (input_[pos_] == ']') {
                ++pos_;
                return Value{std::move(arr)};
            }
            if (input_[pos_] != ',') {
                return std::unexpected(error_at("Expected ',' or ']' in JSON array"));
            }
            ++pos_;
        }
    }

    [[nodiscard]] std::expected<Value, std::string> parse_object(int depth) {
        ++pos_;  // '{'
        Object obj;
        skip_ws();
        if (pos_ < input_.size() && input_[pos_] == '}') {
            ++pos_;
            return Value{std::move(obj)};
        }
        while (true) {
            skip_ws();
            auto key = parse_string();
            if (!key) {
                return std::unexpected(key.error());
            }
            skip_ws();
            if (pos_ >= input_.size() || input_[pos_] != ':') {
                return std::unexpected(error_at("Expected ':' after object key"));
            }
            ++pos_;
            skip_ws();
            auto val = parse_value(depth);
            if (!val) {
                return std::unexpected(val.error());
            }
            obj.insert_or_assign(std::move(*key), std::move(*val));
            skip_ws();
            if (pos_ >= input_.size()) {
                return std::unexpected(error_at("Unterminated JSON object"));
            }
            if (input_[pos_] == '}') {
                ++pos_;
                return Value{std::move(obj)};
            }
            if (input_[pos_] != ',') {
                return std::unexpected(error_at("Expected ',' or '}' in JSON object"));
            }
            ++pos_;
        }
    }
};

void escape_string(std::string& out, std::string_view s) {
    out.push_back('"');
    for (const unsigned char uc : s) {
        switch (uc) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (uc < 0x20u) {
                    out += std::format("\\u{:04x}", static_cast<unsigned int>(uc));
                } else {
                    out.push_back(static_cast<char>(uc));
                }
                break;
        }
    }
    out.push_back('"');
}

void dump_impl(std::string& out, const Value& v, bool pretty, int indent, int depth) {
    if (v.is_null()) {
        out += "null";
    } else if (const auto b = v.as_bool()) {
        out += (*b ? "true" : "false");
    } else if (const auto n = v.as_int()) {
        out += std::format("{}", *n);
    } else if (const auto s = v.as_string()) {
        escape_string(out, *s);
    } else if (const auto* arr = v.as_array()) {
        if (arr->empty()) {
            out += "[]";
            return;
        }
        out.push_back('[');
        for (std::size_t i = 0; i < arr->size(); ++i) {
            if (i > 0) {
                out.push_back(',');
            }
            if (pretty) {
                out.push_back('\n');
                out.append(static_cast<std::size_t>((depth + 1) * indent), ' ');
            }
            dump_impl(out, (*arr)[i], pretty, indent, depth + 1);
        }
        if (pretty) {
            out.push_back('\n');
            out.append(static_cast<std::size_t>(depth * indent), ' ');
        }
        out.push_back(']');
    } else if (const auto* obj = v.as_object()) {
        if (obj->empty()) {
            out += "{}";
            return;
        }
        out.push_back('{');
        bool first = true;
        for (const auto& [k, val] : *obj) {
            if (!first) {
                out.push_back(',');
            }
            first = false;
            if (pretty) {
                out.push_back('\n');
                out.append(static_cast<std::size_t>((depth + 1) * indent), ' ');
            }
            escape_string(out, k);
            out.push_back(':');
            if (pretty) {
                out.push_back(' ');
            }
            dump_impl(out, val, pretty, indent, depth + 1);
        }
        if (pretty) {
            out.push_back('\n');
            out.append(static_cast<std::size_t>(depth * indent), ' ');
        }
        out.push_back('}');
    }
}

}  // namespace

std::expected<Value, std::string> parse(std::string_view input) {
    Parser parser(input);
    return parser.parse_root();
}

std::string dump(const Value& value, bool pretty, int indent) {
    std::string out;
    dump_impl(out, value, pretty, indent, 0);
    return out;
}

}  // namespace rrsk::json

