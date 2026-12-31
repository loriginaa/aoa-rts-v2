#ifndef AOA_SIM_JSON_LITE_HPP
#define AOA_SIM_JSON_LITE_HPP

#include "math/fixed32.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace aoa {
namespace sim {
namespace json {

enum class JsonType : uint8_t {
    Null = 0,
    Bool,
    Int64,
    Fixed,
    String,
    Array,
    Object
};

class JsonValue {
public:
    using Array = std::vector<JsonValue>;
    using Object = std::vector<std::pair<std::string, JsonValue>>;

    JsonValue() noexcept = default;

    static JsonValue make_null() noexcept;
    static JsonValue make_bool(bool v) noexcept;
    static JsonValue make_int(int64_t v) noexcept;
    static JsonValue make_fixed(aoa::math::Fixed32 v) noexcept;
    static JsonValue make_string(std::string v);
    static JsonValue make_array(Array v);
    static JsonValue make_object(Object v);

    JsonType type() const noexcept { return type_; }
    bool is_null() const noexcept { return type_ == JsonType::Null; }
    bool is_bool() const noexcept { return type_ == JsonType::Bool; }
    bool is_int() const noexcept { return type_ == JsonType::Int64; }
    bool is_fixed() const noexcept { return type_ == JsonType::Fixed; }
    bool is_number() const noexcept {
        return type_ == JsonType::Int64 || type_ == JsonType::Fixed;
    }
    bool is_string() const noexcept { return type_ == JsonType::String; }
    bool is_array() const noexcept { return type_ == JsonType::Array; }
    bool is_object() const noexcept { return type_ == JsonType::Object; }

    bool try_get_bool(bool& out) const noexcept;
    bool try_get_int64(int64_t& out) const noexcept;
    bool try_get_fixed(aoa::math::Fixed32& out) const noexcept;
    bool try_get_string(std::string& out) const;

    bool as_bool(bool def = false) const noexcept;
    int64_t as_int64(int64_t def = 0) const noexcept;
    aoa::math::Fixed32 as_fixed(
        aoa::math::Fixed32 def = aoa::math::Fixed32::zero()) const noexcept;
    const std::string& as_string() const noexcept;
    const Array& as_array() const noexcept;
    const Object& as_object() const noexcept;

    const JsonValue* find(std::string_view key) const noexcept;

private:
    JsonType type_ = JsonType::Null;
    bool bool_val_ = false;
    int64_t int_val_ = 0;
    aoa::math::Fixed32 fixed_val_ = aoa::math::Fixed32::zero();
    std::string str_val_;
    Array arr_val_;
    Object obj_val_;
};

struct JsonParseResult {
    bool ok = false;
    std::string error;
    JsonValue root;
};

JsonParseResult parse_json(std::string_view input);

} // namespace json
} // namespace sim
} // namespace aoa

#endif // AOA_SIM_JSON_LITE_HPP
