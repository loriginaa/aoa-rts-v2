#include "sim/json_lite.hpp"

#include <cstddef>
#include <limits>

namespace aoa {
namespace sim {
namespace json {

namespace {

constexpr size_t kMaxNestingDepth = 128u;
constexpr size_t kMaxFracDigits = 9u;

const std::string& empty_string() noexcept {
    static const std::string kEmpty;
    return kEmpty;
}

const JsonValue::Array& empty_array() noexcept {
    static const JsonValue::Array kEmpty;
    return kEmpty;
}

const JsonValue::Object& empty_object() noexcept {
    static const JsonValue::Object kEmpty;
    return kEmpty;
}

bool is_whitespace(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

bool is_digit(char c) noexcept {
    return c >= '0' && c <= '9';
}

int hex_val(char c) noexcept {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return 10 + (c - 'a');
    }
    if (c >= 'A' && c <= 'F') {
        return 10 + (c - 'A');
    }
    return -1;
}

void append_utf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | ((cp >> 6) & 0x1Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | ((cp >> 12) & 0x0Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | ((cp >> 18) & 0x07u)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

class Parser {
public:
    explicit Parser(std::string_view input) noexcept : src_(input), pos_(0u) {}

    JsonParseResult parse() {
        JsonParseResult res;
        skip_ws();
        if (pos_ >= src_.size()) {
            res.error = "Empty JSON input";
            return res;
        }
        if (!parse_value(res.root, 0u)) {
            res.error = error_;
            res.root = JsonValue{};
            return res;
        }
        skip_ws();
        if (pos_ != src_.size()) {
            res.error = "Trailing characters after JSON root value";
            res.root = JsonValue{};
            return res;
        }
        res.ok = true;
        return res;
    }

private:
    std::string_view src_;
    size_t pos_;
    std::string error_;

    bool fail(const char* msg) {
        if (error_.empty()) {
            error_ = msg;
        }
        return false;
    }

    void skip_ws() noexcept {
        while (pos_ < src_.size() && is_whitespace(src_[pos_])) {
            ++pos_;
        }
    }

    bool parse_value(JsonValue& out, size_t depth) {
        if (depth > kMaxNestingDepth) {
            return fail("Maximum JSON nesting depth exceeded");
        }
        skip_ws();
        if (pos_ >= src_.size()) {
            return fail("Unexpected end of JSON input");
        }
        const char c = src_[pos_];
        if (c == '{') {
            return parse_object(out, depth);
        }
        if (c == '[') {
            return parse_array(out, depth);
        }
        if (c == '"') {
            std::string s;
            if (!parse_string(s)) {
                return false;
            }
            out = JsonValue::make_string(std::move(s));
            return true;
        }
        if (c == 't') {
            return parse_literal("true", JsonValue::make_bool(true), out);
        }
        if (c == 'f') {
            return parse_literal("false", JsonValue::make_bool(false), out);
        }
        if (c == 'n') {
            return parse_literal("null", JsonValue::make_null(), out);
        }
        if (c == '-' || is_digit(c)) {
            return parse_number(out);
        }
        return fail("Unexpected token in JSON");
    }

    bool parse_literal(std::string_view lit, JsonValue val, JsonValue& out) {
        if (src_.substr(pos_, lit.size()) != lit) {
            return fail("Invalid JSON literal");
        }
        pos_ += lit.size();
        out = std::move(val);
        return true;
    }

    bool parse_hex4(uint32_t& out_cp) {
        if (pos_ + 4u > src_.size()) {
            return fail("Truncated \\uXXXX escape");
        }
        uint32_t v = 0u;
        for (size_t i = 0u; i < 4u; ++i) {
            const int d = hex_val(src_[pos_ + i]);
            if (d < 0) {
                return fail("Invalid hex digit in \\uXXXX escape");
            }
            v = (v << 4) | static_cast<uint32_t>(d);
        }
        pos_ += 4u;
        out_cp = v;
        return true;
    }

    bool parse_string(std::string& out) {
        if (pos_ >= src_.size() || src_[pos_] != '"') {
            return fail("Expected '\"'");
        }
        ++pos_;
        out.clear();
        while (pos_ < src_.size()) {
            const char c = src_[pos_++];
            if (c == '"') {
                return true;
            }
            if (static_cast<unsigned char>(c) < 0x20u) {
                return fail("Unescaped control character in JSON string");
            }
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (pos_ >= src_.size()) {
                return fail("Unterminated escape sequence in JSON string");
            }
            const char esc = src_[pos_++];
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
                    uint32_t cp = 0u;
                    if (!parse_hex4(cp)) {
                        return false;
                    }
                    if (cp >= 0xD800u && cp <= 0xDBFFu) {
                        if (pos_ + 2u > src_.size() || src_[pos_] != '\\' ||
                            src_[pos_ + 1u] != 'u') {
                            return fail("Unpaired high UTF-16 surrogate");
                        }
                        pos_ += 2u;
                        uint32_t low = 0u;
                        if (!parse_hex4(low)) {
                            return false;
                        }
                        if (low < 0xDC00u || low > 0xDFFFu) {
                            return fail("Invalid low UTF-16 surrogate");
                        }
                        cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                    } else if (cp >= 0xDC00u && cp <= 0xDFFFu) {
                        return fail("Unexpected low UTF-16 surrogate");
                    }
                    append_utf8(out, cp);
                    break;
                }
                default:
                    return fail("Invalid escape sequence in JSON string");
            }
        }
        return fail("Unterminated JSON string");
    }

    bool parse_number(JsonValue& out) {
        const size_t start = pos_;
        bool neg = false;
        if (src_[pos_] == '-') {
            neg = true;
            ++pos_;
            if (pos_ >= src_.size() || !is_digit(src_[pos_])) {
                return fail("Expected digit after '-'");
            }
        }

        uint64_t int_part = 0ULL;
        const uint64_t max_int_mag = neg
            ? (static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) + 1ULL)
            : static_cast<uint64_t>(std::numeric_limits<int64_t>::max());

        if (src_[pos_] == '0') {
            ++pos_;
            if (pos_ < src_.size() && is_digit(src_[pos_])) {
                return fail("Leading zeros are not allowed in JSON numbers");
            }
        } else {
            while (pos_ < src_.size() && is_digit(src_[pos_])) {
                const uint64_t d = static_cast<uint64_t>(src_[pos_] - '0');
                if (int_part > (max_int_mag - d) / 10ULL) {
                    return fail("Integer literal overflows int64_t");
                }
                int_part = int_part * 10ULL + d;
                ++pos_;
            }
        }

        bool is_decimal = false;
        uint64_t frac_part = 0ULL;
        uint64_t frac_den = 1ULL;
        size_t frac_digits = 0u;

        if (pos_ < src_.size() && src_[pos_] == '.') {
            is_decimal = true;
            ++pos_;
            if (pos_ >= src_.size() || !is_digit(src_[pos_])) {
                return fail("Expected digit after '.' in decimal number");
            }
            if (int_part > 32768ULL) {
                return fail("Decimal integer part exceeds Fixed32 range");
            }
            while (pos_ < src_.size() && is_digit(src_[pos_])) {
                if (frac_digits < kMaxFracDigits) {
                    const uint64_t d = static_cast<uint64_t>(src_[pos_] - '0');
                    frac_part = frac_part * 10ULL + d;
                    frac_den *= 10ULL;
                    ++frac_digits;
                }
                ++pos_;
            }
        }

        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            return fail("Scientific notation is not supported in deterministic JSON");
        }

        if (pos_ == start) {
            return fail("Invalid number");
        }

        if (!is_decimal) {
            int64_t signed_val = 0;
            if (neg) {
                if (int_part == max_int_mag) {
                    signed_val = std::numeric_limits<int64_t>::min();
                } else {
                    signed_val = -static_cast<int64_t>(int_part);
                }
            } else {
                signed_val = static_cast<int64_t>(int_part);
            }
            out = JsonValue::make_int(signed_val);
            return true;
        }

        // Scale safely: int_part <= 32768, frac_den <= 10^9 => max mag <= 32768999999999 < INT64_MAX
        const int64_t mag = static_cast<int64_t>(int_part * frac_den + frac_part);
        const int64_t num = neg ? -mag : mag;
        const int64_t den = static_cast<int64_t>(frac_den);
        out = JsonValue::make_fixed(aoa::math::Fixed32::from_ratio(num, den));
        return true;
    }

    bool parse_array(JsonValue& out, size_t depth) {
        ++pos_; // consume '['
        JsonValue::Array arr;
        skip_ws();
        if (pos_ < src_.size() && src_[pos_] == ']') {
            ++pos_;
            out = JsonValue::make_array(std::move(arr));
            return true;
        }
        while (true) {
            JsonValue elem;
            if (!parse_value(elem, depth + 1u)) {
                return false;
            }
            arr.push_back(std::move(elem));
            skip_ws();
            if (pos_ >= src_.size()) {
                return fail("Unterminated JSON array");
            }
            if (src_[pos_] == ']') {
                ++pos_;
                out = JsonValue::make_array(std::move(arr));
                return true;
            }
            if (src_[pos_] != ',') {
                return fail("Expected ',' or ']' in JSON array");
            }
            ++pos_;
        }
    }

    bool parse_object(JsonValue& out, size_t depth) {
        ++pos_; // consume '{'
        JsonValue::Object obj;
        skip_ws();
        if (pos_ < src_.size() && src_[pos_] == '}') {
            ++pos_;
            out = JsonValue::make_object(std::move(obj));
            return true;
        }
        while (true) {
            skip_ws();
            if (pos_ >= src_.size() || src_[pos_] != '"') {
                return fail("Expected string key in JSON object");
            }
            std::string key;
            if (!parse_string(key)) {
                return false;
            }
            skip_ws();
            if (pos_ >= src_.size() || src_[pos_] != ':') {
                return fail("Expected ':' after object key");
            }
            ++pos_;
            JsonValue val;
            if (!parse_value(val, depth + 1u)) {
                return false;
            }
            obj.emplace_back(std::move(key), std::move(val));
            skip_ws();
            if (pos_ >= src_.size()) {
                return fail("Unterminated JSON object");
            }
            if (src_[pos_] == '}') {
                ++pos_;
                out = JsonValue::make_object(std::move(obj));
                return true;
            }
            if (src_[pos_] != ',') {
                return fail("Expected ',' or '}' in JSON object");
            }
            ++pos_;
        }
    }
};

} // namespace

JsonValue JsonValue::make_null() noexcept {
    return JsonValue{};
}

JsonValue JsonValue::make_bool(bool v) noexcept {
    JsonValue j;
    j.type_ = JsonType::Bool;
    j.bool_val_ = v;
    return j;
}

JsonValue JsonValue::make_int(int64_t v) noexcept {
    JsonValue j;
    j.type_ = JsonType::Int64;
    j.int_val_ = v;
    return j;
}

JsonValue JsonValue::make_fixed(aoa::math::Fixed32 v) noexcept {
    JsonValue j;
    j.type_ = JsonType::Fixed;
    j.fixed_val_ = v;
    return j;
}

JsonValue JsonValue::make_string(std::string v) {
    JsonValue j;
    j.type_ = JsonType::String;
    j.str_val_ = std::move(v);
    return j;
}

JsonValue JsonValue::make_array(Array v) {
    JsonValue j;
    j.type_ = JsonType::Array;
    j.arr_val_ = std::move(v);
    return j;
}

JsonValue JsonValue::make_object(Object v) {
    JsonValue j;
    j.type_ = JsonType::Object;
    j.obj_val_ = std::move(v);
    return j;
}

bool JsonValue::try_get_bool(bool& out) const noexcept {
    if (type_ != JsonType::Bool) {
        return false;
    }
    out = bool_val_;
    return true;
}

bool JsonValue::try_get_int64(int64_t& out) const noexcept {
    if (type_ != JsonType::Int64) {
        return false;
    }
    out = int_val_;
    return true;
}

bool JsonValue::try_get_fixed(aoa::math::Fixed32& out) const noexcept {
    if (type_ == JsonType::Fixed) {
        out = fixed_val_;
        return true;
    }
    if (type_ == JsonType::Int64) {
        out = aoa::math::Fixed32::from_ratio(int_val_, 1);
        return true;
    }
    return false;
}

bool JsonValue::try_get_string(std::string& out) const {
    if (type_ != JsonType::String) {
        return false;
    }
    out = str_val_;
    return true;
}

bool JsonValue::as_bool(bool def) const noexcept {
    return (type_ == JsonType::Bool) ? bool_val_ : def;
}

int64_t JsonValue::as_int64(int64_t def) const noexcept {
    return (type_ == JsonType::Int64) ? int_val_ : def;
}

aoa::math::Fixed32 JsonValue::as_fixed(aoa::math::Fixed32 def) const noexcept {
    aoa::math::Fixed32 v = def;
    return try_get_fixed(v) ? v : def;
}

const std::string& JsonValue::as_string() const noexcept {
    return (type_ == JsonType::String) ? str_val_ : empty_string();
}

const JsonValue::Array& JsonValue::as_array() const noexcept {
    return (type_ == JsonType::Array) ? arr_val_ : empty_array();
}

const JsonValue::Object& JsonValue::as_object() const noexcept {
    return (type_ == JsonType::Object) ? obj_val_ : empty_object();
}

const JsonValue* JsonValue::find(std::string_view key) const noexcept {
    if (type_ != JsonType::Object) {
        return nullptr;
    }
    for (const auto& kv : obj_val_) {
        if (kv.first == key) {
            return &kv.second;
        }
    }
    return nullptr;
}

JsonParseResult parse_json(std::string_view input) {
    Parser parser(input);
    return parser.parse();
}

} // namespace json
} // namespace sim
} // namespace aoa
