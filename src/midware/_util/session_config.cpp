// midware/_util/session_config.cpp —— SessionConfig 实现
#include "midware/_util/session_config.h"

#include <cstdio>
#include <utility>

namespace midware {

namespace {

// 键名 → 内部 std::string(json_mini 的 map 以 std::string 为键)
inline std::string key(std::string_view k) { return std::string(k); }

}  // namespace

SessionConfig SessionConfig::parse(std::string_view json) {
    SessionConfig c;
    if (json.empty()) return c;
    try {
        auto v = json_mini::parse(std::string(json));
        if (v.isObject()) c.obj_ = v;
    } catch (...) {
        // 非法 JSON → 空对象
    }
    return c;
}

bool SessionConfig::has(std::string_view k) const {
    return obj_.get(key(k)) != nullptr;
}

std::string SessionConfig::getStr(std::string_view k, std::string_view def) const {
    const auto* v = obj_.get(key(k));
    if (!v) return std::string(def);
    if (v->type == json_mini::Value::String) return v->str;
    if (v->type == json_mini::Value::Number) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.15g", v->num);
        return buf;
    }
    if (v->type == json_mini::Value::Bool) return v->b ? "true" : "false";
    return std::string(def);
}

long long SessionConfig::getInt(std::string_view k, long long def) const {
    const auto* v = obj_.get(key(k));
    if (!v) return def;
    if (v->type == json_mini::Value::Number) return (long long)v->num;
    if (v->type == json_mini::Value::Bool) return v->b ? 1 : 0;
    if (v->type == json_mini::Value::String) {
        try { return std::stoll(v->str); } catch (...) { return def; }
    }
    return def;
}

bool SessionConfig::getBool(std::string_view k, bool def) const {
    const auto* v = obj_.get(key(k));
    if (!v) return def;
    if (v->type == json_mini::Value::Bool) return v->b;
    if (v->type == json_mini::Value::Number) return v->num != 0;
    if (v->type == json_mini::Value::String) {
        if (v->str == "true" || v->str == "1") return true;
        if (v->str == "false" || v->str == "0") return false;
    }
    return def;
}

void SessionConfig::setStr(std::string_view k, std::string_view v) {
    obj_.obj[key(k)] = json_mini::Value::makeString(std::string(v));
}

void SessionConfig::setInt(std::string_view k, long long v) {
    obj_.obj[key(k)] = json_mini::Value::makeNumber((double)v);
}

void SessionConfig::setBool(std::string_view k, bool v) {
    obj_.obj[key(k)] = json_mini::Value::makeBool(v);
}

void SessionConfig::setJsonOrStr(std::string_view k, std::string_view text) {
    try {
        auto v = json_mini::parse(std::string(text));
        if (v.isObject() || v.isArray()) {
            obj_.obj[key(k)] = v;
            return;
        }
    } catch (...) {
        // 非 JSON 文本 → 按普通字符串存
    }
    obj_.obj[key(k)] = json_mini::Value::makeString(std::string(text));
}

void SessionConfig::remove(std::string_view k) {
    obj_.obj.erase(key(k));
}

std::string SessionConfig::toJson() const {
    std::string out;
    json_mini::dump(obj_, out);
    return out;
}

}  // namespace midware
