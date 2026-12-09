// project_bridge_msgdetail.cpp —— 日志页「点一条消息 → 该消息的方框区 + 轮次详情」聚合回包。
#include "project_bridge_internal.h"
#include "project_bridge_subagent.h"
#include "../_util/subagent_link.h"
#include "../_util/tool_meta.h"

#include "storage/model/entity/round.h"
#include "storage/model/entity/session.h"
#include "storage/model/entity/tool_call.h"
#include "storage/product/bridge/facade/storage.h"

#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace midware {

using agent::storage::model::entity::RoundRow;
using agent::storage::model::entity::SubAgentRow;
using agent::storage::model::entity::ToolCallRow;

namespace {

// 一个轮次 → 回包对象（方框字段 + 详情字段；owner = main | agent）。
// 参数：r = 轮次行；owner = 归属；toolRows = 该轮工具调用行；defs = 工具定义表。返回：回包对象。
Value boxRoundValue(const RoundRow& r, const std::string& owner,
                    const std::vector<ToolCallRow>& toolRows, const ToolDefMap& defs) {
    long long failed = 0;
    std::vector<Value> toolVals;
    for (const auto& t : toolRows) {
        if (t.status == "error") ++failed;
        toolVals.push_back(buildToolValue(t, defs));
    }
    const bool hasErr = !r.error.empty();
    Value o = obj();
    o.obj["round_no"] = num(roundNoOf(r));
    o.obj["subid"] = num(r.subid);
    o.obj["owner"] = str(owner);
    // 🔴 行类型：0 = 普通轮；1 = 压缩标签行（前端据此画**灰色方框**，与普通轮的绿方框区分）。
    o.obj["rtype"] = num(r.rtype);
    o.obj["usage_tokens"] = num(r.usage_tokens);
    o.obj["alert"] = boolean(hasErr || failed > 0);
    o.obj["alert_count"] = num((long long)(hasErr ? 1 : 0) + failed);
    o.obj["error"] = str(r.error);
    o.obj["systemmsg"] = str(r.systemmsg);
    o.obj["usermsg"] = str(r.usermsg);
    // 🔴 压缩标签行（rtype=1）的**压缩后上下文**（普通轮为空串）⇒ 点压缩方框能看「压成了什么」。
    o.obj["compressed_ctx"] = str(r.compressed_ctx);
    o.obj["think"] = str(r.think);
    o.obj["content"] = str(r.content);
    o.obj["usage"] = str(r.usage);
    o.obj["tools"] = arrOf(toolVals);
    return o;
}

// 会话工具调用 → 按轮号分组（只取主会话 subid=0 且属于该消息的行）。
// 参数：calls = 会话全部工具调用；msg_id = 目标消息。返回：轮号 → 工具调用行。
std::map<long long, std::vector<ToolCallRow>> mainToolsByRound(
        const std::vector<ToolCallRow>& calls, long long msg_id) {
    std::map<long long, std::vector<ToolCallRow>> out;
    for (const auto& t : calls) {
        if (t.subid != 0 || t.msg_id != msg_id) continue;
        out[t.roundid].push_back(t);
    }
    return out;
}

// 消息的**主会话轮次** → 方框 + 详情回包（第二排的前半段）。
// 参数：store = 存储门面；pid/conv_id = 项目与会话；msg_id = 目标消息；
//       calls = 会话全部工具调用；defs = 工具定义表。返回：轮次回包数组。
std::vector<Value> mainRoundValues(agent::storage::Storage& store, long long pid, long long conv_id,
                                    long long msg_id, const std::vector<ToolCallRow>& calls,
                                    const ToolDefMap& defs) {
    std::string e;
    auto rounds = store.rounds(pid).listByMessageIds(pid, {msg_id}, &e);
    auto byRound = mainToolsByRound(calls, msg_id);
    std::vector<Value> out;
    for (const auto& r : rounds) {
        auto it = byRound.find(roundNoOf(r));
        const std::vector<ToolCallRow> none;
        out.push_back(boxRoundValue(r, "main", it == byRound.end() ? none : it->second, defs));
    }
    return out;
}

// 该消息的子 Agent：优先按 subagentlist.msg_id 直接归属；老数据（msg_id=0）回退到「父调度调用所属消息」。
// 参数：store = 存储门面；pid/conv_id = 项目与会话；msg_id = 目标消息；calls = 会话全部工具调用；defs = 工具定义表。
// 返回：归属本消息的子 Agent 行。
std::vector<SubAgentRow> ownedAgents(agent::storage::Storage& store, long long pid, long long conv_id,
                                      long long msg_id, const std::vector<ToolCallRow>& calls,
                                      const ToolDefMap& defs) {
    std::string e;
    auto subs = store.subagents(pid).listBy(pid, conv_id, &e);
    std::vector<SubAgentRow> out;
    for (const auto& s : subs) {
        if (s.msg_id == msg_id) { out.push_back(s); continue; }
        if (s.msg_id != 0) continue;
        const ParentLink p = parentCallOf(calls, defs, s.subid);
        if (p.found && p.msg_id == msg_id) out.push_back(s);
    }
    return out;
}

// 子 Agent → 方框 + 详情回包（补序号 / 归属消息 / token 合计 / 逐轮方框字段与告警条数）。
// 参数：store = 存储门面；pid/conv_id = 项目与会话；seq = 消息内序号（1 起）；
//       calls = 会话全部工具调用；defs = 工具定义表；row = 子 Agent 行。返回：回包对象。
Value agentBoxValue(agent::storage::Storage& store, long long pid, long long conv_id, long long seq,
                    const std::vector<ToolCallRow>& calls, const ToolDefMap& defs,
                    const SubAgentRow& row) {
    Value v = buildSubAgentValue(store, pid, conv_id, row.subid, calls, defs, row);
    v.obj["seq"] = num(seq);
    v.obj["msg_id"] = num(row.msg_id);
    long long total = 0;
    long long alerts = 0;
    auto& rounds = v.obj["rounds"];
    if (rounds.type == Value::Arr) {
        for (auto& r : rounds.arr) {
            const Value* tok = r.get("usage_tokens");
            if (tok) total += (long long)tok->asNumber();
            long long failed = 0;
            const Value* ts = r.get("tools");
            if (ts && ts->type == Value::Arr) {
                for (const auto& t : ts->arr) {
                    const Value* st = t.get("status");
                    if (st && st->str == "error") ++failed;
                }
            }
            const Value* err = r.get("error");
            const bool hasErr = err && !err->str.empty();
            r.obj["subid"] = num(row.subid);
            r.obj["owner"] = str("agent");
            r.obj["alert"] = boolean(hasErr || failed > 0);
            r.obj["alert_count"] = num((long long)(hasErr ? 1 : 0) + failed);
            alerts += (long long)(hasErr ? 1 : 0) + failed;
        }
    }
    // 子 Agent 自身的失败状态 / 失败原因也算一条告警（与 agentHasAlert 同口径）。
    const bool ownBad = row.runstatus == 3 || row.runstatus == 4 || !row.errormsg.empty();
    if (ownBad) ++alerts;
    v.obj["alert_count"] = num(alerts);
    v.obj["usage_tokens"] = num(total);
    return v;
}

// 主方框的 token：消息自带 usage_tokens（= 主 + 子，唯一口径）；没有则用主会话轮次合计。
// 参数：msg = 消息行；rounds = 主会话轮次。返回：token 合计。
long long mainBoxTokens(const midware::SessionTreeMessage& msg,
                        const std::vector<RoundRow>& rounds) {
    long long roundSum = 0;
    for (const auto& r : rounds) roundSum += r.usage_tokens;
    return msg.usage_tokens > 0 ? msg.usage_tokens : roundSum;
}

// 主会话各轮的 token 合计。
// 参数：rounds = 主会话轮次。返回：token 合计。
long long mainRoundTokens(const std::vector<RoundRow>& rounds) {
    long long sum = 0;
    for (const auto& r : rounds) sum += r.usage_tokens;
    return sum;
}

// 轮次回包数组 → 告警条数合计（逐轮 alert_count 求和）。
// 参数：roundVals = 轮次回包数组。返回：告警条数合计。
long long sumAlerts(const std::vector<Value>& roundVals) {
    long long n = 0;
    for (const auto& r : roundVals) {
        const Value* c = r.get("alert_count");
        if (c) n += (long long)c->asNumber();
    }
    return n;
}

// 子 Agent 的 token 合计与失败沉没合计（主方框拆分 + 「烧了多少才失败」）。
struct SubTokenTotals {
    long long sub = 0;     // 子 Agent token 合计
    long long failed = 0;  // 失败/中断子 Agent 烧掉的 token 合计
};

// 子 Agent 回包数组 → token 合计与失败沉没合计。
// 参数：agentVals = 子 Agent 回包数组。返回：合计。
SubTokenTotals subTokenTotals(const std::vector<Value>& agentVals) {
    SubTokenTotals t;
    for (const auto& v : agentVals) {
        const Value* tk = v.get("usage_tokens");
        if (tk) t.sub += (long long)tk->asNumber();
        const Value* c = v.get("cost");
        if (c) {
            const Value* ct = c->get("usage_tokens");
            if (ct) t.failed += (long long)ct->asNumber();
        }
    }
    return t;
}

// 消息 → 主方框回包（token = 主会话各轮 + 子 Agent；告警条数由调用方汇总）。
// 参数：msg = 消息行；rounds = 主会话轮次；alerts = 告警条数合计；subTokens = 子 Agent token 合计；
//       failedTokens = 失败子 Agent 烧掉的 token 合计。返回：主方框对象。
Value messageBoxValue(const SessionTreeMessage& msg, const std::vector<RoundRow>& rounds,
                      long long alerts, long long subTokens, long long failedTokens) {
    Value mv = obj();
    mv.obj["msg_id"] = num(msg.message_id);
    mv.obj["title"] = str(msg.message);
    mv.obj["summary"] = str(msg.summary);
    mv.obj["runstatus"] = num(msg.runstatus);
    const long long mainTokens = mainRoundTokens(rounds);
    mv.obj["usage_main"] = num(mainTokens);
    mv.obj["usage_sub"] = num(subTokens);
    mv.obj["failed_tokens"] = num(failedTokens);
    mv.obj["usage_tokens"] = num(std::max(mainBoxTokens(msg, rounds), mainTokens + subTokens));
    mv.obj["createtime"] = num(msg.createtime);
    mv.obj["alert"] = boolean(alerts > 0);
    mv.obj["alert_count"] = num(alerts);
    return mv;
}

}  // namespace

// load_session_msgdetail { project_id, conversation_id, message_id }
// → { project_id, conversation_id, message_id, message, rounds[], agents[] }；判定全在后端算好。
// 🔴 失败回包**必须带定位 ID**（用户 2026-11-01 要求）：只回一句「该消息不存在」时排查的人不知道是哪条。
std::string cmdLoadSessionMsgDetail(const Value& a, int reqId) {
    const long long pid = getLL(a, "project_id");
    const std::string cid = getStr(a, "conversation_id");
    const long long msg_id = getLL(a, "message_id");
    ErrorIds ids;
    ids.project_id = pid;
    ids.conversation_id = cid;
    ids.msg_id = msg_id;
    ids.module = "load_session_msgdetail";
    if (pid < 0 || cid.empty() || msg_id <= 0)
        return errResWithIds("load_session_msgdetail: 缺 project_id / conversation_id / message_id",
                              reqId, std::string(), ids);
    auto& store = agent::storage::Storage::instance();
    agent::storage::model::entity::ConversationRow conv;
    std::string e;
    if (!store.sessions(pid).findByConversation(pid, cid, &conv, &e))
        return errResWithIds(e.empty() ? "该 conversation_id 在本项目下不存在" : e,
                              reqId, "not_found", ids);
    midware::SessionTreeMessage msg;
    std::string me;
    // 消息本体走存储读模型（与同目录的 project_bridge_subagent.cpp 同一套接缝：直接用 storage 门面）。
    if (!agent::storage::Storage::instance().models().tree_read().listMessage(pid, cid, msg_id, &msg, &me))
        return errResWithIds(me.empty() ? "该消息在本会话下不存在" : me, reqId, "not_found", ids);

    const ToolDefMap defs = builtinToolDefs();
    auto calls = store.toolcalls(pid).listBy(pid, conv.conv_id, &e);
    auto mainRounds = store.rounds(pid).listByMessageIds(pid, {msg_id}, &e);
    auto subs = ownedAgents(store, pid, conv.conv_id, msg_id, calls, defs);

    std::vector<Value> agentVals;
    long long seq = 0;
    for (const auto& s : subs)
        agentVals.push_back(agentBoxValue(store, pid, conv.conv_id, ++seq, calls, defs, s));

    std::vector<Value> roundVals = mainRoundValues(store, pid, conv.conv_id, msg_id, calls, defs);
    const long long mainAlerts = sumAlerts(roundVals);
    const SubTokenTotals totals = subTokenTotals(agentVals);
    Value mv = messageBoxValue(msg, mainRounds, mainAlerts, totals.sub, totals.failed);

    Value o = obj();
    o.obj["project_id"] = num(pid);
    o.obj["conversation_id"] = str(cid);
    o.obj["message_id"] = num(msg_id);
    o.obj["message"] = mv;
    o.obj["rounds"] = arrOf(roundVals);
    o.obj["agents"] = arrOf(agentVals);
    return okRes(std::move(o), reqId);
}

}  // namespace midware
