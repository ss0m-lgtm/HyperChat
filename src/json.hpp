#pragma once
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace hc {

struct Json {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool bval = false;
    double nval = 0.0;
    std::string sval;
    std::vector<Json> aval;
    std::map<std::string, Json> oval;

    Json() = default;
    Json(std::nullptr_t) : type(Type::Null) {}
    Json(bool b) : type(Type::Bool), bval(b) {}
    Json(int v) : type(Type::Number), nval((double)v) {}
    Json(int64_t v) : type(Type::Number), nval((double)v) {}
    Json(size_t v) : type(Type::Number), nval((double)v) {}
    Json(double v) : type(Type::Number), nval(v) {}
    Json(const char* s) : type(Type::String), sval(s ? s : "") {}
    Json(std::string s) : type(Type::String), sval(std::move(s)) {}

    static Json array() { Json j; j.type = Type::Array; return j; }
    static Json object() { Json j; j.type = Type::Object; return j; }

    bool is_null() const { return type == Type::Null; }
    bool is_bool() const { return type == Type::Bool; }
    bool is_number() const { return type == Type::Number; }
    bool is_string() const { return type == Type::String; }
    bool is_array() const { return type == Type::Array; }
    bool is_object() const { return type == Type::Object; }

    bool as_bool(bool def = false) const { return is_bool() ? bval : def; }
    double as_double(double def = 0.0) const { return is_number() ? nval : def; }
    int as_int(int def = 0) const { return is_number() ? (int)std::llround(nval) : def; }
    int64_t as_i64(int64_t def = 0) const { return is_number() ? (int64_t)std::llround(nval) : def; }
    std::string as_str(const std::string& def = "") const { return is_string() ? sval : def; }

    bool contains(const std::string& k) const {
        return is_object() && oval.find(k) != oval.end();
    }

    const Json& at(const std::string& k) const {
        static const Json kNull;
        if (!is_object()) return kNull;
        auto it = oval.find(k);
        return it == oval.end() ? kNull : it->second;
    }

    Json& operator[](const std::string& k) {
        if (type != Type::Object) { type = Type::Object; oval.clear(); }
        return oval[k];
    }

    void push_back(Json v) {
        if (type != Type::Array) { type = Type::Array; aval.clear(); }
        aval.push_back(std::move(v));
    }

    static std::string escape_str(const std::string& s) {
        std::string out;
        out.reserve(s.size() + 8);
        out.push_back('"');
        for (unsigned char c : s) {
            switch (c) {
                case '"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\b': out += "\\b"; break;
                case '\f': out += "\\f"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:
                    if (c < 0x20) {
                        char buf[8];
                        std::snprintf(buf, sizeof(buf), "\\u%04x", (unsigned)c);
                        out += buf;
                    } else {
                        out.push_back((char)c);
                    }
            }
        }
        out.push_back('"');
        return out;
    }

    std::string dump(int indent = -1, int depth = 0) const {
        switch (type) {
            case Type::Null: return "null";
            case Type::Bool: return bval ? "true" : "false";
            case Type::Number: {
                if (!std::isfinite(nval)) return "0";
                double intpart;
                if (std::modf(nval, &intpart) == 0.0 && std::fabs(nval) < 1e15) {
                    return std::to_string((int64_t)intpart);
                }
                char buf[64];
                std::snprintf(buf, sizeof(buf), "%.6g", nval);
                return buf;
            }
            case Type::String: return escape_str(sval);
            case Type::Array: {
                if (aval.empty()) return "[]";
                std::string out = "[";
                for (size_t i = 0; i < aval.size(); ++i) {
                    if (i > 0) out += ",";
                    if (indent >= 0) out += "\n" + std::string((depth + 1) * indent, ' ');
                    out += aval[i].dump(indent, depth + 1);
                }
                if (indent >= 0) out += "\n" + std::string(depth * indent, ' ');
                out += "]";
                return out;
            }
            case Type::Object: {
                if (oval.empty()) return "{}";
                std::string out = "{";
                bool first = true;
                for (const auto& [k, v] : oval) {
                    if (!first) out += ",";
                    first = false;
                    if (indent >= 0) out += "\n" + std::string((depth + 1) * indent, ' ');
                    out += escape_str(k);
                    out += (indent >= 0) ? ": " : ":";
                    out += v.dump(indent, depth + 1);
                }
                if (indent >= 0) out += "\n" + std::string(depth * indent, ' ');
                out += "}";
                return out;
            }
        }
        return "null";
    }

    static bool parse(const std::string& src, Json& out) {
        size_t pos = 0;
        if (!parse_value(src, pos, out)) return false;
        skip_ws(src, pos);
        return true;
    }

private:
    static void skip_ws(const std::string& s, size_t& i) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
    }

    static void append_utf8(std::string& out, uint32_t cp) {
        if (cp <= 0x7F) {
            out.push_back((char)cp);
        } else if (cp <= 0x7FF) {
            out.push_back((char)(0xC0 | (cp >> 6)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            out.push_back((char)(0xE0 | (cp >> 12)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        } else if (cp <= 0x10FFFF) {
            out.push_back((char)(0xF0 | (cp >> 18)));
            out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        }
    }

    static bool parse_hex4(const std::string& s, size_t& i, uint32_t& val) {
        if (i + 4 > s.size()) return false;
        val = 0;
        for (int k = 0; k < 4; ++k) {
            char c = s[i++];
            val <<= 4;
            if (c >= '0' && c <= '9') val |= (uint32_t)(c - '0');
            else if (c >= 'a' && c <= 'f') val |= (uint32_t)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') val |= (uint32_t)(c - 'A' + 10);
            else return false;
        }
        return true;
    }

    static bool parse_string(const std::string& s, size_t& i, std::string& out) {
        if (i >= s.size() || s[i] != '"') return false;
        ++i;
        out.clear();
        while (i < s.size()) {
            char c = s[i++];
            if (c == '"') return true;
            if (c == '\\') {
                if (i >= s.size()) return false;
                char e = s[i++];
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        uint32_t cp = 0;
                        if (!parse_hex4(s, i, cp)) return false;
                        if (cp >= 0xD800 && cp <= 0xDBFF && i + 2 <= s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                            size_t save = i;
                            i += 2;
                            uint32_t low = 0;
                            if (parse_hex4(s, i, low) && low >= 0xDC00 && low <= 0xDFFF) {
                                cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                            } else {
                                i = save;
                            }
                        }
                        append_utf8(out, cp);
                        break;
                    }
                    default: out.push_back(e); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    static bool parse_value(const std::string& s, size_t& i, Json& out) {
        skip_ws(s, i);
        if (i >= s.size()) return false;
        char c = s[i];
        if (c == '"') {
            out.type = Type::String;
            return parse_string(s, i, out.sval);
        }
        if (c == '{') {
            ++i;
            out = Json::object();
            skip_ws(s, i);
            if (i < s.size() && s[i] == '}') { ++i; return true; }
            while (i < s.size()) {
                skip_ws(s, i);
                std::string k;
                if (!parse_string(s, i, k)) return false;
                skip_ws(s, i);
                if (i >= s.size() || s[i] != ':') return false;
                ++i;
                Json v;
                if (!parse_value(s, i, v)) return false;
                out.oval[std::move(k)] = std::move(v);
                skip_ws(s, i);
                if (i < s.size() && s[i] == ',') { ++i; continue; }
                if (i < s.size() && s[i] == '}') { ++i; return true; }
                return false;
            }
            return false;
        }
        if (c == '[') {
            ++i;
            out = Json::array();
            skip_ws(s, i);
            if (i < s.size() && s[i] == ']') { ++i; return true; }
            while (i < s.size()) {
                Json v;
                if (!parse_value(s, i, v)) return false;
                out.aval.push_back(std::move(v));
                skip_ws(s, i);
                if (i < s.size() && s[i] == ',') { ++i; continue; }
                if (i < s.size() && s[i] == ']') { ++i; return true; }
                return false;
            }
            return false;
        }
        if (c == 't' && s.compare(i, 4, "true") == 0) { i += 4; out = Json(true); return true; }
        if (c == 'f' && s.compare(i, 5, "false") == 0) { i += 5; out = Json(false); return true; }
        if (c == 'n' && s.compare(i, 4, "null") == 0) { i += 4; out = Json(nullptr); return true; }
        if (c == '-' || (c >= '0' && c <= '9')) {
            size_t start = i;
            if (s[i] == '-') ++i;
            while (i < s.size() && std::isdigit((unsigned char)s[i])) ++i;
            if (i < s.size() && s[i] == '.') {
                ++i;
                while (i < s.size() && std::isdigit((unsigned char)s[i])) ++i;
            }
            if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
                ++i;
                if (i < s.size() && (s[i] == '+' || s[i] == '-')) ++i;
                while (i < s.size() && std::isdigit((unsigned char)s[i])) ++i;
            }
            try {
                out = Json(std::stod(s.substr(start, i - start)));
                return true;
            } catch (...) {
                return false;
            }
        }
        return false;
    }
};

} // namespace hc
