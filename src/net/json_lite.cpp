#include "net/json_lite.hpp"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <limits>
#include <sstream>

namespace tome::net {
namespace {

constexpr int kMaxDepth = 64;

const JsonValue& null_value() {
    static const JsonValue kNull{};
    return kNull;
}

void append_utf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0x10FFFFu) {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

void escape_json_string(std::string& out, const std::string& s) {
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20u) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
}

class Parser {
public:
    explicit Parser(const std::string& input) : s_(input) {}

    bool parse_root(JsonValue& out, std::string* error_out) {
        skip_ws();
        if (!parse_value(out, 0)) {
            if (error_out) *error_out = err_;
            return false;
        }
        skip_ws();
        if (pos_ != s_.size()) {
            set_error("Trailing characters after JSON value");
            if (error_out) *error_out = err_;
            return false;
        }
        return true;
    }

private:
    const std::string& s_;
    std::size_t pos_ = 0;
    std::string err_;

    bool set_error(const std::string& msg) {
        if (err_.empty()) {
            err_ = msg + " at offset " + std::to_string(pos_);
        }
        return false;
    }

    char peek() const { return pos_ < s_.size() ? s_[pos_] : '\0'; }
    char next() { return pos_ < s_.size() ? s_[pos_++] : '\0'; }

    void skip_ws() {
        while (pos_ < s_.size()) {
            char c = s_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    bool parse_hex4(uint32_t& val) {
        if (pos_ + 4 > s_.size()) return set_error("Truncated unicode escape");
        val = 0;
        for (int i = 0; i < 4; ++i) {
            char c = s_[pos_++];
            val <<= 4;
            if (c >= '0' && c <= '9') val |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') val |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') val |= static_cast<uint32_t>(c - 'A' + 10);
            else return set_error("Invalid hex digit in unicode escape");
        }
        return true;
    }

    bool parse_string(std::string& out) {
        if (next() != '"') return set_error("Expected '\"'");
        out.clear();
        while (pos_ < s_.size()) {
            unsigned char c = static_cast<unsigned char>(next());
            if (c == '"') return true;
            if (c < 0x20u) return set_error("Unescaped control character in string");
            if (c == '\\') {
                if (pos_ >= s_.size()) return set_error("Truncated escape sequence");
                char esc = next();
                switch (esc) {
                    case '"':  out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/':  out.push_back('/'); break;
                    case 'b':  out.push_back('\b'); break;
                    case 'f':  out.push_back('\f'); break;
                    case 'n':  out.push_back('\n'); break;
                    case 'r':  out.push_back('\r'); break;
                    case 't':  out.push_back('\t'); break;
                    case 'u': {
                        uint32_t cp = 0;
                        if (!parse_hex4(cp)) return false;
                        if (cp >= 0xD800u && cp <= 0xDBFFu) {
                            if (pos_ + 2 <= s_.size() && s_[pos_] == '\\' && s_[pos_ + 1] == 'u') {
                                pos_ += 2;
                                uint32_t low = 0;
                                if (!parse_hex4(low)) return false;
                                if (low >= 0xDC00u && low <= 0xDFFFu) {
                                    cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                                } else {
                                    return set_error("Invalid low surrogate");
                                }
                            } else {
                                return set_error("Missing low surrogate");
                            }
                        } else if (cp >= 0xDC00u && cp <= 0xDFFFu) {
                            return set_error("Unexpected low surrogate");
                        }
                        append_utf8(out, cp);
                        break;
                    }
                    default:
                        return set_error("Invalid escape character");
                }
            } else {
                out.push_back(static_cast<char>(c));
            }
        }
        return set_error("Unterminated string");
    }

    bool parse_number(JsonValue& out) {
        std::size_t start = pos_;
        if (peek() == '-') ++pos_;
        if (pos_ >= s_.size()) return set_error("Invalid number");
        if (peek() == '0') {
            ++pos_;
            if (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(peek()))) {
                return set_error("Leading zero in number");
            }
        } else if (std::isdigit(static_cast<unsigned char>(peek()))) {
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(peek()))) ++pos_;
        } else {
            return set_error("Invalid number");
        }

        if (peek() == '.') {
            ++pos_;
            if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(peek()))) {
                return set_error("Invalid fraction in number");
            }
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(peek()))) ++pos_;
        }

        if (peek() == 'e' || peek() == 'E') {
            ++pos_;
            if (peek() == '+' || peek() == '-') ++pos_;
            if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(peek()))) {
                return set_error("Invalid exponent in number");
            }
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(peek()))) ++pos_;
        }

        std::string num_str = s_.substr(start, pos_ - start);
        char* endp = nullptr;
        double v = std::strtod(num_str.c_str(), &endp);
        if (endp != num_str.c_str() + num_str.size() || !std::isfinite(v)) {
            return set_error("Number out of range");
        }
        out = JsonValue::make_number(v);
        return true;
    }

    bool parse_literal(const char* lit, JsonValue val, JsonValue& out) {
        for (const char* p = lit; *p; ++p) {
            if (next() != *p) return set_error(std::string("Expected literal ") + lit);
        }
        out = std::move(val);
        return true;
    }

    bool parse_array(JsonValue& out, int depth) {
        if (depth >= kMaxDepth) return set_error("Maximum nesting depth exceeded");
        ++pos_;  // '['
        JsonValue arr = JsonValue::make_array();
        skip_ws();
        if (peek() == ']') {
            ++pos_;
            out = std::move(arr);
            return true;
        }
        while (true) {
            skip_ws();
            JsonValue elem;
            if (!parse_value(elem, depth + 1)) return false;
            arr.push_back(std::move(elem));
            skip_ws();
            char c = next();
            if (c == ']') {
                out = std::move(arr);
                return true;
            }
            if (c != ',') return set_error("Expected ',' or ']' in array");
        }
    }

    bool parse_object(JsonValue& out, int depth) {
        if (depth >= kMaxDepth) return set_error("Maximum nesting depth exceeded");
        ++pos_;  // '{'
        JsonValue obj = JsonValue::make_object();
        skip_ws();
        if (peek() == '}') {
            ++pos_;
            out = std::move(obj);
            return true;
        }
        while (true) {
            skip_ws();
            if (peek() != '"') return set_error("Expected string key in object");
            std::string key;
            if (!parse_string(key)) return false;
            skip_ws();
            if (next() != ':') return set_error("Expected ':' after object key");
            skip_ws();
            JsonValue val;
            if (!parse_value(val, depth + 1)) return false;
            obj.set(key, std::move(val));
            skip_ws();
            char c = next();
            if (c == '}') {
                out = std::move(obj);
                return true;
            }
            if (c != ',') return set_error("Expected ',' or '}' in object");
        }
    }

    bool parse_value(JsonValue& out, int depth) {
        if (pos_ >= s_.size()) return set_error("Unexpected end of input");
        char c = peek();
        switch (c) {
            case 'n': return parse_literal("null", JsonValue::make_null(), out);
            case 't': return parse_literal("true", JsonValue::make_bool(true), out);
            case 'f': return parse_literal("false", JsonValue::make_bool(false), out);
            case '"': {
                std::string str;
                if (!parse_string(str)) return false;
                out = JsonValue::make_string(std::move(str));
                return true;
            }
            case '[': return parse_array(out, depth);
            case '{': return parse_object(out, depth);
            default:
                if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
                    return parse_number(out);
                }
                return set_error("Unexpected character");
        }
    }
};

void dump_into(std::string& out, const JsonValue& v) {
    switch (v.type()) {
        case JsonValue::Type::Null:
            out += "null";
            break;
        case JsonValue::Type::Bool:
            out += v.as_bool() ? "true" : "false";
            break;
        case JsonValue::Type::Number: {
            double d = v.as_double();
            if (!std::isfinite(d)) {
                out += "null";
            } else if (std::floor(d) == d &&
                       d >= static_cast<double>(std::numeric_limits<int64_t>::min()) &&
                       d <= static_cast<double>(std::numeric_limits<int64_t>::max())) {
                out += std::to_string(static_cast<int64_t>(d));
            } else {
                std::ostringstream oss;
                oss << std::setprecision(15) << d;
                out += oss.str();
            }
            break;
        }
        case JsonValue::Type::String:
            escape_json_string(out, v.as_string());
            break;
        case JsonValue::Type::Array:
            out.push_back('[');
            for (std::size_t i = 0; i < v.as_array().size(); ++i) {
                if (i > 0) out.push_back(',');
                dump_into(out, v.as_array()[i]);
            }
            out.push_back(']');
            break;
        case JsonValue::Type::Object:
            out.push_back('{');
            for (std::size_t i = 0; i < v.as_object().size(); ++i) {
                if (i > 0) out.push_back(',');
                escape_json_string(out, v.as_object()[i].first);
                out.push_back(':');
                dump_into(out, v.as_object()[i].second);
            }
            out.push_back('}');
            break;
    }
}

}  // namespace

JsonValue JsonValue::make_bool(bool v) {
    JsonValue j;
    j.type_ = Type::Bool;
    j.bool_val_ = v;
    return j;
}

JsonValue JsonValue::make_number(double v) {
    JsonValue j;
    j.type_ = Type::Number;
    j.number_val_ = v;
    return j;
}

JsonValue JsonValue::make_int(int64_t v) {
    return make_number(static_cast<double>(v));
}

JsonValue JsonValue::make_string(std::string v) {
    JsonValue j;
    j.type_ = Type::String;
    j.string_val_ = std::move(v);
    return j;
}

JsonValue JsonValue::make_array(Array v) {
    JsonValue j;
    j.type_ = Type::Array;
    j.array_val_ = std::move(v);
    return j;
}

JsonValue JsonValue::make_object(Object v) {
    JsonValue j;
    j.type_ = Type::Object;
    j.object_val_ = std::move(v);
    return j;
}

bool JsonValue::as_bool(bool def) const {
    return type_ == Type::Bool ? bool_val_ : def;
}

double JsonValue::as_double(double def) const {
    if (type_ == Type::Number) return number_val_;
    if (type_ == Type::String) {
        char* endp = nullptr;
        double v = std::strtod(string_val_.c_str(), &endp);
        if (endp && endp != string_val_.c_str() && *endp == '\0' && std::isfinite(v)) return v;
    }
    return def;
}

int64_t JsonValue::as_int64(int64_t def) const {
    if (type_ == Type::Number) return static_cast<int64_t>(number_val_);
    if (type_ == Type::String) {
        char* endp = nullptr;
        long long v = std::strtoll(string_val_.c_str(), &endp, 10);
        if (endp && endp != string_val_.c_str() && *endp == '\0') return static_cast<int64_t>(v);
    }
    return def;
}

std::string JsonValue::as_string(const std::string& def) const {
    if (type_ == Type::String) return string_val_;
    if (type_ == Type::Number) {
        if (std::floor(number_val_) == number_val_ &&
            number_val_ >= static_cast<double>(std::numeric_limits<int64_t>::min()) &&
            number_val_ <= static_cast<double>(std::numeric_limits<int64_t>::max())) {
            return std::to_string(static_cast<int64_t>(number_val_));
        }
        std::ostringstream oss;
        oss << std::setprecision(15) << number_val_;
        return oss.str();
    }
    if (type_ == Type::Bool) return bool_val_ ? "true" : "false";
    return def;
}

std::size_t JsonValue::size() const {
    if (type_ == Type::Array) return array_val_.size();
    if (type_ == Type::Object) return object_val_.size();
    return 0;
}

const JsonValue& JsonValue::at(std::size_t index) const {
    if (type_ == Type::Array && index < array_val_.size()) return array_val_[index];
    return null_value();
}

const JsonValue& JsonValue::get(const std::string& key) const {
    if (type_ == Type::Object) {
        for (const auto& kv : object_val_) {
            if (kv.first == key) return kv.second;
        }
    }
    return null_value();
}

bool JsonValue::contains(const std::string& key) const {
    if (type_ == Type::Object) {
        for (const auto& kv : object_val_) {
            if (kv.first == key) return true;
        }
    }
    return false;
}

void JsonValue::set(const std::string& key, JsonValue value) {
    if (type_ != Type::Object) {
        type_ = Type::Object;
        object_val_.clear();
    }
    for (auto& kv : object_val_) {
        if (kv.first == key) {
            kv.second = std::move(value);
            return;
        }
    }
    object_val_.emplace_back(key, std::move(value));
}

void JsonValue::push_back(JsonValue value) {
    if (type_ != Type::Array) {
        type_ = Type::Array;
        array_val_.clear();
    }
    array_val_.push_back(std::move(value));
}

bool JsonValue::parse(const std::string& input, JsonValue& out, std::string* error_out) {
    Parser p(input);
    return p.parse_root(out, error_out);
}

std::string JsonValue::dump() const {
    std::string out;
    out.reserve(64);
    dump_into(out, *this);
    return out;
}

}  // namespace tome::net
