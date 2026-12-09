// subagent_link_resume_test.cpp —— 重开路径（agent_resume）的父子关联判定（纯逻辑，可单测）。
// 语义（2026-11-03）：agent_resume 是「重开」——它**另起新的**子 Agent，出参顶层 subids 放的是**新** subid；
//   被重开的旧 subid 在 resumed_from 里 ⇒ 旧的不被认领。拆文件：主测试已顶破 30KB（AGENTS.md 三·代码规则）。
#include <cstdio>
#include <string>
#include <vector>

#include "agent/infra/infra.h"
#include "agent/product/subagent/sub_agent_tools.h"
#include "midware/_util/subagent_link.h"
#include "midware/_util/tool_meta.h"

using agent::storage::model::entity::ToolCallRow;

namespace {

int g_pass = 0;
int g_fail = 0;

// 断言一条：cond 为真记通过，否则记失败并打印期望/实际。
void check(const std::string& name, bool cond, const std::string& detail = "") {
    if (cond) {
        ++g_pass;
        std::printf("PASS %s\n", name.c_str());
    } else {
        ++g_fail;
        std::printf("FAIL %s%s%s\n", name.c_str(), detail.empty() ? "" : " — ", detail.c_str());
    }
    std::fflush(stdout);
}

// 造一条工具调用行（填本测试关心的字段：id / 工具名 / 轮号 / 消息 / 出参 / 创建时刻）。
ToolCallRow mkCall(long long id, const std::string& tool, int round, long long msg,
                   const std::string& output, long long createtime) {
    ToolCallRow r;
    r.toolcall_id = id;
    r.tool_name = tool;
    r.roundid = round;
    r.msg_id = msg;
    r.subid = 0;
    r.output = output;
    r.createtime = createtime;
    r.status = "done";
    return r;
}

// 生产顺序注册调度工具：Infra.init 之后才注册（tools() 未初始化时是空指针）。
bool registerDispatchTools(std::string* err) {
    if (!agent::infra::Infra::instance().init(err)) return false;
    agent::product::subagent::registerSubAgentTools();
    return true;
}

}  // namespace

// T11 重开路径的认领：新子 Agent 挂重开卡，被重开的旧子 Agent 仍挂原来那张卡。
int main() {
    std::string err;
    if (!registerDispatchTools(&err)) {
        std::printf("FAIL 注册调度工具: %s\n", err.c_str());
        return 1;
    }
    const midware::ToolDefMap defs = midware::builtinToolDefs();
    check("T11 重开工具声明 spawns_subagent（它确实派生了新子 Agent）",
          midware::toolSpawnsSubagent(defs, "agent_resume"));
    std::vector<ToolCallRow> calls;
    calls.push_back(mkCall(1801, "agent_spawn", 2, 77, R"({"ok":true,"subids":[7],"started":1})", 0));
    calls.push_back(mkCall(1802, "agent_resume", 3, 77,
                            R"({"ok":true,"subids":[9],"resumed_from":[7],"results":[]})", 0));
    const midware::ParentLink p9 = midware::parentCallOf(calls, defs, 9);
    check("T11 重开出来的新子 Agent 的父是 agent_resume",
          p9.found && p9.tool_name == "agent_resume" && p9.toolcall_id == 1802, p9.tool_name);
    const midware::ParentLink p7 = midware::parentCallOf(calls, defs, 7);
    check("T11 被重开的旧子 Agent 仍挂在原来的 agent_spawn 卡上（不被重开卡抢走）",
          p7.found && p7.tool_name == "agent_spawn" && p7.toolcall_id == 1801, p7.tool_name);
    // 调换调用顺序 ⇒ 认到的父不变（认领与调用顺序无关）。
    std::vector<ToolCallRow> reversed(calls.rbegin(), calls.rend());
    const midware::ParentLink r9 = midware::parentCallOf(reversed, defs, 9);
    check("T11 调换调用顺序后新子 Agent 的父仍是 agent_resume",
          r9.found && r9.tool_name == "agent_resume" && r9.toolcall_id == 1802, r9.tool_name);
    std::printf("== subagent_link_resume: %d/%d PASS ==\n", g_pass, g_pass + g_fail);
    return g_fail ? 1 : 0;
}
