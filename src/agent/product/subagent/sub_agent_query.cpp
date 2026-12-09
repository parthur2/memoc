// product/subagent/sub_agent_query.cpp —— 子 Agent 调度工具的读类实现(6 个)
// 读类工具只查库不改状态:子 Agent 清单 / 结果 / 历史 + 会话 / 消息 / 轮次。
#include "product/subagent/sub_agent_query.h"

#include "product/subagent/sub_agent_history.h"
#include "product/subagent/sub_agent_resume.h"
#include "product/subagent/sub_agent_runner.h"
#include "product/subagent/sub_agent_tools.h"
#include "product/subagent/sub_agent_tracker.h"
#include "product/subagent/sub_agent_types.h"

#include "storage/product/bridge/facade/storage.h"
#include "support/text_util.h"

#include <algorithm>

namespace agent::product::subagent::query {

namespace {

// 一轮的工具调用数(整轮 JSON 数组的元素个数)。
long long countCalls(const agent::storage::model::entity::RoundRow& row) {
    return (long long)parseToolCalls(row.toolcalls).size();
}

// 轮次清单里的工具名(按出现顺序)。
json_mini::Value toolNameList(const agent::storage::model::entity::RoundRow& row) {
    json_mini::Value arr = json_mini::Value::makeArray();
    for (const auto& tc : parseToolCalls(row.toolcalls)) {
        arr.arr.push_back(json_mini::Value::makeString(tc.name));
    }
    return arr;
}

// 轮次里的工具调用明细(name/input/output/ok/duration_ms)。
json_mini::Value toolCallDetail(const agent::storage::model::entity::RoundRow& row) {
    json_mini::Value arr = json_mini::Value::makeArray();
    for (const auto& tc : parseToolCalls(row.toolcalls)) {
        json_mini::Value o = json_mini::Value::makeObject();
        o.obj["name"] = json_mini::Value::makeString(tc.name);
        o.obj["input"] = json_mini::Value::makeString(tc.arguments_json);
        o.obj["output"] = json_mini::Value::makeString(tc.result);
        o.obj["ok"] = json_mini::Value::makeBool(tc.ok);
        o.obj["duration_ms"] = json_mini::Value::makeNumber((double)tc.duration_ms);
        arr.arr.push_back(std::move(o));
    }
    return arr;
}

// 子 Agent 行的清单项(状态/字数/轮数/工具数/改动文件 + 派生方式/重开血缘)。
// 参数：pid = 项目 id；conv_id = 会话；row = 子 Agent 行；kinds = 老数据的派生方式反推表。
json_mini::Value agentListItem(long long pid, long long conv_id,
                                const agent::storage::model::entity::SubAgentRow& row,
                                const std::map<long long, int>& kinds) {
    json_mini::Value o = json_mini::Value::makeObject();
    o.obj["subid"] = json_mini::Value::makeNumber((double)row.subid);
    o.obj["title"] = json_mini::Value::makeString(row.title);
    o.obj["status"] = json_mini::Value::makeString(runStatusText(row.runstatus));
    o.obj["result_chars"] = json_mini::Value::makeNumber((double)memoc::util::utf8CharCount(row.result));
    o.obj["result_nonspace_chars"] =
        json_mini::Value::makeNumber((double)memoc::util::utf8NonSpaceCharCount(row.result));
    o.obj["result_summary_chars"] =
        json_mini::Value::makeNumber((double)memoc::util::utf8CharCount(row.result_summary));
    std::string e;
    const auto rounds = agent::storage::Storage::instance().rounds(pid).listBySub(pid, conv_id,
                                                                                  row.subid, &e);
    long long calls = 0;
    for (const auto& r : rounds) calls += countCalls(r);
    o.obj["rounds"] = json_mini::Value::makeNumber((double)rounds.size());
    o.obj["tool_calls"] = json_mini::Value::makeNumber((double)calls);
    json_mini::Value files = json_mini::Value::makeArray();
    for (const auto& f : changedFilePaths(row.file_changes)) {
        files.arr.push_back(json_mini::Value::makeString(f));
    }
    o.obj["files_changed"] = std::move(files);
    o.obj["createtime"] = json_mini::Value::makeNumber((double)row.createtime);
    o.obj["lastupdate"] = json_mini::Value::makeNumber((double)row.lastupdate);
    // 派生方式：列值优先；老数据列值为 0 ⇒ 按父调度工具的出参反推。
    const int kind = effectiveLaunchKind(
        row.launch_kind, kinds.count(row.subid) ? kinds.at(row.subid) : kLaunchUnknown);
    o.obj["launch_kind"] = json_mini::Value::makeString(launchKindText(kind));
    // 重开血缘：它有没有被重开过 + 被重开成了哪个新子 Agent。
    const auto resumed = agent::storage::Storage::instance().subagents(pid).listResumedFrom(
        pid, conv_id, row.subid, &e);
    o.obj["resumed"] = json_mini::Value::makeBool(!resumed.empty());
    o.obj["resumed_into"] =
        json_mini::Value::makeNumber((double)(resumed.empty() ? 0 : resumed.front().subid));
    // 现在能不能重开：「在它自己那条消息之内」恒成立 ⇒ 这一条不参与判定。
    const int depth = resumeDepthOf(pid, row, &e);
    const auto adm = judgeResume(row, kind, depth, !resumed.empty(), row.msg_id,
                                  subAgentConfig().resume_max_depth);
    o.obj["resumable"] = json_mini::Value::makeBool(adm.allowed);
    return o;
}

// 取会话下的子 Agent 行(可按状态过滤)。
std::vector<agent::storage::model::entity::SubAgentRow> listRows(long long pid, long long conv_id,
                                                                  const std::string& status) {
    std::string e;
    auto rows = agent::storage::Storage::instance().subagents(pid).listBy(pid, conv_id, &e);
    if (status.empty() || status == "all") return rows;
    std::vector<agent::storage::model::entity::SubAgentRow> out;
    for (const auto& row : rows) {
        if (runStatusText(row.runstatus) == status) out.push_back(row);
    }
    return out;
}

}  // namespace

agent::infra::ToolResult runAgentList(const agent::infra::AgentContext& ctx,
                                       const agent::infra::ToolCall& tc) {
    json_mini::Value args;
    std::string err;
    if (!parseArgs(tc.arguments_json, &args, &err)) return failTool(err);
    const long long conv_id = intField(args, "conv_id", ctx.conversation_id);
    const std::string status = strField(args, "status");
    const long long limit = intField(args, "limit", 0);
    const long long offset = intField(args, "offset", 0);
    auto rows = listRows(ctx.project_id, conv_id, status);
    const auto kinds = reverseLaunchKindMap(ctx.project_id, conv_id);
    json_mini::Value agents = json_mini::Value::makeArray();
    for (size_t i = 0; i < rows.size(); ++i) {
        if (offset > 0 && (long long)i < offset) continue;
        if (limit > 0 && (long long)agents.arr.size() >= limit) break;
        agents.arr.push_back(agentListItem(ctx.project_id, conv_id, rows[i], kinds));
    }
    json_mini::Value o = json_mini::Value::makeObject();
    o.obj["ok"] = json_mini::Value::makeBool(true);
    o.obj["conv_id"] = json_mini::Value::makeNumber((double)conv_id);
    o.obj["count"] = json_mini::Value::makeNumber((double)agents.arr.size());
    o.obj["agents"] = std::move(agents);
    return okTool(o);
}

agent::infra::ToolResult runAgentResult(const agent::infra::AgentContext& ctx,
                                         const agent::infra::ToolCall& tc) {
    json_mini::Value args;
    std::string err;
    if (!parseArgs(tc.arguments_json, &args, &err)) return failTool(err);
    const json_mini::Value* ids = args.get("subids");
    if (!ids) return failTool("agent_result 需要 subids");
    const std::vector<long long> targets = parseSubIdList(*ids, &err);
    if (!err.empty()) return failTool(err);
    if (targets.empty()) return failTool("agent_result 的 subids 为空");
    const long long conv_id = intField(args, "conv_id", ctx.conversation_id);
    const long long limit = outputLimit(ctx);
    json_mini::Value results = json_mini::Value::makeArray();
    for (long long id : targets) {
        json_mini::Value item = json_mini::Value::makeObject();
        item.obj["subid"] = json_mini::Value::makeNumber((double)id);
        agent::storage::model::entity::SubAgentRow row;
        std::string e;
        if (!loadSubAgentRow(ctx.project_id, id, &row, &e)) {
            item.obj["status"] = json_mini::Value::makeString("unknown");
            item.obj["error"] = json_mini::Value::makeString(e.empty() ? "子 Agent 不存在" : e);
            results.arr.push_back(std::move(item));
            continue;
        }
        // 🔴 会话作用域：subid 是**项目内**自增 ⇒ 别的会话的子 Agent 与本会话的 subid 会撞号。
        //    显式查了 conv_id 就必须按它过滤，否则会拿到别的会话的子 Agent 结果。
        if (conv_id > 0 && row.conv_id != conv_id) {
            item.obj["status"] = json_mini::Value::makeString("unknown");
            item.obj["error"] = json_mini::Value::makeString(
                "subid=" + std::to_string(id) + " 不属于会话 conv_id=" + std::to_string(conv_id));
            results.arr.push_back(std::move(item));
            continue;
        }
        item.obj["status"] = json_mini::Value::makeString(runStatusText(row.runstatus));
        if (!row.result.empty()) {
            item.obj["result"] = json_mini::Value::makeString(truncateForLLM(row.result, limit));
        }
        if (!row.result_summary.empty()) {
            item.obj["result_summary"] =
                json_mini::Value::makeString(truncateForLLM(row.result_summary, limit));
        }
        results.arr.push_back(std::move(item));
    }
    json_mini::Value o = json_mini::Value::makeObject();
    o.obj["ok"] = json_mini::Value::makeBool(true);
    o.obj["conv_id"] = json_mini::Value::makeNumber((double)conv_id);
    o.obj["results"] = std::move(results);
    return okTool(o);
}

agent::infra::ToolResult runAgentHistory(const agent::infra::AgentContext& ctx,
                                          const agent::infra::ToolCall& tc) {
    json_mini::Value args;
    std::string err;
    if (!parseArgs(tc.arguments_json, &args, &err)) return failTool(err);
    const long long subid = intField(args, "subid", 0);
    const long long stype = intField(args, "stype", 0);
    const long long round_id = intField(args, "round_id", 0);
    const long long conv_id = intField(args, "conv_id", ctx.conversation_id);
    if (subid <= 0) return failTool("agent_history 需要 subid");
    json_mini::Value o = json_mini::Value::makeObject();
    o.obj["ok"] = json_mini::Value::makeBool(true);
    o.obj["subid"] = json_mini::Value::makeNumber((double)subid);
    std::string e;
    auto& rounds = agent::storage::Storage::instance().rounds(ctx.project_id);
    if (stype == 1) {
        agent::storage::model::entity::RoundRow row;
        if (round_id <= 0) return failTool("agent_history stype=1 需要 round_id");
        if (!rounds.getByRowId(ctx.project_id, conv_id, subid, round_id, &row, &e)) {
            return failTool(e.empty() ? "轮次不存在" : e);
        }
        o.obj["round_id"] = json_mini::Value::makeNumber((double)row.round_id);
        o.obj["round_no"] = json_mini::Value::makeNumber((double)row.round_no);
        o.obj["think"] = json_mini::Value::makeString(truncateForLLM(row.think, outputLimit(ctx)));
        o.obj["content"] = json_mini::Value::makeString(truncateForLLM(row.content, outputLimit(ctx)));
        o.obj["tool_calls"] = toolCallDetail(row);
        return okTool(o);
    }
    const auto list = rounds.listBySub(ctx.project_id, conv_id, subid, &e);
    json_mini::Value arr = json_mini::Value::makeArray();
    for (const auto& row : list) {
        json_mini::Value item = json_mini::Value::makeObject();
        item.obj["round_id"] = json_mini::Value::makeNumber((double)row.round_id);
        item.obj["round_no"] = json_mini::Value::makeNumber((double)row.round_no);
        item.obj["content_chars"] =
            json_mini::Value::makeNumber((double)memoc::util::utf8CharCount(row.content));
        item.obj["think_chars"] =
            json_mini::Value::makeNumber((double)memoc::util::utf8CharCount(row.think));
        item.obj["tool_call_count"] = json_mini::Value::makeNumber((double)countCalls(row));
        item.obj["tool_calls"] = toolNameList(row);
        item.obj["createtime"] = json_mini::Value::makeNumber((double)row.createtime);
        arr.arr.push_back(std::move(item));
    }
    o.obj["round_count"] = json_mini::Value::makeNumber((double)arr.arr.size());
    o.obj["rounds"] = std::move(arr);
    return okTool(o);
}

agent::infra::ToolResult runConvList(const agent::infra::AgentContext& ctx,
                                     const agent::infra::ToolCall& tc) {
    json_mini::Value args;
    std::string err;
    if (!parseArgs(tc.arguments_json, &args, &err)) return failTool(err);
    const long long limit = intField(args, "limit", 0);
    const long long offset = intField(args, "offset", 0);
    const std::string keyword = strField(args, "keyword");
    const long long pid = intField(args, "project_id", ctx.project_id);
    std::string e;
    const auto rows = agent::storage::Storage::instance().sessions(pid).listSessions(pid, &e);
    json_mini::Value arr = json_mini::Value::makeArray();
    for (const auto& row : rows) {
        if (!keyword.empty() && row.title.find(keyword) == std::string::npos) continue;
        if (offset > 0 && (long long)arr.arr.size() < offset) continue;
        if (limit > 0 && (long long)arr.arr.size() >= limit) break;
        json_mini::Value item = json_mini::Value::makeObject();
        item.obj["conv_id"] = json_mini::Value::makeNumber((double)row.conv_id);
        item.obj["title"] = json_mini::Value::makeString(row.title);
        item.obj["message_count"] = json_mini::Value::makeNumber(
            (double)agent::storage::Storage::instance().messages(pid).countMessages(pid, row.conv_id));
        item.obj["lastupdate"] = json_mini::Value::makeNumber((double)row.lastupdate);
        item.obj["status"] = json_mini::Value::makeNumber((double)row.status);
        arr.arr.push_back(std::move(item));
    }
    json_mini::Value o = json_mini::Value::makeObject();
    o.obj["ok"] = json_mini::Value::makeBool(true);
    o.obj["count"] = json_mini::Value::makeNumber((double)arr.arr.size());
    o.obj["conversations"] = std::move(arr);
    return okTool(o);
}

agent::infra::ToolResult runConvMessages(const agent::infra::AgentContext& ctx,
                                          const agent::infra::ToolCall& tc) {
    json_mini::Value args;
    std::string err;
    if (!parseArgs(tc.arguments_json, &args, &err)) return failTool(err);
    const long long conv_id = intField(args, "conv_id", 0);
    if (conv_id <= 0) return failTool("conv_messages 需要 conv_id");
    const long long limit = intField(args, "limit", 0);
    const long long offset = intField(args, "offset", 0);
    std::string e;
    bool has_more = false;
    // 宽视图：多查 result_summary / tasksteps / usage_tokens / runstatus 四列。
    const auto rows = agent::storage::Storage::instance().messages(ctx.project_id).listPageWide(
        ctx.project_id, conv_id, 0, (int)(limit > 0 ? limit : 200), true, &has_more, &e);
    json_mini::Value arr = json_mini::Value::makeArray();
    long long msg_id = -1;
    json_mini::Value item = json_mini::Value::makeObject();
    for (const auto& row : rows) {
        if (row.message_row_id != msg_id) {
            if (msg_id >= 0) arr.arr.push_back(item);
            item = json_mini::Value::makeObject();
            item.obj["msg_id"] = json_mini::Value::makeNumber((double)row.message_row_id);
            item.obj["message"] = json_mini::Value::makeString("");
            item.obj["result"] = json_mini::Value::makeString("");
            item.obj["result_summary"] = json_mini::Value::makeString(row.result_summary);
            item.obj["tasksteps"] = json_mini::Value::makeString(row.tasksteps);
            item.obj["runstatus"] = json_mini::Value::makeNumber(row.runstatus);
            item.obj["usage_tokens"] = json_mini::Value::makeNumber((double)row.usage_tokens);
            item.obj["createtime"] = json_mini::Value::makeNumber((double)row.created_at);
            msg_id = row.message_row_id;
        }
        if (row.role == "user") {
            item.obj["message"] = json_mini::Value::makeString(truncateForLLM(row.content, outputLimit(ctx)));
        } else {
            item.obj["result"] = json_mini::Value::makeString(truncateForLLM(row.content, outputLimit(ctx)));
            if (row.runstatus > 0) item.obj["runstatus"] = json_mini::Value::makeNumber(row.runstatus);
        }
    }
    if (msg_id >= 0) arr.arr.push_back(item);
    json_mini::Value o = json_mini::Value::makeObject();
    o.obj["ok"] = json_mini::Value::makeBool(true);
    o.obj["conv_id"] = json_mini::Value::makeNumber((double)conv_id);
    o.obj["messages"] = std::move(arr);
    return okTool(o);
}

agent::infra::ToolResult runConvRoundlist(const agent::infra::AgentContext& ctx,
                                           const agent::infra::ToolCall& tc) {
    json_mini::Value args;
    std::string err;
    if (!parseArgs(tc.arguments_json, &args, &err)) return failTool(err);
    const long long msg_id = intField(args, "msg_id", 0);
    const long long subid = intField(args, "subid", 0);
    const long long conv_id = intField(args, "conv_id", ctx.conversation_id);
    std::string e;
    auto& rounds = agent::storage::Storage::instance().rounds(ctx.project_id);
    std::vector<agent::storage::model::entity::RoundRow> list;
    if (subid > 0) {
        list = rounds.listBySub(ctx.project_id, conv_id, subid, &e);
    } else if (msg_id > 0) {
        list = rounds.listByMessageIds(ctx.project_id, {msg_id}, &e);
    } else {
        list = rounds.listBySub(ctx.project_id, conv_id, 0, &e);
    }
    json_mini::Value arr = json_mini::Value::makeArray();
    for (const auto& row : list) {
        if (subid <= 0 && row.subid != 0) continue;
        json_mini::Value item = json_mini::Value::makeObject();
        item.obj["round_id"] = json_mini::Value::makeNumber((double)row.round_id);
        item.obj["round_no"] = json_mini::Value::makeNumber((double)row.round_no);
        item.obj["subid"] = json_mini::Value::makeNumber((double)row.subid);
        item.obj["content_chars"] =
            json_mini::Value::makeNumber((double)memoc::util::utf8CharCount(row.content));
        item.obj["think_chars"] =
            json_mini::Value::makeNumber((double)memoc::util::utf8CharCount(row.think));
        item.obj["tool_call_count"] = json_mini::Value::makeNumber((double)countCalls(row));
        item.obj["tool_calls"] = toolCallDetail(row);
        item.obj["error"] = json_mini::Value::makeString(row.error);
        arr.arr.push_back(std::move(item));
    }
    json_mini::Value o = json_mini::Value::makeObject();
    o.obj["ok"] = json_mini::Value::makeBool(true);
    o.obj["rounds"] = std::move(arr);
    return okTool(o);
}

}  // namespace agent::product::subagent::query
