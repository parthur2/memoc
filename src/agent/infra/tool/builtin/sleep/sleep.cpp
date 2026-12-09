// builtin/sleep/sleep.cpp —— sleep 的定义与执行：等一小段时间（上限 60 秒）。
#include "infra/tool/builtin/sleep/sleep.h"

#include "../../../../../utils/support/json_mini.h"

#include <chrono>
#include <string>
#include <thread>

namespace agent::infra::builtin::sleep {

ToolDef def() {
    return {"sleep",
            "等待 N 秒",
            R"({"type":"object","properties":{"seconds":{"type":"number"}},"required":["seconds"]})",
            "seconds"};
}

ToolResult run(const AgentContext& ctx, const ToolCall& tc) {
    if (tc.name != "sleep") {
        ToolResult r;
        r.ok = false;
        r.error = "unknown builtin: " + tc.name;
        return r;
    }
    json_mini::Value args;
    try {
        args = json_mini::parse(tc.arguments_json.empty() ? "{}" : tc.arguments_json);
    } catch (const std::exception& ex) {
        ToolResult r;
        r.ok = false;
        r.error = std::string("[bad_arguments] 工具参数不是合法 JSON：") + ex.what();
        return r;
    }
    const json_mini::Value* v_sec = args.get("seconds");
    double seconds = v_sec ? v_sec->asNumber(0) : 0.0;
    if (seconds < 0) seconds = 0;
    if (seconds > 60) seconds = 60;
    std::this_thread::sleep_for(std::chrono::milliseconds((long long)(seconds * 1000)));
    ToolResult r;
    r.ok = true;
    r.output = "slept " + std::to_string(seconds) + "s";
    return r;
}

}  // namespace agent::infra::builtin::sleep
