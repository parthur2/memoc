// builtin/shell/shell.cpp —— shell 的定义与执行：把一条命令交给 proc 通道跑，等它结束。
#include "infra/tool/builtin/shell/shell.h"

#include "infra/tool/builtin/proc/proc.h"

#include "../../../../../utils/support/json_mini.h"

#include <string>

namespace agent::infra::builtin::shell {

namespace {

// 从入参里取 timeout_ms（<=0 = 无限等；不传 = 默认 60 秒）。
long long timeoutArg(const json_mini::Value& args) {
    const json_mini::Value* v = args.get("timeout_ms");
    return v ? (long long)v->asNumber(kShellDefaultTimeoutMs) : kShellDefaultTimeoutMs;
}

}  // namespace

ToolDef def() {
    return {"shell",
            "执行命令：执行 shell 命令（Windows 走 cmd.exe /c，POSIX 走 /bin/sh -c；"
            "Windows 上请用 dir/type 等 cmd 命令，别用 ls/cat/pwd）。"
            "timeout_ms=最多等多少毫秒，不传默认 60000（60 秒），传 0 表示无限等；"
            "等待超时会终止该命令及其子进程",
            R"({"type":"object","properties":{"cmd":{"type":"string"},"timeout_ms":{"type":"number"}},"required":["cmd"]})",
            "cmd"};
}

ToolResult run(const AgentContext& ctx, const ToolCall& tc) {
    if (tc.name != "shell") {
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
    const json_mini::Value* v_cmd = args.get("cmd");
    const std::string cmd = v_cmd ? v_cmd->asString() : std::string();
    if (cmd.empty()) {
        ToolResult r;
        r.ok = false;
        r.error = "cmd empty";
        return r;
    }
    return builtin::proc::runShell(ctx, cmd, timeoutArg(args));
}

}  // namespace agent::infra::builtin::shell
