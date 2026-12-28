#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace tome::net {

class JsonValue {
public:
    enum class Type {
        Null,
        Bool,
        Number,
        String,
        Array,
        Object
    };

    using Array = std::vector<JsonValue>;
    using Object = std::vector<std::pair<std::string, JsonValue>>;

    JsonValue() = default;
    static JsonValue make_null() { return JsonValue{}; }
    static JsonValue make_bool(bool v);
    static JsonValue make_number(double v);
    static JsonValue make_int(int64_t v);
    static JsonValue make_string(std::string v);
    static JsonValue make_array(Array v = {});
    static JsonValue make_object(Object v = {});

    Type type() const { return type_; }
    bool is_null() const { return type_ == Type::Null; }
    bool is_bool() const { return type_ == Type::Bool; }
    bool is_number() const { return type_ == Type::Number; }
    bool is_string() const { return type_ == Type::String; }
    bool is_array() const { return type_ == Type::Array; }
    bool is_object() const { return type_ == Type::Object; }

    bool as_bool(bool def = false) const;
    double as_double(double def = 0.0) const;
    int64_t as_int64(int64_t def = 0) const;
    std::string as_string(const std::string& def = "") const;

    const Array& as_array() const { return array_val_; }
    Array& as_array() { return array_val_; }
    const Object& as_object() const { return object_val_; }
    Object& as_object() { return object_val_; }

    std::size_t size() const;
    const JsonValue& at(std::size_t index) const;
    const JsonValue& get(const std::string& key) const;
    bool contains(const std::string& key) const;
    void set(const std::string& key, JsonValue value);
    void push_back(JsonValue value);

    // Parses RFC 8259 JSON into `out`. Never throws.
    static bool parse(const std::string& input, JsonValue& out, std::string* error_out = nullptr);

    // Serializes to compact RFC 8259 JSON.
    std::string dump() const;

private:
    Type type_ = Type::Null;
    bool bool_val_ = false;
    double number_val_ = 0.0;
    std::string string_val_;
    Array array_val_;
    Object object_val_;
};

}  // namespace tome::net
