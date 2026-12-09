// json_mini.h —— 极简 JSON 解析 / 序列化（header-only，零依赖）
#pragma once

#include <cctype>
#include <cstdlib>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace json_mini {

struct Value;
using Array = std::vector<Value>;
using Object = std::map<std::string, Value>;

struct Value {
    // 枚举符用 Arr/Obj 命名，避免与成员类型别名 Array/Object 同名遮蔽
    enum Type { Null, Bool, Number, String, Arr, Obj } type = Null;
    bool b = false;
    double num = 0;
    std::string str;
    Array arr;
    Object obj;

    static Value makeNull() { return {}; }
    static Value makeBool(bool v) { Value x; x.type = Bool; x.b = v; return x; }
    static Value makeNumber(double v) { Value x; x.type = Number; x.num = v; return x; }
    static Value makeString(std::string v) { Value x; x.type = String; x.str = std::move(v); return x; }
    static Value makeArray() { Value x; x.type = Arr; return x; }
    static Value makeObject() { Value x; x.type = Obj; return x; }

    bool isObject() const { return type == Obj; }
    bool isArray() const { return type == Arr; }

    // 取对象字段；不存在或类型不符返回 nullptr
    const Value* get(const std::string& key) const {
        if (type != Obj) return nullptr;
        auto it = obj.find(key);
        return it == obj.end() ? nullptr : &it->second;
    }
    const Value* at(size_t i) const {
        if (type != Arr || i >= arr.size()) return nullptr;
        return &arr[i];
    }
    size_t size() const { return type == Arr ? arr.size() : 0; }

    std::string asString(const std::string& d = "") const {
        return type == String ? str : d;
    }
    double asNumber(double d = 0) const { return type == Number ? num : d; }
};

// ---------- 解析 ----------

/// 宽松取数：Number 直接取；String 按数字解析（模型常把整数写成字符串）。
/// 参数：v = 待取值；out = 解析结果（认不出时保持原值）。返回：true = 认得出数字。
inline bool toNumber(const Value& v, double* out) {
    if (v.type == Value::Number) {
        *out = v.num;
        return true;
    }
    if (v.type != Value::String) return false;
    const char* begin = v.str.c_str();
    char* end = nullptr;
    const double d = std::strtod(begin, &end);
    if (end == begin) return false;
    while (*end && std::isspace((unsigned char)*end)) ++end;
    if (*end != '\0') return false;
    *out = d;
    return true;
}

namespace detail {
struct Parser {
    const std::string& s;
    size_t i = 0;
    explicit Parser(const std::string& str) : s(str) {}

    void ws() { while (i < s.size() && std::isspace((unsigned char)s[i])) ++i; }
    [[noreturn]] void fail(const std::string& m) const {
        throw std::runtime_error("json_mini: " + m + " @ " + std::to_string(i));
    }

    // 把码点按 UTF-8 追加到 out（码点 > 0x10FFFF 视为非法，已由调用方替换）。
    static void appendUtf8(std::string& out, unsigned int cp) {
        if (cp < 0x80) {
            out += (char)cp;
        } else if (cp < 0x800) {
            out += (char)(0xC0 | (cp >> 6));
            out += (char)(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += (char)(0xE0 | (cp >> 12));
            out += (char)(0x80 | ((cp >> 6) & 0x3F));
            out += (char)(0x80 | (cp & 0x3F));
        } else {
            out += (char)(0xF0 | (cp >> 18));
            out += (char)(0x80 | ((cp >> 12) & 0x3F));
            out += (char)(0x80 | ((cp >> 6) & 0x3F));
            out += (char)(0x80 | (cp & 0x3F));
        }
    }

    // 读 4 位十六进制（\uXXXX 后续）。
    unsigned int readHex4() {
        unsigned int v = 0;
        for (int k = 0; k < 4; ++k) {
            if (i >= s.size()) fail("bad \\u escape");
            char c = s[i++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
            else fail("bad \\u escape");
        }
        return v;
    }

    // 解析 \uXXXX（含代理对）：返回码点，非法序列按 U+FFFD 处理。
    unsigned int readUnicodeEscape() {
        unsigned int cp = readHex4();
        if (cp >= 0xD800 && cp <= 0xDBFF) {
            size_t save = i;
            if (i + 1 < s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                i += 2;
                unsigned int lo = readHex4();
                if (lo >= 0xDC00 && lo <= 0xDFFF)
                    return 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            }
            i = save;
            return 0xFFFD;
        }
        if (cp >= 0xDC00 && cp <= 0xDFFF) return 0xFFFD;
        return cp;
    }
    bool eof() { ws(); return i >= s.size(); }

    Value parseValue() {
        ws();
        if (i >= s.size()) fail("unexpected end");
        char c = s[i];
        if (c == '{') return parseObject();
        if (c == '[') return parseArray();
        if (c == '"') return Value::makeString(parseString());
        if (c == 't') return parseLit("true", Value::makeBool(true));
        if (c == 'f') return parseLit("false", Value::makeBool(false));
        if (c == 'n') return parseLit("null", Value::makeNull());
        return parseNumber();
    }

    Value parseObject() {
        Value v = Value::makeObject();
        ++i;
        ws();
        if (i < s.size() && s[i] == '}') { ++i; return v; }
        while (true) {
            ws();
            if (i >= s.size() || s[i] != '"') fail("expected key string");
            std::string key = parseString();
            ws();
            if (i >= s.size() || s[i] != ':') fail("expected ':'");
            ++i;
            v.obj[key] = parseValue();
            ws();
            if (i >= s.size()) fail("unterminated object");
            if (s[i] == ',') { ++i; continue; }
            if (s[i] == '}') { ++i; return v; }
            fail("expected ',' or '}'");
        }
    }

    Value parseArray() {
        Value v = Value::makeArray();
        ++i;
        ws();
        if (i < s.size() && s[i] == ']') { ++i; return v; }
        while (true) {
            v.arr.push_back(parseValue());
            ws();
            if (i >= s.size()) fail("unterminated array");
            if (s[i] == ',') { ++i; continue; }
            if (s[i] == ']') { ++i; return v; }
            fail("expected ',' or ']'");
        }
    }

    std::string parseString() {
        ++i;
        std::string out;
        while (i < s.size()) {
            char c = s[i];
            if (c == '"') { ++i; return out; }
            if (c == '\\') {
                ++i;
                if (i >= s.size()) fail("bad escape");
                char e = s[i++];
                switch (e) {
                    case '"': out += '"'; break;
                    case '\\': out += '\\'; break;
                    case '/': out += '/'; break;
                    case 'n': out += '\n'; break;
                    case 'r': out += '\r'; break;
                    case 't': out += '\t'; break;
                    case 'b': out += '\b'; break;
                    case 'f': out += '\f'; break;
                    case 'u': appendUtf8(out, readUnicodeEscape()); break;
                    default: out += '\\'; out += e; break;
                }
            } else {
                out += c;
                ++i;
            }
        }
        fail("unterminated string");
    }

    Value parseNumber() {
        size_t start = i;
        while (i < s.size() &&
               (std::isdigit((unsigned char)s[i]) || s[i] == '-' || s[i] == '+' ||
                s[i] == '.' || s[i] == 'e' || s[i] == 'E')) ++i;
        if (start == i) fail("invalid number");
        return Value::makeNumber(std::strtod(s.substr(start, i - start).c_str(), nullptr));
    }

    Value parseLit(const char* lit, Value v) {
        size_t n = 0;
        while (lit[n] && i + n < s.size() && s[i + n] == lit[n]) ++n;
        if (!lit[n]) { i += n; return v; }
        fail("invalid literal");
    }
};
} // namespace detail

inline Value parse(const std::string& s) {
    detail::Parser p(s);
    Value v = p.parseValue();
    p.ws();
    if (p.i < s.size()) throw std::runtime_error("json_mini: trailing content");
    return v;
}

// ---------- 序列化 ----------

inline void appendEscaped(std::string& out, const std::string& v) {
    out += '"';
    for (char c : v) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else out += c;
        }
    }
    out += '"';
}

inline void dump(const Value& v, std::string& out) {
    switch (v.type) {
        case Value::Null: out += "null"; break;
        case Value::Bool: out += v.b ? "true" : "false"; break;
        case Value::Number: {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.15g", v.num);
            out += buf;
            break;
        }
        case Value::String: appendEscaped(out, v.str); break;
        case Value::Arr: {
            out += '[';
            for (size_t k = 0; k < v.arr.size(); ++k) {
                if (k) out += ',';
                dump(v.arr[k], out);
            }
            out += ']';
            break;
        }
        case Value::Obj: {
            out += '{';
            bool first = true;
            for (const auto& kv : v.obj) {
                if (!first) out += ',';
                first = false;
                appendEscaped(out, kv.first);
                out += ':';
                dump(kv.second, out);
            }
            out += '}';
            break;
        }
    }
}

inline std::string dump(const Value& v) {
    std::string out;
    dump(v, out);
    return out;
}

} // namespace json_mini
