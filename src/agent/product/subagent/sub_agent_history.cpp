// product/subagent/sub_agent_history.cpp —— 从 roundlist 解析整轮工具调用
#include "product/subagent/sub_agent_history.h"

#include "support/json_mini.h"

namespace agent::product::subagent {

namespace {

// 取工具调用里的字符串字段(缺字段 ⇒ 空串)。
std::string strField(const json_mini::Value& obj, const char* key) {
    const json_mini::Value* v = obj.get(key);
    return v ? v->asString() : std::string();
}

// 取工具调用里的数值字段(缺字段 ⇒ 缺省值)。
double numField(const json_mini::Value& obj, const char* key, double dflt) {
    const json_mini::Value* v = obj.get(key);
    return v ? v->asNumber(dflt) : dflt;
}

// 把一条工具调用 JSON 还原成 infra::ToolCall。
agent::infra::ToolCall toToolCall(const json_mini::Value& o) {
    agent::infra::ToolCall tc;
    tc.id = strField(o, "id");
    tc.name = strField(o, "name");
    const json_mini::Value* in = o.get("input");
    tc.arguments_json = in ? json_mini::dump(*in) : std::string("{}");
    const json_mini::Value* ok = o.get("ok");
    tc.ok = ok ? (ok->type == json_mini::Value::Bool ? ok->b : true) : true;
    tc.error = strField(o, "error");
    tc.result = strField(o, "output");
    tc.duration_ms = (long long)numField(o, "duration_ms", 0);
    return tc;
}

}  // namespace

std::vector<agent::infra::ToolCall> parseToolCalls(const std::string& tool_calls_json) {
    std::vector<agent::infra::ToolCall> out;
    if (tool_calls_json.empty()) return out;
    json_mini::Value parsed;
    try {
        parsed = json_mini::parse(tool_calls_json);
    } catch (...) {
        return out;
    }
    if (!parsed.isArray()) return out;
    for (size_t i = 0; i < parsed.size(); ++i) {
        const json_mini::Value* item = parsed.at(i);
        if (!item || !item->isObject()) continue;
        out.push_back(toToolCall(*item));
    }
    return out;
}

}  // namespace agent::product::subagent
