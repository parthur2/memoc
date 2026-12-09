// product/subagent/sub_agent_tools.h —— 子 Agent 调度工具(11 个)的定义与实现
// 工具分两类:写类(5 个,改状态)与读类(6 个,只读);返回统一 JSON 文本信封。
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "infra/entity/context.h"
#include "infra/entity/tool_call.h"
#include "infra/entity/tool_def.h"
#include "infra/entity/tool_result.h"
#include "support/json_mini.h"

namespace agent::product::subagent {

// 长文本截断的兜底上限(字节)。
inline constexpr long long kDefaultOutputLimitBytes = 20000;

// 11 个调度/查询工具的 ToolDef(进程级基线,所有 session 共享)。
std::vector<agent::infra::ToolDef> toolDefs();

// 注册 11 个工具:执行器注册到 ToolsManager + 定义追加到进程级 builtin 基线。
void registerSubAgentTools();

// 统一执行入口:按 tc.name 派发。未知工具名返回 ok=false。
agent::infra::ToolResult run(const agent::infra::AgentContext& ctx,
                             const agent::infra::ToolCall& tc);

// ---- 纯逻辑(可单测)----
// 解析工具入参;失败返回 false 并填 err。
// 参数:arguments_json = 工具入参 JSON 原文；out = 出参对象；err = 出错原因(可空)。
bool parseArgs(const std::string& arguments_json, json_mini::Value* out, std::string* err);
// 解析 subid 列表(支持 "7,8" / ["7","8"] / [7,8] / 7)。
// 参数:v = 入参字段值；err = 出错原因(可空)。返回 subid 列表(空 = 没给)。
std::vector<long long> parseSubIdList(const json_mini::Value& v, std::string* err);
// 截断长文本(头尾各留一半 + 标注省略字节数)。
// 参数:text = 原文；max_bytes = 上限字节数(<=0 = 用兜底 20000)。返回截断后的文本。
std::string truncateForLLM(const std::string& text, long long max_bytes);

// ---- 共享小工具(纯函数)----
// 取字符串字段(缺字段 ⇒ 空串)。
inline std::string strField(const json_mini::Value& obj, const char* key) {
    const json_mini::Value* v = obj.get(key);
    return v ? v->asString() : std::string();
}

// 取整数字段(缺字段 ⇒ 缺省值)。
inline long long intField(const json_mini::Value& obj, const char* key, long long dflt) {
    const json_mini::Value* v = obj.get(key);
    if (!v) return dflt;
    if (v->type == json_mini::Value::Number) return (long long)v->num;
    if (v->type == json_mini::Value::String) return std::atoll(v->str.c_str());
    return dflt;
}

// 取数组字段(容许两种形态)。
// 🔴 **XML 正文协议解析出来的参数值一律是字符串** ⇒ 数组参数必须能从「JSON 数组文本」还原。
// 参数:obj = 入参对象；key = 字段名；out = 出参数组；err = 出错原因(可空)。返回 true = 拿到数组。
inline bool parseArrayField(const json_mini::Value& obj, const char* key, json_mini::Value* out,
                            std::string* err) {
    if (!out) return false;
    *out = json_mini::Value::makeArray();
    const json_mini::Value* v = obj.get(key);
    if (!v) {
        if (err) *err = std::string("缺少 ") + key;
        return false;
    }
    if (v->isArray()) {
        *out = *v;
        return true;
    }
    if (v->type == json_mini::Value::String) {
        json_mini::Value parsed;
        try {
            parsed = json_mini::parse(v->str);
        } catch (...) {
            if (err) *err = std::string(key) + " 不是合法 JSON 数组文本";
            return false;
        }
        if (!parsed.isArray()) {
            if (err) *err = std::string(key) + " 不是数组";
            return false;
        }
        *out = std::move(parsed);
        return true;
    }
    if (err) *err = std::string(key) + " 不是数组";
    return false;
}

// 工具级失败:输出仍是 JSON 信封(模型看得懂),同时标记失败。
inline agent::infra::ToolResult failTool(const std::string& reason) {
    agent::infra::ToolResult r;
    r.ok = false;
    r.error = reason;
    r.output = std::string("{\"ok\":false,\"error\":") +
               json_mini::dump(json_mini::Value::makeString(reason)) + "}";
    return r;
}

// 工具级成功:输出是 JSON 信封。
inline agent::infra::ToolResult okTool(const json_mini::Value& obj) {
    agent::infra::ToolResult r;
    r.ok = true;
    r.output = json_mini::dump(obj);
    return r;
}

// 长文本的截断上限(ctx 优先,否则兜底)。
inline long long outputLimit(const agent::infra::AgentContext& ctx) {
    return ctx.tool_envelope_max_output_bytes > 0 ? ctx.tool_envelope_max_output_bytes
                                                  : kDefaultOutputLimitBytes;
}

}  // namespace agent::product::subagent
