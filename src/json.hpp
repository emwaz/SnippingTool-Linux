#pragma once

#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <sstream>
#include <string>
#include <variant>
#include <vector>

namespace snip::json {

struct Value;
using Object = std::map<std::string, Value>;
using Array  = std::vector<Value>;

struct Value {
    using Storage = std::variant<std::nullptr_t, bool, double, std::string, Array, Object>;
    Storage data{nullptr};

    Value() = default;
    Value(std::nullptr_t) : data(nullptr) {}
    Value(bool b) : data(b) {}
    Value(double d) : data(d) {}
    Value(int i) : data(static_cast<double>(i)) {}
    Value(std::string s) : data(std::move(s)) {}
    Value(const char* s) : data(std::string(s)) {}
    Value(Array a) : data(std::move(a)) {}
    Value(Object o) : data(std::move(o)) {}

    bool is_null()   const { return std::holds_alternative<std::nullptr_t>(data); }
    bool is_bool()   const { return std::holds_alternative<bool>(data); }
    bool is_number() const { return std::holds_alternative<double>(data); }
    bool is_string() const { return std::holds_alternative<std::string>(data); }
    bool is_array()  const { return std::holds_alternative<Array>(data); }
    bool is_object() const { return std::holds_alternative<Object>(data); }

    bool as_bool(bool def = false) const { return is_bool() ? std::get<bool>(data) : def; }
    double as_double(double def = 0.0) const { return is_number() ? std::get<double>(data) : def; }
    int as_int(int def = 0) const { return is_number() ? static_cast<int>(std::llround(std::get<double>(data))) : def; }
    const std::string& as_string() const {
        static const std::string kEmpty;
        return is_string() ? std::get<std::string>(data) : kEmpty;
    }
    const Array& as_array() const {
        static const Array kEmpty;
        return is_array() ? std::get<Array>(data) : kEmpty;
    }
    const Object& as_object() const {
        static const Object kEmpty;
        return is_object() ? std::get<Object>(data) : kEmpty;
    }

    const Value* find(const std::string& key) const {
        if (!is_object()) return nullptr;
        const auto& obj = std::get<Object>(data);
        auto it = obj.find(key);
        return it == obj.end() ? nullptr : &it->second;
    }

    std::string get_string(const std::string& key, const std::string& def = "") const {
        const auto* v = find(key);
        return (v && v->is_string()) ? v->as_string() : def;
    }
    bool get_bool(const std::string& key, bool def = false) const {
        const auto* v = find(key);
        return (v && v->is_bool()) ? v->as_bool() : def;
    }
    double get_double(const std::string& key, double def = 0.0) const {
        const auto* v = find(key);
        return (v && v->is_number()) ? v->as_double() : def;
    }
    int get_int(const std::string& key, int def = 0) const {
        const auto* v = find(key);
        return (v && v->is_number()) ? v->as_int() : def;
    }
};

class Parser {
public:
    explicit Parser(const std::string& s) : s_(s) {}

    bool parse(Value& out) {
        skip_ws();
        if (!parse_value(out)) return false;
        skip_ws();
        return pos_ == s_.size();
    }

private:
    const std::string& s_;
    size_t pos_ = 0;

    void skip_ws() {
        while (pos_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[pos_]))) ++pos_;
    }

    bool parse_value(Value& out) {
        skip_ws();
        if (pos_ >= s_.size()) return false;
        char c = s_[pos_];
        if (c == '{') return parse_object(out);
        if (c == '[') return parse_array(out);
        if (c == '"') {
            std::string str;
            if (!parse_string(str)) return false;
            out = std::move(str);
            return true;
        }
        if (c == 't' && s_.compare(pos_, 4, "true") == 0)  { pos_ += 4; out = true; return true; }
        if (c == 'f' && s_.compare(pos_, 5, "false") == 0) { pos_ += 5; out = false; return true; }
        if (c == 'n' && s_.compare(pos_, 4, "null") == 0)  { pos_ += 4; out = nullptr; return true; }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) return parse_number(out);
        return false;
    }

    bool parse_object(Value& out) {
        ++pos_; // '{'
        Object obj;
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == '}') { ++pos_; out = std::move(obj); return true; }
        while (pos_ < s_.size()) {
            skip_ws();
            std::string key;
            if (pos_ >= s_.size() || s_[pos_] != '"' || !parse_string(key)) return false;
            skip_ws();
            if (pos_ >= s_.size() || s_[pos_] != ':') return false;
            ++pos_;
            Value val;
            if (!parse_value(val)) return false;
            obj[std::move(key)] = std::move(val);
            skip_ws();
            if (pos_ >= s_.size()) return false;
            if (s_[pos_] == '}') { ++pos_; out = std::move(obj); return true; }
            if (s_[pos_] != ',') return false;
            ++pos_;
        }
        return false;
    }

    bool parse_array(Value& out) {
        ++pos_; // '['
        Array arr;
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == ']') { ++pos_; out = std::move(arr); return true; }
        while (pos_ < s_.size()) {
            Value val;
            if (!parse_value(val)) return false;
            arr.push_back(std::move(val));
            skip_ws();
            if (pos_ >= s_.size()) return false;
            if (s_[pos_] == ']') { ++pos_; out = std::move(arr); return true; }
            if (s_[pos_] != ',') return false;
            ++pos_;
        }
        return false;
    }

    static void append_utf8(std::string& out, uint32_t cp) {
        if (cp <= 0x7F) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FF) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    bool parse_string(std::string& out) {
        ++pos_; // '"'
        out.clear();
        while (pos_ < s_.size()) {
            char c = s_[pos_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos_ >= s_.size()) return false;
                char e = s_[pos_++];
                switch (e) {
                    case '"':  out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/':  out.push_back('/'); break;
                    case 'b':  out.push_back('\b'); break;
                    case 'f':  out.push_back('\f'); break;
                    case 'n':  out.push_back('\n'); break;
                    case 'r':  out.push_back('\r'); break;
                    case 't':  out.push_back('\t'); break;
                    case 'u': {
                        if (pos_ + 4 > s_.size()) return false;
                        char hex[5] = {s_[pos_], s_[pos_+1], s_[pos_+2], s_[pos_+3], 0};
                        pos_ += 4;
                        char* end = nullptr;
                        uint32_t cp = static_cast<uint32_t>(std::strtoul(hex, &end, 16));
                        if (end != hex + 4) return false;
                        append_utf8(out, cp);
                        break;
                    }
                    default: return false;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool parse_number(Value& out) {
        const char* start = s_.c_str() + pos_;
        char* end = nullptr;
        double d = std::strtod(start, &end);
        if (end == start) return false;
        pos_ = static_cast<size_t>(end - s_.c_str());
        out = d;
        return true;
    }
};

inline bool parse(const std::string& input, Value& out) {
    Parser p(input);
    return p.parse(out);
}

inline void dump_string(std::ostringstream& oss, const std::string& s) {
    oss << '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"':  oss << "\\\""; break;
            case '\\': oss << "\\\\"; break;
            case '\b': oss << "\\b"; break;
            case '\f': oss << "\\f"; break;
            case '\n': oss << "\\n"; break;
            case '\r': oss << "\\r"; break;
            case '\t': oss << "\\t"; break;
            default:   oss << static_cast<char>(c); break;
        }
    }
    oss << '"';
}

inline void dump_impl(std::ostringstream& oss, const Value& v, int indent) {
    std::string pad(indent * 2, ' ');
    std::string pad_in((indent + 1) * 2, ' ');
    if (v.is_null())        oss << "null";
    else if (v.is_bool())   oss << (v.as_bool() ? "true" : "false");
    else if (v.is_number()) oss << v.as_double();
    else if (v.is_string()) dump_string(oss, v.as_string());
    else if (v.is_array()) {
        const auto& a = v.as_array();
        if (a.empty()) { oss << "[]"; return; }
        oss << "[\n";
        for (size_t i = 0; i < a.size(); ++i) {
            oss << pad_in;
            dump_impl(oss, a[i], indent + 1);
            if (i + 1 < a.size()) oss << ',';
            oss << '\n';
        }
        oss << pad << ']';
    } else if (v.is_object()) {
        const auto& o = v.as_object();
        if (o.empty()) { oss << "{}"; return; }
        oss << "{\n";
        size_t i = 0;
        for (const auto& [k, val] : o) {
            oss << pad_in;
            dump_string(oss, k);
            oss << ": ";
            dump_impl(oss, val, indent + 1);
            if (++i < o.size()) oss << ',';
            oss << '\n';
        }
        oss << pad << '}';
    }
}

inline std::string dump(const Value& v) {
    std::ostringstream oss;
    dump_impl(oss, v, 0);
    oss << '\n';
    return oss.str();
}

} // namespace snip::json
