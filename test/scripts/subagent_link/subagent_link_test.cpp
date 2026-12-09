// subagent_link_test.cpp —— 子 Agent 与父调度调用的关联判定（真库 + 真生产代码路径）。
// 被测对象 = src/midware/_util/subagent_link.{h,cpp}；覆盖 T1 工具声明 · T2 认领逻辑 · T3 告警判定 · T4 真库往返 · T5 真机快照。
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include "agent/infra/infra.h"
#include "agent/product/subagent/sub_agent_tools.h"
#include "agent/product/subagent/sub_agent_types.h"
#include "midware/_util/subagent_link.h"
#include "project_bridge_internal.h"
#include "storage/model/project/session/session_model.h"
#include "storage/product/bridge/facade/storage.h"
#include "storage/product/register/paths/paths.h"
#include "utils/support/fail_cost.h"

namespace fs = std::filesystem;

using agent::storage::Storage;
using agent::storage::model::entity::RoundRow;
using agent::storage::model::entity::SubAgentRow;
using agent::storage::model::entity::ToolCallRow;
using agent::storage::model::ToolCallSpec;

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

// 跳过一条（前提不成立时不算失败，例如真机库不存在）。
void skip(const std::string& name, const std::string& why) {
    std::printf("SKIP %s — %s\n", name.c_str(), why.c_str());
    std::fflush(stdout);
}

// 造一条工具调用行（只填本测试关心的字段）。
ToolCallRow mkCall(long long id, const std::string& tool, int round, long long msg,
                   long long subid, const std::string& output) {
    ToolCallRow r;
    r.toolcall_id = id;
    r.tool_name = tool;
    r.roundid = round;
    r.msg_id = msg;
    r.subid = subid;
    r.output = output;
    r.status = "done";
    return r;
}

// 生产顺序注册调度工具：Infra.init 之后才注册（tools() 未初始化时是空指针）。
bool registerDispatchTools(std::string* err) {
    if (!agent::infra::Infra::instance().init(err)) return false;
    agent::product::subagent::registerSubAgentTools();
    return true;
}

// 找真实工作区根：env 覆盖优先；否则从 exe 目录上溯找 build/release/.memoc/workspace。
std::string findLiveRoot() {
    const char* env = std::getenv("MEMOC_STORAGE_ROOT");
    if (env && *env) return std::string(env);
    fs::path dir = agent::storage::product::paths::exeDir();
    for (int i = 0; i < 6; ++i) {
        const fs::path cand = dir / "build" / "release" / ".memoc" / "workspace";
        if (fs::exists(cand)) return cand.string();
        if (!dir.has_parent_path() || dir.parent_path() == dir) break;
        dir = dir.parent_path();
    }
    return std::string();
}

// 把真实工作区的库拷进临时目录（测试只读副本 ⇒ 绝不碰用户数据）。
// 参数：live = 真实工作区根；dst = 临时根。返回：拷过去的文件数。
int copyLiveWorkspace(const std::string& live, const fs::path& dst) {
    std::error_code ec;
    int n = 0;
    const fs::path root(live);
    for (const char* name : {"registry.db", "registry.db-wal"}) {
        const fs::path src = root / name;
        if (!fs::exists(src)) continue;
        fs::copy_file(src, dst / name, fs::copy_options::overwrite_existing, ec);
        if (!ec) ++n;
    }
    for (const auto& ws : fs::directory_iterator(root, ec)) {
        if (!ws.is_directory() || ws.path().filename().string().empty()) continue;
        if (ws.path().filename().string()[0] == '.') continue;
        for (const auto& pr : fs::directory_iterator(ws.path(), ec)) {
            if (!pr.is_directory()) continue;
            for (const char* suffix : {"project.db", "project.db-wal"}) {
                const fs::path src = pr.path() / suffix;
                if (!fs::exists(src)) continue;
                const fs::path out = dst / ws.path().filename() / pr.path().filename() / suffix;
                fs::create_directories(out.parent_path(), ec);
                fs::copy_file(src, out, fs::copy_options::overwrite_existing, ec);
                if (!ec) ++n;
            }
        }
    }
    return n;
}

}  // namespace

// T1 工具声明：只有派生类工具声明 spawns_subagent（判定下沉到工具自己的声明）。
static void testT1ToolDeclaration() {
    std::string err;
    const bool ready = registerDispatchTools(&err);
    check("T1 调度工具注册成功", ready, err);
    if (!ready) return;
    const midware::ToolDefMap defs = midware::builtinToolDefs();
    check("T1 agent_spawn 已进进程级工具基线", defs.count("agent_spawn") > 0);
    check("T1 agent_invoke 已进进程级工具基线", defs.count("agent_invoke") > 0);
    // 🔴 名单不写死在这里：取产品层真源（新增派生工具不会让本闸门假红）。
    const auto& derived = agent::product::subagent::subAgentSpawnToolNames();
    bool allDeclared = true;
    bool noExtra = true;
    std::string extra;
    for (const auto& kv : defs) {
        const bool want = std::find(derived.begin(), derived.end(), kv.first) != derived.end();
        const bool has = midware::toolSpawnsSubagent(defs, kv.first);
        if (want && !has) allDeclared = false;
        if (!want && has) {
            noExtra = false;
            if (extra.empty()) extra = kv.first;
        }
    }
    check("T1 派生类工具都声明 spawns_subagent", allDeclared);
    check("T1 非派生类工具都不声明 spawns_subagent", noExtra, extra);
}

// T2 认领逻辑：查询类工具的出参也带 subid，但它不是「派生者」⇒ 不得被认领。
static void testT2ClaimLogic() {
    std::string err;
    registerDispatchTools(&err);
    const midware::ToolDefMap defs = midware::builtinToolDefs();
    std::vector<ToolCallRow> calls;
    calls.push_back(mkCall(1729, "agent_invoke", 2, 77, 0,
                            R"({"ok":true,"subid":9,"status":"done"})"));
    calls.push_back(mkCall(1750, "agent_spawn", 3, 77, 0,
                            R"({"ok":true,"subids":[10,11,12,13],"started":4})"));
    calls.push_back(mkCall(1789, "agent_history", 5, 77, 0,
                            R"({"ok":true,"subid":10,"round_count":19})"));
    calls.push_back(mkCall(1790, "agent_result", 5, 77, 0,
                            R"({"ok":true,"results":[{"subid":11,"status":"failed"}]})"));
    const midware::ParentLink p9 = midware::parentCallOf(calls, defs, 9);
    const midware::ParentLink p10 = midware::parentCallOf(calls, defs, 10);
    const midware::ParentLink p11 = midware::parentCallOf(calls, defs, 11);
    check("T2 subid=9 的父是 agent_invoke",
          p9.found && p9.tool_name == "agent_invoke" && p9.toolcall_id == 1729, p9.tool_name);
    check("T2 subid=10 的父是 agent_spawn（P0：不是 agent_history）",
          p10.found && p10.tool_name == "agent_spawn" && p10.toolcall_id == 1750, p10.tool_name);
    check("T2 subid=11 的父是 agent_spawn",
          p11.found && p11.tool_name == "agent_spawn" && p11.toolcall_id == 1750, p11.tool_name);
    const midware::ParentLink none = midware::parentCallOf(calls, defs, 999);
    check("T2 没人派生的 subid 认不到父", !none.found);
    const midware::ToolDefMap empty;
    const midware::ParentLink noDecl = midware::parentCallOf(calls, empty, 10);
    check("T2 工具没声明 spawns_subagent ⇒ 谁都不认领", !noDecl.found);
    std::vector<ToolCallRow> reversed(calls.rbegin(), calls.rend());
    const midware::ParentLink r10 = midware::parentCallOf(reversed, defs, 10);
    check("T2 调换调用顺序后 subid=10 的父仍是 agent_spawn（认领与顺序无关）",
          r10.found && r10.tool_name == "agent_spawn" && r10.toolcall_id == 1750, r10.tool_name);
    const midware::ParentLink r11 = midware::parentCallOf(reversed, defs, 11);
    check("T2 调换调用顺序后 subid=11 的父仍是 agent_spawn",
          r11.found && r11.tool_name == "agent_spawn" && r11.toolcall_id == 1750, r11.tool_name);
    const midware::ParentLink r9 = midware::parentCallOf(reversed, defs, 9);
    check("T2 调换调用顺序后 subid=9 的父仍是 agent_invoke",
          r9.found && r9.tool_name == "agent_invoke" && r9.toolcall_id == 1729, r9.tool_name);
}

// T3 告警判定：失败状态 / 失败原因 / 轮次报错 / 工具失败，任一命中就是告警。
static void testT3Alert() {
    SubAgentRow row;
    std::vector<RoundRow> rounds;
    std::vector<ToolCallRow> calls;
    check("T3 正常子 Agent 不告警", !midware::agentHasAlert(row, rounds, calls));
    row.runstatus = 3;
    check("T3 runstatus=3（失败）告警", midware::agentHasAlert(row, rounds, calls));
    row.runstatus = 4;
    check("T3 runstatus=4（可恢复中断）告警", midware::agentHasAlert(row, rounds, calls));
    row.runstatus = 2;
    row.errormsg = "LLM 调用失败";
    check("T3 有失败原因告警", midware::agentHasAlert(row, rounds, calls));
    row.errormsg.clear();
    RoundRow r;
    r.error = "上游 502";
    rounds.push_back(r);
    check("T3 轮次报错告警", midware::agentHasAlert(row, rounds, calls));
    rounds.clear();
    ToolCallRow t = mkCall(1, "file_read", 1, 0, 9, "");
    t.status = "error";
    calls.push_back(t);
    check("T3 工具失败告警", midware::agentHasAlert(row, rounds, calls));
}

// T9 失败成本：结构化 errormsg → 成本解码（烧了多少才失败）。
static void testT9FailCost() {
    SubAgentRow row;
    row.errormsg = "子 Agent 执行失败\n"
                   "{\"cost\":{\"usage_tokens\":12345,\"performtk\":42.5,\"duration_ms\":8123,"
                   "\"rounds\":5,\"failed_rounds\":2}}";
    const midware::SubAgentCost c = midware::costOf(row);
    check("T9 结构化成本解出来", c.valid);
    check("T9 失败烧掉的 token = 12345", c.usage_tokens == 12345);
    check("T9 耗时 = 8123 毫秒", c.duration_ms == 8123);
    check("T9 轮数 = 5", c.rounds == 5);
    check("T9 失败轮数 = 2", c.failed_rounds == 2);
    check("T9 人类可读文本只有首行",
          memoc::util::failcost::humanText(row.errormsg) == "子 Agent 执行失败");
    row.errormsg = "普通失败原因";
    check("T9 没有结构化段 ⇒ 没有成本", !midware::costOf(row).valid);
}

// T4 真库：生产存储 API 写入 → 读回 → 断言父子关联与告警落库一致。
static void testT4RealDb(Storage& store, long long pid, long long conv_id) {
    std::string err;
    const long long sub_a = store.subagents(pid).create(pid, conv_id, "子A", "任务A", &err);
    const long long sub_b = store.subagents(pid).create(pid, conv_id, "子B", "任务B", &err);
    check("T4 落两个子 Agent 行", sub_a > 0 && sub_b > 0, err);
    store.subagents(pid).setState(pid, sub_b, 3, "LLM 调用失败", &err);
    agent::storage::model::ToolCallSpec spec;
    spec.tool_name = "agent_spawn";
    spec.input = R"({"tasks":[{"title":"写文档"}]})";
    spec.output = R"({"ok":true,"subids":[)" + std::to_string(sub_a) + "," +
                  std::to_string(sub_b) + R"(],"started":2})";
    const long long spawn_id = store.toolcalls(pid).append(pid, conv_id, 3, 77, 0, spec, &err);
    check("T4 落 agent_spawn 工具调用行", spawn_id > 0, err);
    spec.tool_name = "agent_history";
    spec.output = R"({"ok":true,"subid":)" + std::to_string(sub_a) + R"(,"round_count":1})";
    const long long hist_id = store.toolcalls(pid).append(pid, conv_id, 5, 77, 0, spec, &err);
    check("T4 落 agent_history 工具调用行（假阳性源）", hist_id > 0, err);
    auto calls = store.toolcalls(pid).listBy(pid, conv_id, &err);
    auto subs = store.subagents(pid).listBy(pid, conv_id, &err);
    check("T4 读回工具调用行", calls.size() >= 2, err);
    check("T4 读回子 Agent 行", subs.size() >= 2, err);
    const midware::ToolDefMap defs = midware::builtinToolDefs();
    const midware::ParentLink pa = midware::parentCallOf(calls, defs, sub_a);
    check("T4 真库读回的 subid 父是 agent_spawn（不是 agent_history）",
          pa.found && pa.tool_name == "agent_spawn" && pa.toolcall_id == spawn_id, pa.tool_name);
    const midware::ParentLink pb = midware::parentCallOf(calls, defs, sub_b);
    check("T4 第二个子 Agent 的父也是同一个 agent_spawn",
          pb.found && pb.toolcall_id == spawn_id, pb.tool_name);
    std::vector<ToolCallRow> reversed(calls.rbegin(), calls.rend());
    const midware::ParentLink ra = midware::parentCallOf(reversed, defs, sub_a);
    check("T4 真库读回：调换顺序后父仍是 agent_spawn（认领与顺序无关）",
          ra.found && ra.tool_name == "agent_spawn" && ra.toolcall_id == spawn_id, ra.tool_name);
    for (const auto& s : subs) {
        std::vector<ToolCallRow> own;
        for (const auto& c : calls) {
            if (c.subid == s.subid) own.push_back(c);
        }
        const bool expect_alert = (s.runstatus == 3 || s.runstatus == 4) || !s.errormsg.empty();
        check("T4 子 Agent " + std::to_string(s.subid) + " 的告警判定与落库一致",
              midware::agentHasAlert(s, {}, own) == expect_alert);
    }
}

// T5 真机数据快照：真实工作区里每个子 Agent 的父调用都必须是声明了 spawns_subagent 的工具。
static void testT5LiveSnapshot(Storage& store) {
    std::string err;
    auto rows = store.db().registry().query("SELECT project_id FROM projectlist", {}, &err);
    if (err.size() || rows.empty()) {
        skip("T5 真机数据父子关联", "没有可读的项目数据");
        return;
    }
    const midware::ToolDefMap defs = midware::builtinToolDefs();
    int checked = 0;
    int wrong = 0;
    std::string firstWrong;
    for (const auto& pr : rows) {
        const long long pid = std::atoll(pr.get("project_id").c_str());
        auto convs = store.db().project(pid).query("SELECT DISTINCT conv_id FROM subagentlist", {}, &err);
        for (const auto& cr : convs) {
            const long long cid = std::atoll(cr.get("conv_id").c_str());
            auto calls = store.toolcalls(pid).listBy(pid, cid, &err);
            auto subs = store.subagents(pid).listBy(pid, cid, &err);
            std::vector<ToolCallRow> reversed(calls.rbegin(), calls.rend());
            for (const auto& s : subs) {
                const midware::ParentLink p = midware::parentCallOf(calls, defs, s.subid);
                const midware::ParentLink rp = midware::parentCallOf(reversed, defs, s.subid);
                ++checked;
                if (p.found && !midware::toolSpawnsSubagent(defs, p.tool_name)) {
                    ++wrong;
                    if (firstWrong.empty()) firstWrong = "subid=" + std::to_string(s.subid) + " 的父是 " + p.tool_name;
                }
                if (rp.found && rp.toolcall_id != (p.found ? p.toolcall_id : 0)) {
                    ++wrong;
                    if (firstWrong.empty()) firstWrong = "subid=" + std::to_string(s.subid) + " 的父随调用顺序变了";
                }
            }
        }
    }
    if (checked == 0) {
        skip("T5 真机数据父子关联", "真机数据里没有子 Agent");
        return;
    }
    check("T5 真机 " + std::to_string(checked) + " 个子 Agent 的父都是派生类工具且与调用顺序无关",
          wrong == 0, firstWrong);
}

// T6 生产命令回包：直接调 cmdLoadSessionSubagents，断言前端真正收到的那份 JSON。
// 参数：pid = 项目 id；cid = 业务 conversationId；expect_agents = 期望的子 Agent 数（<0 = 不校验）。
// 返回：回包里 agents[] 的条数（-1 = 回包不是 ok）。
static int callSubagentsCommand(long long pid, const std::string& cid, int expect_agents,
                                 const std::string& tag) {
    midware::Value args = midware::obj();
    args.obj["project_id"] = midware::num(pid);
    args.obj["conversation_id"] = midware::str(cid);
    const std::string raw = midware::cmdLoadSessionSubagents(args, 1);
    const midware::Value out = midware::argObj(raw);
    const midware::Value* okv = out.get("ok");
    check(tag + " 回包 ok=true", okv && okv->type == midware::Value::Bool && okv->b,
          raw.substr(0, 160));
    const midware::Value* agents = out.get("agents");
    if (!agents || agents->type != midware::Value::Arr) {
        check(tag + " 回包带 agents 数组", false, raw.substr(0, 160));
        return -1;
    }
    if (expect_agents >= 0) {
        check(tag + " 回包 agents 条数 = " + std::to_string(expect_agents),
              (int)agents->arr.size() == expect_agents,
              "actual=" + std::to_string(agents->arr.size()));
    }
    return (int)agents->arr.size();
}

// T6 生产命令回包：父调用字段必须是派生类工具；告警字段与落库一致。
static void testT6CommandPayload(Storage& store, long long pid, const std::string& cid,
                                  int expect_agents) {
    const int n = callSubagentsCommand(pid, cid, expect_agents, "T6");
    if (n < 0) return;
    midware::Value args = midware::obj();
    args.obj["project_id"] = midware::num(pid);
    args.obj["conversation_id"] = midware::str(cid);
    const midware::Value out = midware::argObj(midware::cmdLoadSessionSubagents(args, 1));
    const midware::Value* agents = out.get("agents");
    const midware::ToolDefMap defs = midware::builtinToolDefs();
    int withParent = 0;
    for (const auto& a : agents->arr) {
        const midware::Value* name = a.get("parent_tool_name");
        const midware::Value* tc = a.get("parent_toolcall_id");
        const midware::Value* rnd = a.get("parent_round");
        const midware::Value* alert = a.get("alert");
        // 🔴 message_id = 派生出它的父消息行号（不依赖父调用关联 ⇒ 父调用还在跑也认得出）。
        const midware::Value* mid = a.get("message_id");
        if (!name || !tc || !rnd || !alert || !mid) {
            check("T6 每个子 Agent 都带 parent_tool_name/parent_toolcall_id/parent_round/alert/message_id", false);
            return;
        }
        if (name->str.empty()) continue;
        ++withParent;
        const std::string subid = std::to_string((long long)a.get("subid")->asNumber());
        check("T6 子 Agent " + subid + " 的父是派生类工具（" + name->str + "）",
              midware::toolSpawnsSubagent(defs, name->str));
        check("T6 子 Agent " + subid + " 的父轮号大于 0",
              rnd->asNumber() > 0, "parent_round=" + rnd->asString());
    }
    check("T6 至少有一个子 Agent 认到了父调用", withParent > 0);
}

// T6 真机数据：每个带子 Agent 的会话都调一次生产命令，回包里的父必须是派生类工具。
static void testT6LivePayload(Storage& store) {
    std::string err;
    auto rows = store.db().registry().query("SELECT project_id FROM projectlist", {}, &err);
    if (err.size() || rows.empty()) {
        skip("T6 真机回包", "没有可读的项目数据");
        return;
    }
    int convs = 0;
    int wrong = 0;
    std::string firstWrong;
    const midware::ToolDefMap defs = midware::builtinToolDefs();
    for (const auto& pr : rows) {
        const long long pid = std::atoll(pr.get("project_id").c_str());
        auto cs = store.db().project(pid).query(
            "SELECT DISTINCT c.conversationId AS cid FROM subagentlist s "
            "JOIN conversationlist c ON c.conv_id = s.conv_id", {}, &err);
        for (const auto& cr : cs) {
            const std::string cid = cr.get("cid");
            if (cid.empty()) continue;
            ++convs;
            midware::Value args = midware::obj();
            args.obj["project_id"] = midware::num(pid);
            args.obj["conversation_id"] = midware::str(cid);
            const midware::Value out = midware::argObj(midware::cmdLoadSessionSubagents(args, 1));
            const midware::Value* agents = out.get("agents");
            if (!agents || agents->type != midware::Value::Arr) continue;
            for (const auto& a : agents->arr) {
                const midware::Value* name = a.get("parent_tool_name");
                if (!name || name->str.empty()) continue;
                if (midware::toolSpawnsSubagent(defs, name->str)) continue;
                ++wrong;
                if (firstWrong.empty()) firstWrong = cid + " 的父是 " + name->str;
            }
        }
    }
    if (convs == 0) {
        skip("T6 真机回包", "真机数据里没有带子 Agent 的会话");
        return;
    }
    check("T6 真机 " + std::to_string(convs) + " 个会话的生产回包：父都是派生类工具",
          wrong == 0, firstWrong);
}

// T7 生产写入链路：带 msg_id 的子 Agent 行 ⇒ 真的落库，且能按消息列出来。
// 参数：store = 存储门面；pid/conv_id = 项目与会话；msg_id = 归属的父消息。
static void testT7MsgIdPersist(Storage& store, long long pid, long long conv_id, long long msg_id) {
    std::string err;
    const long long sub = store.subagents(pid).create(pid, conv_id, msg_id, 3, 9, 2, 0,
                                                       "带归属的子Agent", "任务书", &err);
    check("T7 带 msg_id 的子 Agent 行建成功", sub > 0, err);
    agent::storage::model::entity::SubAgentRow row;
    check("T7 读回该子 Agent 行", store.subagents(pid).get(pid, sub, &row, &err), err);
    check("T7 读回的 msg_id 与写入一致", row.msg_id == msg_id, std::to_string(row.msg_id));
    auto byMsg = store.subagents(pid).listByMsg(pid, conv_id, msg_id, &err);
    check("T7 listByMsg 按消息列出该子 Agent", byMsg.size() == 1, std::to_string(byMsg.size()));
    auto all = store.subagents(pid).listBy(pid, conv_id, &err);
    check("T7 listBy 仍回全部子 Agent", all.size() == 3, std::to_string(all.size()));
}

// T8 回包的消息本体：msg_id 对得上、标题有内容、告警字段齐。
static void checkMsgDetailMessage(const midware::Value& out, long long msg_id) {
    const midware::Value* msg = out.get("message");
    check("T8 回包带 message 对象", msg && msg->type == midware::Value::Obj);
    if (!msg) return;
    const midware::Value* mid = msg->get("msg_id");
    check("T8 message.msg_id 与请求一致", mid && (long long)mid->asNumber() == msg_id);
    const midware::Value* title = msg->get("title");
    check("T8 message.title 有内容（用户提问原文）", title && !title->str.empty());
    check("T8 message 带 alert 标记", msg->get("alert") != nullptr);
    check("T8 message 带告警条数", msg->get("alert_count") != nullptr);
}

// T8 回包的主会话轮次：条数对得上，每个轮次带齐方框字段。
static void checkMsgDetailRounds(const midware::Value& out, int expect_rounds) {
    const midware::Value* rounds = out.get("rounds");
    check("T8 回包带 rounds 数组", rounds && rounds->type == midware::Value::Arr);
    if (!rounds || rounds->type != midware::Value::Arr) return;
    check("T8 rounds 条数 = " + std::to_string(expect_rounds),
          (int)rounds->arr.size() == expect_rounds, std::to_string(rounds->arr.size()));
    for (const auto& r : rounds->arr) {
        const midware::Value* owner = r.get("owner");
        const midware::Value* no = r.get("round_no");
        const midware::Value* tok = r.get("usage_tokens");
        const midware::Value* alert = r.get("alert");
        check("T8 每个轮次带 owner/round_no/usage_tokens/alert", owner && no && tok && alert);
        check("T8 主会话轮次的 owner = main", owner && owner->str == "main");
    }
}

// T8 回包的子 Agent：序号按消息内顺序、归属本消息、逐轮归属正确。
static void checkMsgDetailAgents(const midware::Value& out, long long msg_id) {
    const midware::Value* agents = out.get("agents");
    check("T8 回包带 agents 数组", agents && agents->type == midware::Value::Arr);
    if (!agents || agents->type != midware::Value::Arr) return;
    int owned = 0;
    for (size_t i = 0; i < agents->arr.size(); ++i) {
        const auto& ag = agents->arr[i];
        const midware::Value* seq = ag.get("seq");
        const midware::Value* amid = ag.get("msg_id");
        const midware::Value* tok = ag.get("usage_tokens");
        const midware::Value* alert = ag.get("alert");
        check("T8 每个子 Agent 带 seq/msg_id/usage_tokens/alert", seq && amid && tok && alert);
        check("T8 子 Agent 序号按消息内顺序（" + std::to_string((long long)seq->asNumber()) + "）",
              seq && (long long)seq->asNumber() == (long long)i + 1);
        if (amid && (long long)amid->asNumber() == msg_id) ++owned;
        const midware::Value* ar = ag.get("rounds");
        if (ar && ar->type == midware::Value::Arr) {
            for (const auto& r : ar->arr) {
                const midware::Value* owner = r.get("owner");
                check("T8 子 Agent 的轮次 owner = agent", owner && owner->str == "agent");
            }
        }
    }
    check("T8 至少有一个子 Agent 直接归属本消息", owned >= 1);
}

// T8 生产命令回包：load_session_msgdetail —— 方框区的数据（归属 / token 合计 / 告警全在后端算好）。
// 参数：store = 存储门面；pid = 项目 id；cid = 业务 conversationId；msg_id = 目标消息；
//       expect_rounds = 期望的主会话轮数。
static void testT8MsgDetailCommand(Storage& store, long long pid, const std::string& cid,
                                   long long msg_id, int expect_rounds) {
    midware::Value args = midware::obj();
    args.obj["project_id"] = midware::num(pid);
    args.obj["conversation_id"] = midware::str(cid);
    args.obj["message_id"] = midware::num(msg_id);
    const std::string raw = midware::cmdLoadSessionMsgDetail(args, 1);
    const midware::Value out = midware::argObj(raw);
    const midware::Value* okv = out.get("ok");
    check("T8 回包 ok=true", okv && okv->type == midware::Value::Bool && okv->b, raw.substr(0, 200));
    checkMsgDetailMessage(out, msg_id);
    checkMsgDetailRounds(out, expect_rounds);
    checkMsgDetailAgents(out, msg_id);
}

// T9 失败回包**必须带定位 ID**（用户 2026-11-01 要求）：错误文案只有一句话时，
//    没有 ID 就不知道是哪个会话的哪条消息 ⇒ 排查只能猜。
// 参数：pid = 项目 id；cid = 业务 conversationId；msg_id = **不存在的**消息号。
static void testT9ErrorCarriesIds(long long pid, const std::string& cid) {
    midware::Value args = midware::obj();
    args.obj["project_id"] = midware::num(pid);
    args.obj["conversation_id"] = midware::str(cid);
    args.obj["message_id"] = midware::num(999999);
    const std::string raw = midware::cmdLoadSessionMsgDetail(args, 1);
    const midware::Value out = midware::argObj(raw);
    const midware::Value* okv = out.get("ok");
    check("T9 回包 ok=false", okv && okv->type == midware::Value::Bool && !okv->b, raw.substr(0, 200));
    const midware::Value* pidv = out.get("project_id");
    check("T9 回包带 project_id", pidv && pidv->type == midware::Value::Number, raw.substr(0, 200));
    const midware::Value* cidv = out.get("conversation_id");
    check("T9 回包带 conversation_id",
          cidv && cidv->type == midware::Value::String && cidv->str == cid, raw.substr(0, 200));
    const midware::Value* midv = out.get("msg_id");
    check("T9 回包带 msg_id",
          midv && midv->type == midware::Value::Number && (long long)midv->num == 999999,
          raw.substr(0, 200));
    const midware::Value* modv = out.get("module");
    check("T9 回包带错误所属模块",
          modv && modv->type == midware::Value::String && modv->str == "load_session_msgdetail",
          raw.substr(0, 200));
}

// 真库段的准备：建项目 + 建会话 + 建消息 + 两轮 ⇒ 返回 pid（失败返回 <=0）；msg_id 出参。
static long long setupLiveDb(Storage& store, const fs::path& tmp, std::error_code& ec,
                             std::string& err, long long* out_msg_id) {
    const long long pid = store.projects().ensureProject(1, "/tmp/subagent_link",
                                                        "subagent_link", &err);
    fs::create_directories(tmp.string() + "/1/" + std::to_string(pid), ec);
    agent::storage::model::SessionSpec sspec;
    sspec.project_id = pid;
    sspec.conversation_id = "conv-subagent-link";
    sspec.title = "子 Agent 关联测试";
    const long long conv_id = store.sessions(pid).createSession(sspec, &err);
    check("T4 建会话", conv_id > 0, err);
    testT4RealDb(store, pid, conv_id);
    const long long msg_id = store.messages(pid).append(pid, conv_id, "conv-subagent-link", 1,
                                                      "user", "帮我分析一下这段代码", "", "m", &err);
    check("T7 建消息行", msg_id > 0, err);
    store.rounds(pid).ensure(pid, conv_id, 1, 0, msg_id, "m", "sys", "user ctx", &err);
    store.rounds(pid).ensure(pid, conv_id, 2, 0, msg_id, "m", "sys", "user ctx 2", &err);
    testT7MsgIdPersist(store, pid, conv_id, msg_id);
    if (out_msg_id) *out_msg_id = msg_id;
    return pid;
}

int main() {
    std::string err;
    if (!registerDispatchTools(&err)) {
        std::printf("FAIL 注册调度工具: %s\n", err.c_str());
        return 1;
    }
    testT1ToolDeclaration();
    testT2ClaimLogic();
    testT3Alert();
    testT9FailCost();

    const fs::path tmp = fs::temp_directory_path() / "memoc_subagent_link_test";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp);
    const std::string live = findLiveRoot();
    if (!live.empty() && fs::exists(fs::path(live) / "registry.db")) {
        copyLiveWorkspace(live, tmp);
    }
    Storage& store = Storage::instance();
    if (!store.open(tmp.string(), &err)) {
        std::printf("FAIL 开库: %s\n", err.c_str());
        return 1;
    }
    long long msg_id = 0;
    const long long pid = setupLiveDb(store, tmp, ec, err, &msg_id);
    testT8MsgDetailCommand(store, pid, "conv-subagent-link", msg_id, 2);
    testT9ErrorCarriesIds(pid, "conv-subagent-link");
    testT5LiveSnapshot(store);
    testT6CommandPayload(store, pid, "conv-subagent-link", 3);
    testT6LivePayload(store);
    store.close();
    fs::remove_all(tmp, ec);
    std::printf("== subagent_link: %d/%d PASS ==\n", g_pass, g_pass + g_fail);
    return g_fail ? 1 : 0;
}
