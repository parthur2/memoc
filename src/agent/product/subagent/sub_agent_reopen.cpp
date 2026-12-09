// product/subagent/sub_agent_reopen.cpp —— 「重开」失败/中断的并行子 Agent（另起新的，不复活原 subid）。
#include "product/subagent/sub_agent_reopen.h"

#include "product/subagent/sub_agent_resume.h"
#include "product/subagent/sub_agent_runner.h"
#include "storage/product/bridge/facade/storage.h"

namespace agent::product::subagent {
namespace {

// 旧子 Agent → 新子 Agent 的任务书：原任务书 + 失败上下文 + 本轮续跑要求。
std::string buildReopenMessage(const agent::storage::model::entity::SubAgentRow& row,
                                const std::string& failure_ctx, const std::string& instruction) {
    std::string msg = row.message;
    if (!failure_ctx.empty()) {
        msg += "\n\n---\n" + failure_ctx;
    }
    if (!instruction.empty()) {
        msg += "\n\n【本轮续跑要求】\n" + instruction;
    }
    return msg;
}

}  // namespace

std::vector<long long> reopenableSubAgents(const agent::infra::AgentContext& parent_ctx,
                                           std::string* err) {
    std::vector<long long> out;
    if (parent_ctx.message_id <= 0) {
        if (err) *err = "当前没有正在处理的消息";
        return out;
    }
    const int max_depth = subAgentConfig().resume_max_depth;
    std::string e;
    const auto rows = agent::storage::Storage::instance().subagents(parent_ctx.project_id).listByMsg(
        parent_ctx.project_id, parent_ctx.conversation_id, parent_ctx.message_id, &e);
    const auto kinds = reverseLaunchKindMap(parent_ctx.project_id, parent_ctx.conversation_id);
    for (const auto& row : rows) {
        const int kind = effectiveLaunchKind(row.launch_kind, kinds.count(row.subid)
                                                        ? kinds.at(row.subid) : kLaunchUnknown);
        const int depth = resumeDepthOf(parent_ctx.project_id, row, &e);
        const bool used = alreadyResumed(parent_ctx.project_id, row.conv_id, row.subid);
        const auto adm = judgeResume(row, kind, depth, used, parent_ctx.message_id, max_depth);
        if (adm.allowed) out.push_back(row.subid);
    }
    return out;
}

std::vector<ReopenOutcome> reopenSubAgents(const agent::infra::AgentContext& parent_ctx,
                                            const std::vector<ReopenRequest>& reqs, int timeout_sec,
                                            const std::string& parent_tool_call_id) {
    std::vector<ReopenOutcome> outs(reqs.size());
    const int max_depth = subAgentConfig().resume_max_depth;
    const auto kinds = reverseLaunchKindMap(parent_ctx.project_id, parent_ctx.conversation_id);
    for (size_t i = 0; i < reqs.size(); ++i) {
        const auto& req = reqs[i];
        ReopenOutcome& o = outs[i];
        o.from_subid = req.from_subid;
        agent::storage::model::entity::SubAgentRow row;
        std::string e;
        if (!loadSubAgentRow(parent_ctx.project_id, req.from_subid, &row, &e)) {
            o.error = e.empty() ? ("子 Agent 不存在: subid=" + std::to_string(req.from_subid)) : e;
            continue;
        }
        // 准入：状态 / 派生方式 / 当前消息 / 没被重开过 / 重开链深度。
        const int kind = effectiveLaunchKind(row.launch_kind, kinds.count(row.subid)
                                                        ? kinds.at(row.subid) : kLaunchUnknown);
        const int depth = resumeDepthOf(parent_ctx.project_id, row, &e);
        const bool used = alreadyResumed(parent_ctx.project_id, row.conv_id, row.subid);
        const auto adm = judgeResume(row, kind, depth, used, parent_ctx.message_id, max_depth);
        if (!adm.allowed) {
            o.error = adm.reason;
            continue;
        }
        // 另起一个新的子 Agent：旧行一个字不动，历史不被搅在一起。
        SubAgentSpec spec;
        spec.title = row.title.empty() ? std::string("重开的子 Agent") : row.title + "（重开）";
        spec.message = buildReopenMessage(row, failureContext(parent_ctx.project_id, row, 0),
                                           req.instruction);
        spec.agent_id = row.agent_id;
        spec.model_mid = row.modelid;
        spec.timeout_sec = timeout_sec;
        spec.parent_tool_call_id = parent_tool_call_id;
        spec.launch_kind = kLaunchParallel;
        spec.resumed_from = row.subid;
        long long new_id = 0;
        std::string se;
        if (!spawnSubAgent(parent_ctx, spec, &new_id, &se)) {
            o.error = se.empty() ? "重开失败：起不了新的子 Agent" : se;
            continue;
        }
        o.new_subid = new_id;
        o.ok = true;
    }
    return outs;
}

}  // namespace agent::product::subagent
