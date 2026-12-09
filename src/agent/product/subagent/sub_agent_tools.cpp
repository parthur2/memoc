// product/subagent/sub_agent_tools.cpp —— 11 个调度工具的定义与写类实现
// 写类 5 个:agent_invoke / agent_spawn / agent_wait / agent_resume / agent_cancel;读类 6 个在 sub_agent_query.cpp。
#include "product/subagent/sub_agent_tools.h"

#include "infra/infra.h"
#include "product/agent.h"
#include "product/subagent/sub_agent_cancel.h"
#include "product/subagent/sub_agent_query.h"
#include "product/subagent/sub_agent_registry.h"
#include "product/subagent/sub_agent_reopen.h"
#include "product/subagent/sub_agent_runner.h"
#include "product/subagent/sub_agent_types.h"

#include "storage/product/bridge/facade/storage.h"
#include "support/text_util.h"
#include "support/warn_log.h"

#include <algorithm>
#include <chrono>

namespace agent::product::subagent {

namespace {

// 该 agent_id 是否可作子 Agent(必须在 agentlist 里且 is_subagent=1)。
bool isSubAgentRole(long long agent_id, std::string* reason) {
    agent::storage::model::entity::AgentRow row;
    std::string e;
    const bool found = agent::storage::Storage::instance().agents().getAgent(agent_id, &row, &e);
    if (found && row.is_subagent == 1) return true;
    if (reason) {
        *reason = "agent_id=" + std::to_string(agent_id) + " 不是可作子 Agent 的角色";
    }
    return false;
}

// 子 Agent 结果 → JSON 对象(成功信封;子 Agent 自己失败也走 ok=true)。
json_mini::Value resultJson(const SubAgentResult& res, long long max_bytes) {
    json_mini::Value o = json_mini::Value::makeObject();
    o.obj["ok"] = json_mini::Value::makeBool(true);
    o.obj["subid"] = json_mini::Value::makeNumber((double)res.subid);
    o.obj["agent_id"] = json_mini::Value::makeNumber((double)res.agent_id);
    o.obj["status"] = json_mini::Value::makeString(runStatusText(res.status));
    if (!res.result.empty()) {
        o.obj["result"] = json_mini::Value::makeString(truncateForLLM(res.result, max_bytes));
    }
    if (!res.result_summary.empty()) {
        o.obj["result_summary"] =
            json_mini::Value::makeString(truncateForLLM(res.result_summary, max_bytes));
    }
    o.obj["rounds"] = json_mini::Value::makeNumber((double)res.rounds);
    o.obj["tool_calls"] = json_mini::Value::makeNumber((double)res.tool_calls);
    o.obj["duration_ms"] = json_mini::Value::makeNumber((double)res.duration_ms);
    json_mini::Value files = json_mini::Value::makeArray();
    for (const auto& f : res.files_changed) files.arr.push_back(json_mini::Value::makeString(f));
    o.obj["files_changed"] = std::move(files);
    if (!res.error.empty()) o.obj["error"] = json_mini::Value::makeString(res.error);
    return o;
}

// ---- 写类工具 ----

// agent_invoke:串行调用一个子 Agent,阻塞到完成。
agent::infra::ToolResult runAgentInvoke(const agent::infra::AgentContext& ctx,
                                         const agent::infra::ToolCall& tc) {
    json_mini::Value args;
    std::string err;
    if (!parseArgs(tc.arguments_json, &args, &err)) return failTool(err);
    const std::string title = strField(args, "title");
    const std::string message = strField(args, "message");
    const long long agent_id = intField(args, "agent_id", 0);
    if (title.empty() || message.empty()) return failTool("agent_invoke 需要 title 与 message");
    if (agent_id <= 0) return failTool("agent_invoke 需要 agent_id");
    if (!isSubAgentRole(agent_id, &err)) return failTool(err);
    SubAgentSpec spec;
    spec.title = title;
    spec.message = message;
    spec.agent_id = agent_id;
    spec.model_mid = intField(args, "model_mid", 0);
    spec.timeout_sec = (int)intField(args, "timeout_sec", 0);
    spec.parent_tool_call_id = tc.id;
    // 🔴 派生方式落库：串行 = agent_invoke（阻塞到完成）。resume 只认并行派生的。
    spec.launch_kind = kLaunchSerial;
    SubAgentResult res;
    if (!runSubAgent(ctx, spec, &res, &err)) return failTool(err);
    return okTool(resultJson(res, outputLimit(ctx)));
}

// agent_spawn 的单个 task 处理:校验 + 起线程。
// 参数:ctx = 会话上下文；t = task 对象；model_mid = 指定模型；timeout_sec = 超时；
//       parent_tool_call_id = 父会话 agent_spawn 调用 id；subid/rej = 出参。返回 true = 已起。
bool spawnOneTask(const agent::infra::AgentContext& ctx, const json_mini::Value& t,
                  long long model_mid, int timeout_sec, const std::string& parent_tool_call_id,
                  long long* subid, json_mini::Value* rej) {
    const std::string title = strField(t, "title");
    const std::string message = strField(t, "message");
    const long long agent_id = intField(t, "agent_id", 0);
    rej->obj["task"] = json_mini::Value::makeString(title);
    if (title.empty() || message.empty()) {
        rej->obj["reason"] = json_mini::Value::makeString("缺少 title 或 message");
        return false;
    }
    if (agent_id <= 0) {
        rej->obj["reason"] = json_mini::Value::makeString("缺少 agent_id");
        return false;
    }
    std::string err;
    if (!isSubAgentRole(agent_id, &err)) {
        rej->obj["reason"] = json_mini::Value::makeString(err);
        return false;
    }
    SubAgentSpec spec;
    spec.title = title;
    spec.message = message;
    spec.agent_id = agent_id;
    spec.model_mid = model_mid;
    spec.timeout_sec = timeout_sec;
    spec.parent_tool_call_id = parent_tool_call_id;
    // 🔴 派生方式落库：并行 = agent_spawn（立即返回 subid）。只有并行的才可能被 agent_resume 重开。
    spec.launch_kind = kLaunchParallel;
    if (!spawnSubAgent(ctx, spec, subid, &err)) {
        rej->obj["reason"] = json_mini::Value::makeString(err);
        return false;
    }
    return true;
}

// agent_spawn:并行调用多个子 Agent,立即返回 subid。
agent::infra::ToolResult runAgentSpawn(const agent::infra::AgentContext& ctx,
                                        const agent::infra::ToolCall& tc) {
    json_mini::Value args;
    std::string err;
    if (!parseArgs(tc.arguments_json, &args, &err)) return failTool(err);
    json_mini::Value tasks;
    if (!parseArrayField(args, "tasks", &tasks, &err)) {
        return failTool(err.empty() ? "agent_spawn 需要 tasks 数组" : err);
    }
    if (tasks.size() == 0) return failTool("agent_spawn 需要 tasks 数组");
    const long long model_mid = intField(args, "model_mid", 0);
    const int timeout_sec = (int)intField(args, "timeout_sec", 0);
    json_mini::Value subids = json_mini::Value::makeArray();
    json_mini::Value rejected = json_mini::Value::makeArray();
    int started = 0;
    for (size_t i = 0; i < tasks.size(); ++i) {
        const json_mini::Value* t = tasks.at(i);
        if (!t || !t->isObject()) continue;
        long long subid = 0;
        json_mini::Value rej = json_mini::Value::makeObject();
        if (!spawnOneTask(ctx, *t, model_mid, timeout_sec, tc.id, &subid, &rej)) {
            rejected.arr.push_back(std::move(rej));
            continue;
        }
        subids.arr.push_back(json_mini::Value::makeNumber((double)subid));
        ++started;
    }
    // 回收上一轮已结束的后台线程(否则线程句柄常驻不释放)。
    SubAgentRegistry::instance().reapSpawnedThreads();
    json_mini::Value o = json_mini::Value::makeObject();
    o.obj["ok"] = json_mini::Value::makeBool(true);
    o.obj["subids"] = std::move(subids);
    o.obj["started"] = json_mini::Value::makeNumber((double)started);
    o.obj["rejected"] = std::move(rejected);
    return okTool(o);
}

// 取子 Agent 的状态与结果(读库,不等)。
json_mini::Value subAgentResultJson(long long pid, long long subid, long long max_bytes) {
    json_mini::Value o = json_mini::Value::makeObject();
    o.obj["subid"] = json_mini::Value::makeNumber((double)subid);
    agent::storage::model::entity::SubAgentRow row;
    std::string e;
    if (!loadSubAgentRow(pid, subid, &row, &e)) {
        o.obj["status"] = json_mini::Value::makeString("unknown");
        o.obj["error"] = json_mini::Value::makeString(e.empty() ? "子 Agent 不存在" : e);
        return o;
    }
    o.obj["status"] = json_mini::Value::makeString(runStatusText(row.runstatus));
    if (!row.result.empty()) {
        o.obj["result"] = json_mini::Value::makeString(truncateForLLM(row.result, max_bytes));
    }
    if (!row.result_summary.empty()) {
        o.obj["result_summary"] =
            json_mini::Value::makeString(truncateForLLM(row.result_summary, max_bytes));
    }
    return o;
}

// 等子 Agent：分片等待，每片查一次父会话的取消标志。
// 🔴 父会话被取消 ⇒ 立刻返回（不再干等子 Agent 跑完；最长 300s 的默认等待是「停止很慢」的主因之一）。
// 返回 true = 目标已到终态；false = 超时或父会话被取消。
static bool waitSubAgents(const agent::infra::AgentContext& ctx,
                   const std::vector<long long>& targets, bool wait_any, int wait_sec,
                   bool* timed_out) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(wait_sec);
    for (;;) {
        if (SubAgentRegistry::instance().waitFor(targets, wait_any, 1)) return true;
        auto* sess = Agent::instance().getSession(ctx.session_id);
        if (sess && sess->cancelRequested()) return false;
        if (std::chrono::steady_clock::now() >= deadline) {
            if (timed_out) *timed_out = true;
            return false;
        }
    }
}

// agent_wait:等子 Agent 结束并把结果回喂给 LLM。
agent::infra::ToolResult runAgentWait(const agent::infra::AgentContext& ctx,
                                       const agent::infra::ToolCall& tc) {
    json_mini::Value args;
    std::string err;
    if (!parseArgs(tc.arguments_json, &args, &err)) return failTool(err);
    const std::string mode = strField(args, "mode").empty() ? "all" : strField(args, "mode");
    const int timeout_sec = (int)intField(args, "timeout_sec", 0);
    std::vector<long long> targets;
    const json_mini::Value* ids = args.get("subids");
    if (ids) {
        targets = parseSubIdList(*ids, &err);
        if (!err.empty()) return failTool(err);
    }
    if (targets.empty()) {
        targets = SubAgentRegistry::instance().runningByParent(ctx.session_id);
    }
    const bool wait_any = (mode == "any");
    bool timed_out = false;
    if (!targets.empty()) {
        // 超时兜底 300 秒:不传 timeout_sec 时不让模型无限等。
        const int wait_sec = timeout_sec > 0 ? timeout_sec : 300;
        bool timed_out_local = false;
        waitSubAgents(ctx, targets, wait_any, wait_sec, &timed_out_local);
        // 🔴 只有「等超时了」才算超时；父会话被取消而提前返回**不算超时**。
        timed_out = timed_out_local;
    }
    const long long limit = outputLimit(ctx);
    json_mini::Value results = json_mini::Value::makeArray();
    json_mini::Value pending = json_mini::Value::makeArray();
    for (long long id : targets) {
        json_mini::Value item = subAgentResultJson(ctx.project_id, id, limit);
        const json_mini::Value* st = item.get("status");
        const std::string status = st ? st->asString() : std::string();
        if (status == "running" || status == "created") {
            pending.arr.push_back(json_mini::Value::makeNumber((double)id));
        }
        results.arr.push_back(std::move(item));
    }
    // 回收已结束的后台线程(否则 spawn 起的线程句柄常驻不释放)。
    SubAgentRegistry::instance().reapSpawnedThreads();
    json_mini::Value o = json_mini::Value::makeObject();
    o.obj["ok"] = json_mini::Value::makeBool(true);
    o.obj["results"] = std::move(results);
    o.obj["pending"] = std::move(pending);
    o.obj["timeout"] = json_mini::Value::makeBool(timed_out);
    o.obj["mode"] = json_mini::Value::makeString(wait_any ? "any" : "all");
    return okTool(o);
}

// agent_resume 的目标集合：显式给 subids 就用它；不给 ⇒ 自动挑「当前消息里可重开的那些」。
// 参数：ctx = 父会话上下文；args = 工具入参；targets = 出参目标列表。
// 返回：失败原因（空串 = 成功）。
std::string collectResumeTargets(const agent::infra::AgentContext& ctx, const json_mini::Value& args,
                                 std::vector<long long>* targets) {
    std::string err;
    if (const json_mini::Value* ids = args.get("subids")) {
        *targets = parseSubIdList(*ids, &err);
        if (!err.empty()) return err;
        if (targets->empty()) return "agent_resume 的 subids 没解析出任何子 Agent id";
        return std::string();
    }
    std::string e;
    *targets = reopenableSubAgents(ctx, &e);
    if (!e.empty()) return e;
    if (targets->empty()) {
        return "没有可重开的子 Agent（要「当前这条消息里失败/中断、且是 agent_spawn 并行派生的」）";
    }
    return std::string();
}

// 逐个目标各自的续跑要求：items:[{subid,instruction}] 优先，其次全局 instruction。
// 参数：args = 工具入参；targets = 目标 subid 列表。返回：重开请求列表。
std::vector<ReopenRequest> buildReopenRequests(const json_mini::Value& args,
                                                const std::vector<long long>& targets) {
    const std::string instruction = strField(args, "instruction");
    std::vector<ReopenRequest> reqs;
    reqs.reserve(targets.size());
    for (long long id : targets) {
        ReopenRequest r;
        r.from_subid = id;
        r.instruction = instruction;
        reqs.push_back(r);
    }
    const json_mini::Value* items = args.get("items");
    if (!items || !items->isArray()) return reqs;
    for (const auto& it : items->arr) {
        const json_mini::Value* sid = it.get("subid");
        if (!sid) continue;
        const long long id = static_cast<long long>(sid->asNumber());
        const std::string ins = it.get("instruction") ? it.get("instruction")->asString() : "";
        for (auto& r : reqs) {
            if (r.from_subid == id) { r.instruction = ins; break; }
        }
    }
    return reqs;
}

// agent_resume 的出参：顶层 subids=新起的 / resumed_from=被重开的旧的 / results / rejected。
// 参数：ctx = 父会话上下文；outs = 逐项重开结果；timed_out = 是否等超时；limit = 输出截断上限。
json_mini::Value buildResumeOutput(const agent::infra::AgentContext& ctx,
                                   const std::vector<ReopenOutcome>& outs, bool timed_out,
                                   long long limit) {
    json_mini::Value results = json_mini::Value::makeArray();
    json_mini::Value new_subids = json_mini::Value::makeArray();
    json_mini::Value resumed_from = json_mini::Value::makeArray();
    json_mini::Value rejected = json_mini::Value::makeArray();
    for (const auto& o : outs) {
        json_mini::Value item = json_mini::Value::makeObject();
        item.obj["from_subid"] = json_mini::Value::makeNumber((double)o.from_subid);
        if (!o.ok) {
            item.obj["status"] = json_mini::Value::makeString("rejected");
            item.obj["error"] = json_mini::Value::makeString(o.error);
            rejected.arr.push_back(std::move(item));
            continue;
        }
        new_subids.arr.push_back(json_mini::Value::makeNumber((double)o.new_subid));
        resumed_from.arr.push_back(json_mini::Value::makeNumber((double)o.from_subid));
        json_mini::Value ok = subAgentResultJson(ctx.project_id, o.new_subid, limit);
        ok.obj["from_subid"] = json_mini::Value::makeNumber((double)o.from_subid);
        results.arr.push_back(std::move(ok));
    }
    json_mini::Value o = json_mini::Value::makeObject();
    o.obj["ok"] = json_mini::Value::makeBool(true);
    o.obj["subids"] = std::move(new_subids);
    o.obj["resumed_from"] = std::move(resumed_from);
    o.obj["results"] = std::move(results);
    o.obj["rejected"] = std::move(rejected);
    o.obj["timeout"] = json_mini::Value::makeBool(timed_out);
    return o;
}

// agent_resume:把**失败/中断的并行子 Agent 重开一个**（不复活原 subid，另起新的）。
// 🔴 准入四条（见 judgeResume）：当前消息之内 + 并行 spawn 派生 + 失败/中断 + 没被重开过。
// 🔴 旧子 Agent 的行**一个字不动** ⇒ 历史不被搅在一起；新子 Agent 的实时流挂在这张卡上。
agent::infra::ToolResult runAgentResume(const agent::infra::AgentContext& ctx,
                                         const agent::infra::ToolCall& tc) {
    json_mini::Value args;
    std::string err;
    if (!parseArgs(tc.arguments_json, &args, &err)) return failTool(err);
    std::vector<long long> targets;
    const std::string target_err = collectResumeTargets(ctx, args, &targets);
    if (!target_err.empty()) return failTool(target_err);
    const auto reqs = buildReopenRequests(args, targets);
    // 🔴 timeout_sec 必须生效（否则新子 Agent 无限等 ⇒ 工具永不返回）。
    const int timeout_sec = (int)intField(args, "timeout_sec", 0);
    const long long limit = outputLimit(ctx);
    // 🔴 tc.id 必须一路传到底：新子 Agent 的实时流靠它定位到**这张 agent_resume 卡**。
    const std::string parent_tool_call_id = tc.id;
    const auto outs = reopenSubAgents(ctx, reqs, timeout_sec, parent_tool_call_id);
    // 等新起的那些跑完（mode=all 等全部 / any 有一个完成就停）。
    std::vector<long long> new_ids;
    for (const auto& o : outs) {
        if (o.ok && o.new_subid > 0) new_ids.push_back(o.new_subid);
    }
    bool timed_out = false;
    if (!new_ids.empty()) {
        const bool wait_any = strField(args, "mode") == "any";
        const int wait_sec = timeout_sec > 0 ? timeout_sec : 300;
        waitSubAgents(ctx, new_ids, wait_any, wait_sec, &timed_out);
    }
    return okTool(buildResumeOutput(ctx, outs, timed_out, limit));
}

// 写类工具的定义(5 个:改状态)。
std::vector<agent::infra::ToolDef> buildWriteToolDefs() {
    std::vector<agent::infra::ToolDef> v;
    v.push_back({"agent_invoke",
                 "串行派一个子 Agent：串行调用一个子 Agent 并阻塞到它做完（一次只能派一个）。"
                 "参数:title(任务标题)、message(任务书,"
                 "子 Agent 能看到的唯一任务描述)、agent_id(用哪个 Agent 跑,必须是可作子 Agent 的角色)、"
                 "model_mid(可选,模型 mid)、timeout_sec(可选,超时秒数)。"
                 "返回 {ok:true,subid,status,result,result_summary,rounds,tool_calls}。",
                 R"({"type":"object","properties":{"title":{"type":"string"},"message":{"type":"string"},)"
                 R"("agent_id":{"type":"number"},"model_mid":{"type":"number"},"timeout_sec":{"type":"number"}},)"
                 R"("required":["title","message","agent_id"]})", "title", "message", true});
    v.push_back({"agent_spawn",
                 "并行一次派多个子 Agent：并行调用多个子 Agent，立即返回(≠完成)。"
                 "参数:tasks(数组,每项 {title,message,agent_id})、"
                 "model_mid(可选)、timeout_sec(可选)。"
                 "用正文协议(XML)调用时 tasks 仍是数组,写成 JSON 数组文本即可,例如"
                 "[{\"title\":\"写文档\",\"message\":\"...\",\"agent_id\":2}]。"
                 "返回 {ok:true,subids,started,rejected};拿结果要用 agent_wait。",
                 R"({"type":"object","properties":{"tasks":{"type":"array","items":{"type":"object",)"
                 R"("properties":{"title":{"type":"string"},"message":{"type":"string"},"agent_id":{"type":"number"}},)"
                 R"("required":["title","message","agent_id"]}},"model_mid":{"type":"number"},)"
                 R"("timeout_sec":{"type":"number"}},"required":["tasks"]})", "tasks[0].title", "", true});
    v.push_back({"agent_wait",
                 "取回子 Agent 的结果：等子 Agent 结束并把结果回喂给你(不论成功失败都回喂)。"
                 "参数:subids(可选,逗号分隔;"
                 "不传=等本会话全部在飞的)、mode(可选,all=等全部(默认)/any=有一个完成就停)、"
                 "timeout_sec(可选)。返回 {ok:true,results,pending,timeout,mode}。",
                 R"({"type":"object","properties":{"subids":{"type":"string"},"mode":{"type":"string"},)"
                 R"("timeout_sec":{"type":"number"}}})"});
    v.push_back({"agent_resume",
                 "重开失败/中断的子 Agent：重开**并行**派生的那些(agent_spawn 派生的)。"
                 "它不复活原来的 subid,而是**另起一个新的子 Agent**,把失败原因、已产出内容、"
                 "最近做过什么一起带过去接着做(旧子 Agent 的记录原样保留)。"
                 "参数:subids(可选,逗号分隔;不传=自动挑当前这条消息里可重开的)、"
                 "items(可选,数组,每项 {subid,instruction} 给单个目标单独的续跑要求)、"
                 "instruction(可选,全体通用的续跑要求)、"
                 "mode(可选,all=等全部跑完(默认)/any=有一个完成就停)、timeout_sec(可选)。"
                 "只有「当前这条消息里失败/中断、且没被重开过」的子 Agent 能重开;"
                 "已完成/还在跑的会被拒(rejected 里会说明原因)。"
                 "返回 {ok:true,subids(新起的),resumed_from(被重开的旧的),results,rejected,timeout}。",
                 R"({"type":"object","properties":{"subids":{"type":"string"},)"
                 R"("items":{"type":"array","items":{"type":"object","properties":{"subid":{"type":"number"},)"
                 R"("instruction":{"type":"string"}}}},"instruction":{"type":"string"},"mode":{"type":"string"},)"
                 R"("timeout_sec":{"type":"number"}}})",
                 "", "", true});
    v.push_back(cancelToolDef());
    return v;
}

// 读类工具的定义(6 个:只读)。
std::vector<agent::infra::ToolDef> buildReadToolDefs() {
    std::vector<agent::infra::ToolDef> v;
    v.push_back({"agent_list",
                 "查子 Agent 清单：列本会话(或指定会话)的子 Agent 清单。参数:conv_id(可选,默认当前会话)、"
                 "status(可选 all|running|done|failed|interrupted)、limit/offset(可选)。"
                 "返回 {ok:true,conv_id,count,agents:[{subid,title,status,result_chars,rounds,tool_calls,...}]}。",
                 R"({"type":"object","properties":{"conv_id":{"type":"number"},"status":{"type":"string"},)"
                 R"("limit":{"type":"number"},"offset":{"type":"number"}}})"});
    v.push_back({"agent_result",
                 "查子 Agent 的结果：取指定子 Agent 的结果(只读、不等待;还在跑就返回已落库的部分)。"
                 "参数:subids(必填,逗号分隔)、conv_id(可选,默认当前会话)。"
                 "返回 {ok:true,results:[{subid,status,result,result_summary}]}。",
                 R"({"type":"object","properties":{"subids":{"type":"string"},"conv_id":{"type":"number"}},)"
                 R"("required":["subids"]})"});
    v.push_back({"agent_history",
                 "查子 Agent 的历史：取子 Agent 的对话历史。参数:subid(必填)、stype(必填,0=轮次清单/1=指定轮明细)、"
                 "round_id(stype=1 时必填,全局行号)、conv_id(可选,默认当前会话)。"
                 "stype=0 返回 {ok:true,subid,round_count,rounds:[...]};"
                 "stype=1 返回 {ok:true,round_id,round_no,think,content,tool_calls:[...]}。",
                 R"({"type":"object","properties":{"subid":{"type":"number"},"stype":{"type":"number"},)"
                 R"("round_id":{"type":"number"},"conv_id":{"type":"number"}},)"
                 R"("required":["subid","stype"]})"});
    v.push_back({"conv_list",
                 "列会话。参数:limit/offset/keyword/project_id(均可选)。"
                 "返回 {ok:true,count,conversations:[{conv_id,title,message_count,lastupdate,status}]}。",
                 R"({"type":"object","properties":{"limit":{"type":"number"},"offset":{"type":"number"},)"
                 R"("keyword":{"type":"string"},"project_id":{"type":"number"}}})"});
    v.push_back({"conv_messages",
                 "取指定会话的消息列表。参数:conv_id(必填)、limit/offset(可选)。"
                 "返回 {ok:true,conv_id,messages:[{msg_id,message,result,...}]}。",
                 R"({"type":"object","properties":{"conv_id":{"type":"number"},"limit":{"type":"number"},)"
                 R"("offset":{"type":"number"}},"required":["conv_id"]})"});
    v.push_back({"conv_roundlist",
                 "取轮次列表。参数:msg_id(可选,取该消息的主会话轮次)、subid(可选,取该子 Agent 的全部轮次)、"
                 "conv_id(可选,默认当前会话)。"
                 "返回 {ok:true,rounds:[{round_id,round_no,subid,content_chars,tool_calls:[...],error}]}。",
                 R"({"type":"object","properties":{"msg_id":{"type":"number"},"subid":{"type":"number"},)"
                 R"("conv_id":{"type":"number"}}})"});
    return v;
}

// 11 个工具的定义(描述与参数 schema 是模型的使用说明)。
std::vector<agent::infra::ToolDef> buildToolDefs() {
    std::vector<agent::infra::ToolDef> v = buildWriteToolDefs();
    for (auto& t : buildReadToolDefs()) v.push_back(t);
    return v;
}

}  // namespace

std::vector<agent::infra::ToolDef> toolDefs() { return buildToolDefs(); }

void registerSubAgentTools() {
    const auto defs = buildToolDefs();
    auto& tools = agent::infra::Infra::instance().tools();
    for (const auto& t : defs) tools.registerExecutor(t.name, &run);
    for (const auto& t : defs) agent::infra::addBuiltinTool(t);
}

bool parseArgs(const std::string& arguments_json, json_mini::Value* out, std::string* err) {
    if (!out) return false;
    const std::string text = arguments_json.empty() ? std::string("{}") : arguments_json;
    try {
        json_mini::Value parsed = json_mini::parse(text);
        if (!parsed.isObject()) {
            if (err) *err = "工具入参必须是 JSON 对象";
            return false;
        }
        *out = std::move(parsed);
        return true;
    } catch (const std::exception& e) {
        if (err) *err = std::string("工具入参解析失败: ") + e.what();
        return false;
    }
}

std::vector<long long> parseSubIdList(const json_mini::Value& v, std::string* err) {
    std::vector<long long> out;
    if (v.type == json_mini::Value::Number) {
        out.push_back((long long)v.num);
        return out;
    }
    if (v.type == json_mini::Value::String) {
        std::string s = v.str;
        size_t pos = 0;
        while (pos <= s.size()) {
            const size_t comma = s.find(',', pos);
            const std::string part = s.substr(pos, comma == std::string::npos ? std::string::npos
                                                                             : comma - pos);
            if (!part.empty()) {
                const long long id = std::atoll(part.c_str());
                if (id > 0) out.push_back(id);
            }
            if (comma == std::string::npos) break;
            pos = comma + 1;
        }
        return out;
    }
    if (v.isArray()) {
        for (size_t i = 0; i < v.size(); ++i) {
            const json_mini::Value* item = v.at(i);
            if (!item) continue;
            if (item->type == json_mini::Value::Number) {
                if ((long long)item->num > 0) out.push_back((long long)item->num);
                continue;
            }
            if (item->type == json_mini::Value::String) {
                const long long id = std::atoll(item->str.c_str());
                if (id > 0) out.push_back(id);
            }
        }
        return out;
    }
    if (err) *err = "subids 必须是数字、逗号分隔字符串或数组";
    return out;
}

std::string truncateForLLM(const std::string& text, long long max_bytes) {
    const long long cap = max_bytes > 0 ? max_bytes : kDefaultOutputLimitBytes;
    if ((long long)text.size() <= cap) return text;
    const size_t limit = (size_t)cap;
    const size_t head = memoc::util::utf8Truncate(text, limit / 2).size();
    const std::string tail = memoc::util::utf8Tail(text, limit - limit / 2);
    return text.substr(0, head) + "\n…<已省略 " +
           std::to_string(text.size() - head - tail.size()) + " 字节（共 " +
           std::to_string(text.size()) + " 字节，保留头尾各一半）>…\n" + tail;
}

agent::infra::ToolResult run(const agent::infra::AgentContext& ctx,
                             const agent::infra::ToolCall& tc) {
    if (tc.name == "agent_invoke") return runAgentInvoke(ctx, tc);
    if (tc.name == "agent_spawn") return runAgentSpawn(ctx, tc);
    if (tc.name == "agent_wait") return runAgentWait(ctx, tc);
    if (tc.name == "agent_resume") return runAgentResume(ctx, tc);
    if (tc.name == "agent_cancel") return runAgentCancel(ctx, tc);
    if (tc.name == "agent_list") return query::runAgentList(ctx, tc);
    if (tc.name == "agent_result") return query::runAgentResult(ctx, tc);
    if (tc.name == "agent_history") return query::runAgentHistory(ctx, tc);
    if (tc.name == "conv_list") return query::runConvList(ctx, tc);
    if (tc.name == "conv_messages") return query::runConvMessages(ctx, tc);
    if (tc.name == "conv_roundlist") return query::runConvRoundlist(ctx, tc);
    agent::infra::ToolResult bad;
    bad.ok = false;
    bad.error = "unknown sub agent tool: " + tc.name;
    return bad;
}

}  // namespace agent::product::subagent
