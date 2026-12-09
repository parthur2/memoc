// support/model_extra.h —— models.extra（JSON 文本）的**唯一**解析口径。
// 🔴 extra 是通用 JSON 列 ⇒ 新增模型级参数不新增 DB 列（硬规则 D1）。
// 🔴 口径统一放这里，避免 provider_store 与 midware 各写一份。
#pragma once

#include "support/json_mini.h"

#include <string>

namespace agent::model_extra {

// 取采样温度。没配 / 解析失败 / 非数字 / 越界 ⇒ 返回 0（= 不覆盖，沿用 Request 默认 0.7）。
inline double temperature(const std::string& extra) {
    if (extra.empty()) return 0.0;
    try {
        const auto v = json_mini::parse(extra);
        if (!v.isObject()) return 0.0;
        const auto* t = v.get("temperature");
        if (!t) return 0.0;
        const double d = t->asNumber(0.0);
        return (d > 0.0 && d <= 2.0) ? d : 0.0;
    } catch (...) {
        return 0.0;
    }
}

// 取 jinja 模板变量（chat_template_kwargs），返回**紧凑 JSON 对象文本**。
// 🔴 用途 = 控制 reasoning 模型的思考强度（配 {"enable_thinking": false} 可整段跳过思考）。
// 🔴 只接受**对象**；没配 / 解析失败 / 不是对象 / 空对象 ⇒ 返回空串 = **不下发**。
inline std::string chatTemplateKwargs(const std::string& extra) {
    if (extra.empty()) return "";
    try {
        const auto v = json_mini::parse(extra);
        if (!v.isObject()) return "";
        const auto* k = v.get("chat_template_kwargs");
        if (!k || !k->isObject()) return "";
        const std::string out = json_mini::dump(*k);
        if (out.empty() || out == "{}") return "";
        return out;
    } catch (...) {
        return "";
    }
}

}  // namespace agent::model_extra
