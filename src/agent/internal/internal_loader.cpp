// internal/internal_loader.cpp —— 内部机制 yaml 的加载与变量渲染实现
#include "internal/internal_loader.h"

#include "support/yaml_mini.h"

#include <fstream>
#include <sstream>
#include <string>

namespace agent::internal {

namespace {

// 通用层已认识的键（不进 params）；其余标量键一律收进 params。
bool isCommonKey(const std::string& k) {
    return k == "name" || k == "system" || k == "prompt" || k == "temperature";
}

// 标量值 → 字符串（布尔小写、数字去尾零）；数组/映射不进 params。
bool scalarToString(const YamlValue& v, std::string* out) {
    if (v.isString()) { *out = v.str; return true; }
    if (v.isBool())   { *out = v.b ? "true" : "false"; return true; }
    if (v.isNumber()) {
        std::string s = std::to_string(v.num);
        if (s.find('.') != std::string::npos) {
            while (!s.empty() && s.back() == '0') s.pop_back();
            if (!s.empty() && s.back() == '.') s.pop_back();
        }
        *out = s;
        return true;
    }
    return false;
}

}  // namespace

bool loadInternalDef(const std::string& path, InternalDef* out, std::string* err) {
    if (!out) return false;
    *out = InternalDef{};
    std::ifstream f(path);
    if (!f) {
        if (err) *err = "内部机制 yaml 不存在: " + path;
        return false;
    }
    std::stringstream ss;
    ss << f.rdbuf();
    YamlValue v = yaml_parse(ss.str());
    if (!v.isMap()) {
        if (err) *err = "内部机制 yaml 不是映射: " + path;
        return false;
    }
    if (const YamlValue* p = v.get("name")) out->name = p->strOr("");
    if (const YamlValue* p = v.get("system")) out->system = p->strOr("");
    if (const YamlValue* p = v.get("prompt")) {
        if (p->isArray()) {
            for (const auto& e : p->arr) {
                const std::string s = e.strOr("");
                if (!s.empty()) out->prompt += s + "\n\n";
            }
        } else {
            out->prompt = p->strOr("");
        }
    }
    if (const YamlValue* p = v.get("temperature")) {
        out->temperature = p->isNumber() ? p->num : 0.2;
    }
    for (const auto& kv : v.map) {
        if (isCommonKey(kv.first)) continue;
        std::string s;
        if (scalarToString(kv.second, &s)) out->params[kv.first] = s;
    }
    if (out->name.empty()) out->name = "internal";
    if (out->prompt.empty()) {
        if (err) *err = "内部机制 yaml 缺 prompt: " + path;
        return false;
    }
    return true;
}

std::string renderTemplate(const std::string& tpl,
                           const std::map<std::string, std::string>& vars) {
    std::string out;
    out.reserve(tpl.size() + 64);
    for (size_t i = 0; i < tpl.size();) {
        if (tpl[i] != '{') { out += tpl[i++]; continue; }
        const size_t end = tpl.find('}', i);
        if (end == std::string::npos) { out += tpl.substr(i); break; }
        const std::string key = tpl.substr(i + 1, end - i - 1);
        auto it = vars.find(key);
        if (it != vars.end()) out += it->second;
        i = end + 1;
    }
    return out;
}

}  // namespace agent::internal
