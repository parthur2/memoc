// test_sub_agent_tool_outputs.cpp —— 验证 10 个调度工具的返回信封与输出结构
// 覆盖:成功信封可被 json_mini 解析、空库返回合法信封、truncateForLLM 截断边界。
#include "product/subagent/sub_agent_tools.h"
#include "product/subagent/sub_agent_types.h"

#include "infra/entity/context.h"
#include "infra/entity/tool_call.h"
#include "storage/model/entity/session.h"
#include "storage/product/bridge/facade/storage.h"

#include <filesystem>
#include <iostream>
#include <string>

using namespace agent::product::subagent;

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool ok, const std::string& name, const std::string& detail = "") {
    if (ok) {
        ++g_pass;
        std::cout << "PASS " << name << "\n";
    } else {
        ++g_fail;
        std::cout << "FAIL " << name << (detail.empty() ? "" : "  " + detail) << "\n";
    }
}

std::string runRoot() {
    std::error_code ec;
    std::filesystem::path dir = std::filesystem::path(__FILE__).parent_path();
    return (dir / "_run" / "outputs").string();
}

// 解析输出文本;失败返回 ok=false 的空对象。
json_mini::Value parseOutput(const std::string& text, bool* ok) {
    try {
        json_mini::Value v = json_mini::parse(text);
        *ok = true;
        return v;
    } catch (const std::exception&) {
        *ok = false;
        return json_mini::Value::makeObject();
    }
}

// 断言输出是「ok=true 的合法 JSON」,并返回解析好的对象。
json_mini::Value expectOkEnvelope(const agent::infra::ToolResult& r, const std::string& what) {
    bool parsed = false;
    const json_mini::Value v = parseOutput(r.output, &parsed);
    check(parsed, what + " ⇒ 输出是合法 JSON", r.output);
    if (!parsed) return v;
    const json_mini::Value* okv = v.get("ok");
    check(okv && okv->type == json_mini::Value::Bool && okv->b, what + " ⇒ ok=true", r.output);
    return v;
}

// 断言输出是「ok=false + error 非空 的合法 JSON」。
void expectFailEnvelope(const agent::infra::ToolResult& r, const std::string& what) {
    bool parsed = false;
    const json_mini::Value v = parseOutput(r.output, &parsed);
    check(parsed, what + " ⇒ 输出是合法 JSON", r.output);
    if (!parsed) return;
    const json_mini::Value* okv = v.get("ok");
    check(okv && okv->type == json_mini::Value::Bool && !okv->b, what + " ⇒ ok=false", r.output);
    const json_mini::Value* err = v.get("error");
    check(err && err->type == json_mini::Value::String && !err->str.empty(), what + " ⇒ error 非空",
          r.output);
}

// 工具调用(上下文自造)。
agent::infra::ToolResult callTool(const agent::infra::AgentContext& ctx, const std::string& tool,
                                  const std::string& args_json) {
    agent::infra::ToolCall tc;
    tc.name = tool;
    tc.arguments_json = args_json;
    return agent::product::subagent::run(ctx, tc);
}

// 造一个会话上下文。
agent::infra::AgentContext makeCtx(long long pid, long long conv_id) {
    agent::infra::AgentContext ctx;
    ctx.project_id = pid;
    ctx.conversation_id = conv_id;
    ctx.message_id = 1;
    ctx.session_id = "sid-out";
    return ctx;
}

// ---- 1. truncateForLLM 的边界 ----
void test_truncate_edges() {
    std::cout << "-- truncateForLLM 边界 --\n";
    check(truncateForLLM("", 100).empty(), "空串原样返回");
    const std::string exact(100, 'A');
    check(truncateForLLM(exact, 100) == exact, "正好等于上限 ⇒ 原样返回");
    const std::string over(101, 'A');
    const std::string cut = truncateForLLM(over, 100);
    check(cut.size() > 100, "超过上限 ⇒ 被截断并加标注", std::to_string(cut.size()));
    check(cut.find("已省略") != std::string::npos, "标注了省略字节数");
    check(cut.find("保留头尾各一半") != std::string::npos, "标注了头尾各一半");
    check(cut.find("共 101 字节") != std::string::npos, "标注了总字节数");
    check(cut.find('A') == 0, "保留了头部内容");
    check(cut[cut.size() - 1] == 'A', "保留了尾部内容");
}

// ---- 2. truncateForLLM 的头尾各一半 ----
void test_truncate_head_tail() {
    std::cout << "-- truncateForLLM 头尾各一半 --\n";
    const std::string body(5000, 'B');
    const std::string cut = truncateForLLM(body, 1000);
    const size_t mark = cut.find("已省略");
    check(mark != std::string::npos, "含省略标注");
    if (mark == std::string::npos) return;
    const std::string head = cut.substr(0, mark);
    const std::string tail = cut.substr(cut.rfind(">…"));
    check(head.find('B') != std::string::npos, "头部保留原文");
    check(tail.find('B') != std::string::npos, "尾部保留原文");
    check(head.size() < 1000, "头部约占一半", std::to_string(head.size()));
}

// ---- 3. 空库下的 6 个读类工具 ----
void test_empty_db(long long pid) {
    std::cout << "-- 空库下的读类工具 --\n";
    const agent::infra::AgentContext ctx = makeCtx(pid, 999999);
    const auto list = expectOkEnvelope(callTool(ctx, "agent_list", "{}"), "agent_list 空库");
    check(list.get("agents") != nullptr, "agent_list 含 agents 字段");
    check(list.get("count") != nullptr, "agent_list 含 count 字段");
    const auto cl = expectOkEnvelope(callTool(ctx, "conv_list", "{}"), "conv_list 空库");
    check(cl.get("conversations") != nullptr, "conv_list 含 conversations 字段");
    const auto cm = expectOkEnvelope(callTool(ctx, "conv_messages", "{\"conv_id\":999999}"),
                                     "conv_messages 空会话");
    check(cm.get("messages") != nullptr, "conv_messages 含 messages 字段");
    const auto cr = expectOkEnvelope(callTool(ctx, "conv_roundlist", "{}"), "conv_roundlist 空库");
    check(cr.get("rounds") != nullptr, "conv_roundlist 含 rounds 字段");
    const auto ah = expectOkEnvelope(callTool(ctx, "agent_history", "{\"subid\":1,\"stype\":0}"),
                                     "agent_history 无轮次");
    check(ah.get("round_count") != nullptr, "agent_history 含 round_count 字段");
}

// ---- 4. agent_result:不存在的子 Agent ----
void test_agent_result_missing(long long pid) {
    std::cout << "-- agent_result 查不到 --\n";
    const agent::infra::AgentContext ctx = makeCtx(pid, 999999);
    const auto r = callTool(ctx, "agent_result", "{\"subids\":\"888888\"}");
    const auto v = expectOkEnvelope(r, "agent_result 查不到子 Agent");
    const json_mini::Value* results = v.get("results");
    check(results && results->isArray() && results->arr.size() == 1, "results 数组有 1 项");
    if (!results || results->arr.empty()) return;
    const json_mini::Value* status = results->arr[0].get("status");
    check(status && status->asString() == "unknown", "查不到 ⇒ status=unknown");
    check(results->arr[0].get("error") != nullptr, "查不到 ⇒ 带 error 字段");
}

// ---- 5. agent_wait:没有在飞子 Agent ----
void test_agent_wait_empty(long long pid) {
    std::cout << "-- agent_wait 无在飞 --\n";
    const agent::infra::AgentContext ctx = makeCtx(pid, 999999);
    const auto v = expectOkEnvelope(callTool(ctx, "agent_wait", "{}"), "agent_wait 无在飞");
    check(v.get("results") != nullptr, "含 results 字段");
    check(v.get("pending") != nullptr, "含 pending 字段");
    const json_mini::Value* timeout = v.get("timeout");
    check(timeout && timeout->type == json_mini::Value::Bool, "含 timeout 布尔字段");
    const json_mini::Value* mode = v.get("mode");
    check(mode && mode->asString() == "all", "默认 mode=all");
}

// ---- 6. agent_spawn:任务被拒(角色不可作子 Agent) ----
void test_agent_spawn_rejected(long long pid) {
    std::cout << "-- agent_spawn 任务被拒 --\n";
    const agent::infra::AgentContext ctx = makeCtx(pid, 999999);
    const auto v = expectOkEnvelope(
        callTool(ctx, "agent_spawn", "{\"tasks\":[{\"title\":\"t\",\"message\":\"m\",\"agent_id\":987654}]}"),
        "agent_spawn 角色不合法");
    const json_mini::Value* started = v.get("started");
    check(started && started->asNumber() == 0, "started=0");
    const json_mini::Value* rejected = v.get("rejected");
    check(rejected && rejected->isArray() && rejected->arr.size() == 1, "rejected 有 1 项");
    if (!rejected || rejected->arr.empty()) return;
    check(rejected->arr[0].get("reason") != nullptr, "被拒项带 reason 字段");
}

// ---- 7. agent_resume:已是完成态 ⇒ 被拒(不重开、不复活原 subid)----
void test_agent_resume_done(long long pid, long long conv_id, long long subid) {
    std::cout << "-- agent_resume 完成态 --\n";
    const agent::infra::AgentContext ctx = makeCtx(pid, conv_id);
    const auto v = expectOkEnvelope(callTool(ctx, "agent_resume", "{\"subids\":\"" +
                                                              std::to_string(subid) + "\"}"),
                                     "agent_resume 完成态");
    const json_mini::Value* subids = v.get("subids");
    check(subids && subids->isArray() && subids->arr.empty(),
          "完成态 ⇒ 不重开（顶层 subids 为空）");
    const json_mini::Value* rejected = v.get("rejected");
    check(rejected && rejected->isArray() && rejected->arr.size() == 1, "rejected 有 1 项");
    if (!rejected || rejected->arr.empty()) return;
    check(rejected->arr[0].get("error") != nullptr, "被拒项带 error 字段");
    check(rejected->arr[0].get("from_subid") != nullptr, "被拒项带 from_subid 字段");
}

// ---- 8. agent_list / agent_result / agent_history 读真实数据 ----
void test_with_data(long long pid, long long conv_id, long long subid) {
    std::cout << "-- 有数据时的读类工具 --\n";
    const agent::infra::AgentContext ctx = makeCtx(pid, conv_id);
    const auto list = expectOkEnvelope(callTool(ctx, "agent_list", "{}"), "agent_list 有数据");
    const json_mini::Value* agents = list.get("agents");
    check(agents && agents->isArray() && agents->arr.size() == 1, "agents 有 1 项");
    if (agents && !agents->arr.empty()) {
        const json_mini::Value* st = agents->arr[0].get("status");
        check(st && st->asString() == "done", "清单项 status=done");
        check(agents->arr[0].get("title") != nullptr, "清单项带 title");
        check(agents->arr[0].get("launch_kind") != nullptr, "清单项带 launch_kind");
        check(agents->arr[0].get("resumed") != nullptr, "清单项带 resumed 标记");
        check(agents->arr[0].get("resumed_into") != nullptr, "清单项带 resumed_into");
        check(agents->arr[0].get("resumable") != nullptr, "清单项带 resumable 标记");
        const json_mini::Value* lk = agents->arr[0].get("launch_kind");
        check(lk && lk->asString() == "unknown",
              "老数据（列值 0 + 无父调度调用）⇒ launch_kind=unknown",
              lk ? lk->asString() : "缺");
        const json_mini::Value* rs = agents->arr[0].get("resumed");
        check(rs && rs->type == json_mini::Value::Bool && !rs->b, "没被重开过 ⇒ resumed=false");
        const json_mini::Value* ri = agents->arr[0].get("resumed_into");
        check(ri && ri->asNumber() == 0, "没被重开过 ⇒ resumed_into=0");
        const json_mini::Value* rb = agents->arr[0].get("resumable");
        check(rb && rb->type == json_mini::Value::Bool && !rb->b,
              "已完成 ⇒ 不能重开 ⇒ resumable=false");
    }
    const auto res = expectOkEnvelope(callTool(ctx, "agent_result", "{\"subids\":\"" +
                                                              std::to_string(subid) + "\"}"),
                                      "agent_result 有数据");
    const json_mini::Value* results = res.get("results");
    check(results && results->isArray() && results->arr.size() == 1, "results 数组有 1 项");
    if (results && !results->arr.empty()) {
        check(results->arr[0].get("result") != nullptr, "结果项带 result 字段");
    }
    const auto hist = expectOkEnvelope(callTool(ctx, "agent_history", "{\"subid\":\"" +
                                                              std::to_string(subid) + "\",\"stype\":0}"),
                                       "agent_history 有轮次");
    const json_mini::Value* rounds = hist.get("rounds");
    check(rounds && rounds->isArray() && rounds->arr.size() == 1, "rounds 有 1 项");
}

// ---- 8b. agent_history stype=1:轮明细 ----
void test_history_detail(long long pid, long long conv_id, long long subid, long long round_id) {
    std::cout << "-- agent_history 轮明细 --\n";
    const agent::infra::AgentContext ctx = makeCtx(pid, conv_id);
    const std::string args = "{\"subid\":\"" + std::to_string(subid) +
                             "\",\"stype\":1,\"round_id\":" + std::to_string(round_id) + "}";
    const auto v = expectOkEnvelope(callTool(ctx, "agent_history", args), "agent_history 轮明细");
    check(v.get("round_id") != nullptr, "含 round_id 字段");
    check(v.get("round_no") != nullptr, "含 round_no 字段");
    check(v.get("think") != nullptr, "含 think 字段");
    check(v.get("content") != nullptr, "含 content 字段");
    const json_mini::Value* calls = v.get("tool_calls");
    check(calls && calls->isArray(), "含 tool_calls 数组");
    const auto bad = callTool(ctx, "agent_history", "{\"subid\":\"" + std::to_string(subid) +
                                                        "\",\"stype\":1,\"round_id\":99999999}");
    expectFailEnvelope(bad, "agent_history 轮号不存在");
}

// ---- 9. 失败信封结构 ----
void test_fail_envelope(long long pid) {
    std::cout << "-- 失败信封 --\n";
    const agent::infra::AgentContext ctx = makeCtx(pid, 999999);
    const auto r = callTool(ctx, "agent_result", "{}");
    check(!r.ok, "缺 subids ⇒ ok=false");
    expectFailEnvelope(r, "agent_result 缺 subids");
}

}  // namespace

int main() {
    std::cout << "==== sub_agent_tool_outputs_test ====\n";
    std::error_code ec;
    std::filesystem::remove_all(std::filesystem::path(runRoot()), ec);
    std::filesystem::create_directories(std::filesystem::path(runRoot()), ec);
    std::string err;
    if (!agent::storage::Storage::instance().open(runRoot(), &err)) {
        std::cout << "FAIL 打开存储库失败: " << err << "\n";
        return 1;
    }
    auto& st = agent::storage::Storage::instance();
    const long long pid = st.projects().ensureProject(1, "/tmp/subagent_outputs", "outputs", &err);
    if (pid <= 0) {
        std::cout << "FAIL 建项目失败: " << err << "\n";
        return 1;
    }
    agent::storage::model::SessionSpec spec;
    spec.project_id = pid;
    spec.conversation_id = "cid-out-1";
    spec.title = "测试会话";
    const long long conv_id = st.sessions(pid).createSession(spec, &err);
    const long long subid = st.subagents(pid).create(pid, conv_id, 1, 0, "任务一", "任务书", &err);
    st.subagents(pid).setResult(pid, subid, "", "干完了", "摘要", &err);
    st.subagents(pid).setState(pid, subid, kSubAgentDone, "", &err);
    const long long round_id = st.rounds(pid).ensure(pid, conv_id, 1, (int)subid, 0, "m", "", "u", &err);
    st.rounds(pid).appendContent(pid, conv_id, (int)subid, 1, "第一轮正文", &err);
    st.rounds(pid).appendThink(pid, conv_id, (int)subid, 1, "第一轮思考", &err);
    test_truncate_edges();
    test_truncate_head_tail();
    test_empty_db(pid);
    test_agent_result_missing(pid);
    test_agent_wait_empty(pid);
    test_agent_spawn_rejected(pid);
    test_agent_resume_done(pid, conv_id, subid);
    test_with_data(pid, conv_id, subid);
    test_history_detail(pid, conv_id, subid, round_id);
    test_fail_envelope(pid);
    std::cout << "================================\n";
    std::cout << "== sub_agent_tool_outputs: " << g_pass << "/" << (g_pass + g_fail) << " PASS ==\n";
    return g_fail;
}
