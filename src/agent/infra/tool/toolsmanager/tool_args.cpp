// tool/toolsmanager/tool_args.cpp —— 工具参数归一（入口统一处理；schema 驱动，不逐工具写分支）。
#include "infra/tool/toolsmanager/tool_args.h"

#include "../../../../utils/support/json_mini.h"

#include <cstddef>
#include <string>

namespace agent::infra::tool_args {

namespace {

/// 归一的目标类型（数值 / 布尔）。
enum class ArgKind { kNumeric, kBoolean };

/// 这个 schema 节点是不是数值型（integer / number；type 写成数组时含其中之一也算）。
bool numericType(const json_mini::Value& schema) {
    const json_mini::Value* t = schema.get("type");
    if (!t) return false;
    if (t->type == json_mini::Value::String) {
        return t->str == "integer" || t->str == "number";
    }
    if (t->type != json_mini::Value::Arr) return false;
    for (const auto& it : t->arr) {
        if (it.type == json_mini::Value::String && (it.str == "integer" || it.str == "number")) {
            return true;
        }
    }
    return false;
}

/// 这个 schema 节点是不是布尔型（boolean；type 写成数组时含它也算）。
bool booleanType(const json_mini::Value& schema) {
    const json_mini::Value* t = schema.get("type");
    if (!t) return false;
    if (t->type == json_mini::Value::String) return t->str == "boolean";
    if (t->type != json_mini::Value::Arr) return false;
    for (const auto& it : t->arr) {
        if (it.type == json_mini::Value::String && it.str == "boolean") return true;
    }
    return false;
}

/// schema 的 type 是不是某个字面量（数组/对象分支用）。
bool typeIs(const json_mini::Value& schema, const char* want) {
    const json_mini::Value* t = schema.get("type");
    return t && t->type == json_mini::Value::String && t->str == want;
}

/// 把一个值压成一句话（报错时回显模型给的东西）。
std::string briefValue(const json_mini::Value& v) {
    if (v.type == json_mini::Value::String) {
        const std::string s = v.str.size() > 40 ? v.str.substr(0, 40) + "…" : v.str;
        return "\"" + s + "\"";
    }
    if (v.type == json_mini::Value::Null) return "null";
    if (v.type == json_mini::Value::Bool) return v.b ? "true" : "false";
    return json_mini::dump(v);
}

/// 字符串 → 布尔：true/false/1/0/yes/no/on/off（不区分大小写）。
/// 参数：s = 字符串。返回：true = 认出来了；false = 认不出（⇒ 拒这次调用，不静默回落）。
bool parseBoolString(const std::string& s, bool* out) {
    std::string low;
    low.reserve(s.size());
    for (char c : s) low += (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
    if (low == "true" || low == "1" || low == "yes" || low == "on") { *out = true; return true; }
    if (low == "false" || low == "0" || low == "no" || low == "off") { *out = false; return true; }
    return false;
}

/// 按 schema 递归归一一个值（字符串写法 → 对应类型；数组/对象逐项下钻）。
/// 参数：schema = 该值的 schema；v = 值（就地改写）；tool = 工具名；path = 参数路径；
///       kind = 归一目标类型；err = 错误原因。返回：true = 归一后可用。
bool normalizeValue(const json_mini::Value& schema, json_mini::Value* v, const std::string& tool,
                    const std::string& path, ArgKind kind, std::string* err) {
    if (v->type == json_mini::Value::Null) return true;
    if (kind == ArgKind::kNumeric && numericType(schema)) {
        if (v->type == json_mini::Value::Number) return true;
        double d = 0;
        if (json_mini::toNumber(*v, &d)) {
            *v = json_mini::Value::makeNumber(d);
            return true;
        }
        *err = "[bad_param] " + tool + " 的 " + path + " 必须是数字（收到 " + briefValue(*v) +
               "）；请改成数字，或去掉这个参数用默认值。";
        return false;
    }
    if (kind == ArgKind::kBoolean && booleanType(schema)) {
        if (v->type == json_mini::Value::Bool) return true;
        if (v->type == json_mini::Value::String) {
            bool b = false;
            if (parseBoolString(v->str, &b)) {
                *v = json_mini::Value::makeBool(b);
                return true;
            }
        }
        *err = "[bad_param] " + tool + " 的 " + path + " 必须是布尔值（收到 " + briefValue(*v) +
               "）；请写成 true / false，或去掉这个参数用默认值。";
        return false;
    }
    if (typeIs(schema, "array") && v->type == json_mini::Value::Arr) {
        const json_mini::Value* items = schema.get("items");
        if (!items) return true;
        for (std::size_t i = 0; i < v->arr.size(); ++i) {
            const std::string sub = path + "[" + std::to_string(i) + "]";
            if (!normalizeValue(*items, &v->arr[i], tool, sub, kind, err)) return false;
        }
        return true;
    }
    if (typeIs(schema, "object") && v->type == json_mini::Value::Obj) {
        const json_mini::Value* props = schema.get("properties");
        if (!props || props->type != json_mini::Value::Obj) return true;
        for (const auto& kv : props->obj) {
            auto it = v->obj.find(kv.first);
            if (it == v->obj.end()) continue;
            const std::string sub = path.empty() ? kv.first : path + "." + kv.first;
            if (!normalizeValue(kv.second, &it->second, tool, sub, kind, err)) return false;
        }
        return true;
    }
    return true;
}

/// 按目标类型跑一遍归一（数值 / 布尔共用同一套递归）。
std::string normalizeByKind(const std::string& tool_name, const std::string& schema_json,
                            json_mini::Value* args, ArgKind kind) {
    if (!args || args->type != json_mini::Value::Obj) return std::string();
    if (schema_json.empty()) return std::string();
    json_mini::Value schema;
    try {
        schema = json_mini::parse(schema_json);
    } catch (...) {
        return std::string();
    }
    std::string err;
    if (!normalizeValue(schema, args, tool_name, "", kind, &err)) return err;
    return std::string();
}

}  // namespace

std::string normalizeNumericArgs(const std::string& tool_name, const std::string& schema_json,
                                  json_mini::Value* args) {
    return normalizeByKind(tool_name, schema_json, args, ArgKind::kNumeric);
}

std::string normalizeBooleanArgs(const std::string& tool_name, const std::string& schema_json,
                                 json_mini::Value* args) {
    return normalizeByKind(tool_name, schema_json, args, ArgKind::kBoolean);
}

}  // namespace agent::infra::tool_args
