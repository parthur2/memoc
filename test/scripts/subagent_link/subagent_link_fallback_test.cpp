// subagent_link_fallback_test.cpp —— 父调度调用**还在跑**（出参空）时的关联回退（纯逻辑，可单测）。
// 背景（用户 2026-11-02 报障）：刷新后正在跑的子 Agent 在右上角方框里消失 ⇒ 旧口径只认「出参里有它的 id」。
// 回退口径：同一条父消息里、创建时间不晚于该子 Agent 的**最晚**一条派生类调用（拆文件：主测试已顶破 30KB）。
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

// T10 出参空的父调用（还在跑）⇒ 按时序认领；出参非空却没有本子 Agent ⇒ 不认。
int main() {
    std::string err;
    if (!registerDispatchTools(&err)) {
        std::printf("FAIL 注册调度工具: %s\n", err.c_str());
        return 1;
    }
    const midware::ToolDefMap defs = midware::builtinToolDefs();
    check("T10 调度工具已进进程级工具基线",
          midware::toolSpawnsSubagent(defs, "agent_invoke") &&
          midware::toolSpawnsSubagent(defs, "agent_spawn"));
    // 更早的一条调度调用：它派生了别的子 Agent（出参里有 subid=22）。
    std::vector<ToolCallRow> calls;
    calls.push_back(mkCall(907, "agent_invoke", 86, 18, R"({"ok":true,"subid":22})", 1793619100000));
    // 父调用：派生了子 Agent 23，但它**还在跑** ⇒ 出参还没落库（空串）。
    calls.push_back(mkCall(908, "agent_invoke", 87, 18, "", 1793619198288));
    const midware::ParentLink p = midware::parentCallOf(calls, defs, 23, 18, 1793619198289);
    check("T10 父调用还在跑（出参空）也能按时序认到父",
          p.found && p.toolcall_id == 908 && p.round == 87, p.tool_name);
    check("T10 认到的父是派生类工具", midware::toolSpawnsSubagent(defs, p.tool_name));
    check("T10 认到的父挂在同一条父消息上", p.msg_id == 18, std::to_string(p.msg_id));
    // 调换调用顺序 ⇒ 认到的父不变（判定与顺序无关）。
    std::vector<ToolCallRow> reversed(calls.rbegin(), calls.rend());
    const midware::ParentLink rp = midware::parentCallOf(reversed, defs, 23, 18, 1793619198289);
    check("T10 调换调用顺序后认到的父仍是同一条", rp.found && rp.toolcall_id == 908, rp.tool_name);
    // 出参非空却没有本子 Agent（被拒的 spawn）⇒ 不认（不能把别的子 Agent 的父挂过来）。
    std::vector<ToolCallRow> rejected;
    rejected.push_back(mkCall(909, "agent_spawn", 88, 18,
                              R"({"ok":true,"rejected":[23],"started":0,"subids":[]})", 1793619200000));
    check("T10 被拒的 spawn（出参非空且没有本子 Agent）不认父",
          !midware::parentCallOf(rejected, defs, 23, 18, 1793619200001).found);
    // 别的消息里的调用 ⇒ 不认（子 Agent 归属父消息，不能跨消息挂）。
    check("T10 父调用在别的消息里 ⇒ 不认",
          !midware::parentCallOf(calls, defs, 23, 17, 1793619198289).found);
    // 创建时间晚于子 Agent ⇒ 不认（不可能是它的父）。
    check("T10 父调用晚于子 Agent 创建 ⇒ 不认",
          !midware::parentCallOf(calls, defs, 23, 18, 1793619198000).found);
    // 没有父调用信息（老数据 / 没给消息行号与时刻）⇒ 旧口径仍认得出带 subid 的那条。
    check("T10 不给消息行号与创建时刻时仍按出参认领",
          midware::parentCallOf(calls, defs, 22).found);
    std::printf("== subagent_link_fallback: %d/%d PASS ==\n", g_pass, g_pass + g_fail);
    return g_fail ? 1 : 0;
}
