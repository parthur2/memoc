// product/subagent/sub_agent_resume.cpp —— 「失败/中断的并行子 Agent 重开」的准入与上下文取材。
#include "product/subagent/sub_agent_resume.h"

#include "product/subagent/sub_agent_history.h"
#include "storage/product/bridge/facade/storage.h"
#include "support/fail_cost.h"
#include "support/json_mini.h"
#include "support/text_util.h"

#include <algorithm>

namespace agent::product::subagent {
namespace {

// 一行文本按上限截断（超长加省略标记）。
std::string clip(const std::string& s, long long max_chars) {
    if (max_chars <= 0) return std::string();
    const long long n = static_cast<long long>(memoc::util::utf8CharCount(s));
    if (n <= max_chars) return s;
    return memoc::util::utf8Truncate(s, static_cast<std::size_t>(max_chars));
}

// 工具出参 JSON → 它派生的子 Agent id 列表（顶层 subid / subids）。
std::vector<long long> subIdsInOutput(const std::string& output) {
    std::vector<long long> ids;
    if (output.empty()) return ids;
    json_mini::Value v;
    try {
        v = json_mini::parse(output);
    } catch (...) {
        return ids;
    }
    if (!v.isObject()) return ids;
    if (const json_mini::Value* one = v.get("subid")) {
        if (one->type == json_mini::Value::Number) ids.push_back(static_cast<long long>(one->num));
    }
    if (const json_mini::Value* many = v.get("subids")) {
        if (many->type == json_mini::Value::Arr) {
            for (const auto& e : many->arr) {
                if (e.type == json_mini::Value::Number) ids.push_back(static_cast<long long>(e.num));
            }
        }
    }
    return ids;
}

}  // namespace

std::map<long long, int> reverseLaunchKindMap(long long pid, long long conv_id) {
    std::map<long long, int> out;
    if (conv_id <= 0) return out;
    std::string e;
    const auto calls = agent::storage::Storage::instance().toolcalls(pid).listByMain(pid, conv_id, &e);
    for (const auto& c : calls) {
        if (c.tool_name != "agent_invoke" && c.tool_name != "agent_spawn") continue;
        const int kind = c.tool_name == "agent_spawn" ? kLaunchParallel : kLaunchSerial;
        for (long long id : subIdsInOutput(c.output)) {
            // 🔴 同一个 subid 只会被**一个**父调用派生 ⇒ 正常不会冲突；
            //    万一同时出现在两类出参里 ⇒ 取并行（agent_spawn 的出参是数组，认得出多个）。
            auto it = out.find(id);
            if (it == out.end() || kind == kLaunchParallel) out[id] = kind;
        }
    }
    return out;
}

ResumeAdmission judgeResume(const agent::storage::model::entity::SubAgentRow& row, int launch_kind,
                             int depth, bool already_resumed, long long cur_msg_id, int max_depth) {
    ResumeAdmission a;
    a.depth = depth;
    // ① 已完成 ⇒ 有结果了，不该重开（判「完成」看 runstatus，不看 result 是否非空：
    //    失败的子 Agent 也可能有部分产出，那是要**带进新上下文**的，不是排除理由）。
    if (row.runstatus == kSubAgentDone) {
        a.reason = "已完成（runstatus=done），有结果了，不该重开";
        return a;
    }
    if (row.runstatus == kSubAgentRunning) {
        a.reason = "还在跑（runstatus=running），要等它请用 agent_wait";
        return a;
    }
    if (row.runstatus == kSubAgentCreated) {
        a.reason = "还没起来（runstatus=created），直接重新 agent_spawn 一个更快的";
        return a;
    }
    // ② 只认并行派生的：串行（agent_invoke）是阻塞调用，失败当场就回喂给父 Agent，不需要重开。
    if (launch_kind != kLaunchParallel) {
        a.reason = "不是并行 spawn 出来的（只有 agent_spawn 派生的才需要重开）";
        return a;
    }
    // ③ 必须在当前这条消息之内（跨消息重开会把别的消息的上下文搅进来）。
    if (cur_msg_id > 0 && row.msg_id != cur_msg_id) {
        a.reason = "不在当前这条消息里（msg_id=" + std::to_string(row.msg_id) +
                   " ≠ 当前 " + std::to_string(cur_msg_id) + "）";
        return a;
    }
    // ④ 不能对同一个子 Agent 重开第二次。
    if (already_resumed) {
        a.reason = "已经被重开过了（同一个子 Agent 只重开一次）";
        return a;
    }
    // ⑤ 重开链深度上限（默认 1 ⇒ 只有原始 spawn 出来的能被重开）。
    if (depth >= max_depth) {
        a.reason = "重开链深度已达上限（" + std::to_string(depth) + "/" +
                   std::to_string(max_depth) + "）";
        return a;
    }
    a.allowed = true;
    return a;
}

int resumeDepthOf(long long pid, const agent::storage::model::entity::SubAgentRow& row,
                  std::string* err) {
    if (row.resumed_from <= 0) return 0;
    agent::storage::model::entity::SubAgentRow parent;
    std::string e;
    if (!agent::storage::Storage::instance().subagents(pid).get(pid, row.resumed_from, &parent, &e)) {
        if (err) *err = e.empty() ? ("重开来源子 Agent 不存在: subid=" + std::to_string(row.resumed_from)) : e;
        return 1;
    }
    return 1 + resumeDepthOf(pid, parent, err);
}

bool alreadyResumed(long long pid, long long conv_id, long long subid) {
    std::string e;
    const auto rows = agent::storage::Storage::instance().subagents(pid).listResumedFrom(
        pid, conv_id, subid, &e);
    return !rows.empty();
}

std::string failureContext(long long pid, const agent::storage::model::entity::SubAgentRow& row,
                           int max_rounds) {
    const int rounds_take = max_rounds > 0 ? max_rounds : kResumeContextRounds;
    std::string out;
    // ① 失败原因（errormsg 尾部带结构化成本段 ⇒ 用 humanText 取人话部分）。
    const std::string reason = memoc::util::failcost::humanText(row.errormsg);
    out += "【上一轮尝试失败】\n";
    out += "失败/中断原因：" + (reason.empty() ? std::string("（未记录）") : reason) + "\n";
    // ② 已产出的部分成果（失败前写下的东西，别让它白费）。
    if (!row.result.empty()) {
        out += "已产出的部分内容（可复用，不必重做）：\n" + clip(row.result, 1200) + "\n";
    }
    // ③ 它自报的步骤清单（跑到哪一步了）。
    if (!row.tasksteps.empty()) {
        out += "它自报的步骤清单：\n" + clip(row.tasksteps, 1200) + "\n";
    }
    // ④ 最近几轮调过哪些工具 —— 只取尾部几轮，避免把上下文撑爆。
    const auto rounds = agent::storage::Storage::instance().rounds(pid).listBySub(
        pid, row.conv_id, row.subid, nullptr);
    const size_t from = rounds.size() > static_cast<size_t>(rounds_take)
                            ? rounds.size() - static_cast<size_t>(rounds_take) : 0;
    if (from < rounds.size()) {
        out += "最近几轮做过什么（工具调用）：\n";
        for (size_t i = from; i < rounds.size(); ++i) {
            const auto& r = rounds[i];
            const auto calls = parseToolCalls(r.toolcalls);
            if (calls.empty()) continue;
            std::string line = "  第" + std::to_string(r.round_no) + "轮：";
            for (size_t c = 0; c < calls.size(); ++c) {
                if (c) line += "、";
                line += calls[c].name;
            }
            out += line + "\n";
        }
    }
    return clip(out, kResumeContextChars);
}

}  // namespace agent::product::subagent
