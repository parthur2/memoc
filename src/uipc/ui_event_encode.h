// ui_event_encode.h —— 事件的发射侧编码器（与既有 stdout 行格式逐字兼容）
// 每个 encodeXxx 产出一行紧凑 JSON + '\n'；行尾换行是管道口径，投递前由发射侧剥掉。
#pragma once

#include "ui_event_wire.h"

namespace agent::uipc {

// ---------- 编码（发射侧用；与既有 stdout 格式逐字兼容）----------
inline std::string encodeContent(std::string_view sid, int round, int idx,
                                 std::string_view text, bool reasoning = false,
                                 double tps = 0) {
    json_mini::Value ev = detail::obj();
    ev.obj[kFT]      = detail::str(reasoning ? kEvReasoning : kEvContent);
    ev.obj[kFSid]    = detail::str(sid);
    ev.obj[kFRound]  = detail::num(round);
    ev.obj[kFIndex]  = detail::num(idx);
    ev.obj[kFText]   = detail::str(text);
    if (tps > 0) ev.obj[kFTps] = detail::num(tps);
    return detail::line(std::move(ev));
}

inline std::string encodeReq(std::string_view sid, int round,
                             std::string_view url, std::string_view model) {
    json_mini::Value ev = detail::obj();
    ev.obj[kFT]      = detail::str(kEvReq);
    ev.obj[kFSid]    = detail::str(sid);
    ev.obj[kFRound]  = detail::num(round);
    ev.obj[kFUrl]    = detail::str(url);
    ev.obj[kFModel]  = detail::str(model);
    return detail::line(std::move(ev));
}

inline std::string encodeTool(const ToolWire& w) {
    json_mini::Value ev = detail::obj();
    ev.obj[kFT]      = detail::str(kEvTool);
    ev.obj[kFSid]    = detail::str(w.sid);
    ev.obj[kFRound]  = detail::num(w.round);
    ev.obj[kFIndex]  = detail::num(w.step_id);
    ev.obj[kFAction] = detail::str(w.action);
    ev.obj[kFDesc]   = detail::str(w.desc);
    ev.obj[kFTarget] = detail::str(w.target);
    ev.obj[kFOk]     = json_mini::Value::makeBool(w.ok);
    ev.obj[kFOut]    = detail::str(w.output);
    // 失败原因独立字段（成功时为空串也写 —— 前端按「有值即显示」判定，不靠字段是否存在）。
    ev.obj[kFToolErr] = detail::str(w.err);
    ev.obj[kFMs]     = detail::num((double)w.ms);
    ev.obj[kFDl]     = detail::num(w.dl);
    ev.obj[kFDb]     = detail::num((double)w.db);
    ev.obj[kFAl]     = detail::num(w.al);
    ev.obj[kFRm]     = detail::num(w.rm);
    ev.obj[kFRun]    = json_mini::Value::makeBool(w.running);
    if (!w.note.empty()) ev.obj[kFNote] = detail::str(w.note);
    if (w.sub_rounds > 0) ev.obj[kFSubRounds] = detail::num(w.sub_rounds);
    // 🔴 去重标签：有值才带（老事件没有 ⇒ 前端按旧口径处理，不编标签）。
    if (!w.tag.empty()) ev.obj[kFTag] = detail::str(w.tag);
    // 本工具会不会派生子 Agent（工具自己声明）⇒ 前端据此决定画不画子 Agent 区、藏不藏入参。
    ev.obj[kFSched] = json_mini::Value::makeBool(w.is_scheduler);
    json_mini::Value ps = json_mini::Value::makeArray();
    for (const auto& p : w.params) ps.arr.push_back(detail::str(p));
    ev.obj[kFParams] = std::move(ps);
    return detail::line(std::move(ev));
}

// subagent：子 Agent 的实时事件（走**父会话**通道，父 sid 是路由依据）。
// 🔴 父轮号/步号（parent_round/step_id）用来把这条事件定位到**那张调度工具卡**。
inline std::string encodeSubAgent(const SubAgentWire& w) {
    json_mini::Value ev = detail::obj();
    ev.obj[kFT]        = detail::str(kEvSubAgent);
    ev.obj[kFSid]      = detail::str(w.sid);
    ev.obj[kFSubId]    = detail::num((double)w.subid);
    ev.obj[kFSubRound] = detail::num(w.sub_round);
    ev.obj[kFSubKind]  = detail::str(w.kind);
    ev.obj[kFRound]    = detail::num(w.parent_round);
    ev.obj[kFIndex]    = detail::num(w.step_id);
    ev.obj[kFText]     = detail::str(w.text);
    ev.obj[kFAction]   = detail::str(w.action);
    ev.obj[kFTarget]   = detail::str(w.target);
    ev.obj[kFOut]      = detail::str(w.output);
    ev.obj[kFToolErr]  = detail::str(w.err);
    ev.obj[kFOk]       = json_mini::Value::makeBool(w.ok);
    ev.obj[kFMs]       = detail::num((double)w.ms);
    ev.obj[kFState]    = detail::str(w.status);
    if (w.tokens > 0) ev.obj[kFSubTokens] = detail::num((double)w.tokens);
    if (w.tps > 0) ev.obj[kFSubTps] = detail::num(w.tps);
    return detail::line(std::move(ev));
}

// log 事件：带级别。level 是**发射侧的真值**（IPlannerObserver::onLogLine 的 level 参数），
// 空串 = 未分级。
inline std::string encodeLog(std::string_view sid, std::string_view level, std::string_view text) {
    json_mini::Value ev = detail::obj();
    ev.obj[kFT]     = detail::str(kEvLog);
    ev.obj[kFSid]   = detail::str(sid);
    ev.obj[kFLevel] = detail::str(level);
    ev.obj[kFText]  = detail::str(text);
    return detail::line(std::move(ev));
}

// 不带级别的重载：level 传空串。
inline std::string encodeLog(std::string_view sid, std::string_view text) {
    return encodeLog(sid, std::string_view(), text);
}

inline std::string encodeFinish(std::string_view sid, bool ok, std::string_view summary,
                                std::string_view resultsummary, int exit_code) {
    json_mini::Value ev = detail::obj();
    ev.obj[kFT]            = detail::str(kEvFinish);
    ev.obj[kFSid]          = detail::str(sid);
    ev.obj[kFOk]           = json_mini::Value::makeBool(ok);
    ev.obj[kFSummary]      = detail::str(summary);
    ev.obj[kFResultSummary]= detail::str(resultsummary);
    ev.obj[kFExit]         = detail::num(exit_code);
    return detail::line(std::move(ev));
}

inline std::string encodeUser(std::string_view sid, std::string_view text) {
    json_mini::Value ev = detail::obj();
    ev.obj[kFT]    = detail::str(kEvUser);
    ev.obj[kFSid]  = detail::str(sid);
    ev.obj[kFText] = detail::str(text);
    return detail::line(std::move(ev));
}

inline std::string encodeRound(std::string_view sid, int round, int max_rounds,
                               std::string_view phase, std::string_view usage = {}) {
                                   // round 事件（轮开始 / 轮结束）。
                                   // usage = 本轮 token 用量明细 JSON 原文（**只在轮结束时有值**；空 = 不带该字段）。
                                   //   为什么放事件里而不是让前端回查库：轮结束那一刻 usage 刚落库，回查有竞态；
                                   //   事件随 RoundEnd 一起到 ⇒ 前端当轮就能显示上下文占用。
    json_mini::Value ev = detail::obj();
    ev.obj[kFT]     = detail::str(kEvRound);
    ev.obj[kFSid]   = detail::str(sid);
    ev.obj[kFRound] = detail::num(round);
    ev.obj[kFMax]   = detail::num(max_rounds);
    ev.obj[kFPhase] = detail::str(phase);
    if (!usage.empty()) ev.obj[kFUsage] = detail::str(usage);
    return detail::line(std::move(ev));
}

inline std::string encodeIdle(std::string_view sid) {
    json_mini::Value ev = detail::obj();
    ev.obj[kFT]   = detail::str(kEvIdle);
    ev.obj[kFSid] = detail::str(sid);
    return detail::line(std::move(ev));
}

inline std::string encodeResultSummary(std::string_view sid, std::string_view summary) {
    // result_summary 事件：一轮 run 的最终结果摘要。
    // midware 在 done 收口(EmitFinish 之前)调一次,把本轮 result summary 单独推一次,
    // 取代旧 PlannerSink::onRoundDone 的 result summary 收口行为。
    // 当前 midware 端 resultSummary 字段为占位(后续接入),空串也照常发(允许)。
    json_mini::Value ev = detail::obj();
    ev.obj[kFT]             = detail::str(kEvResultSummary);
    ev.obj[kFSid]           = detail::str(sid);
    ev.obj[kFResultSummary] = detail::str(summary);
    return detail::line(std::move(ev));
}

inline std::string encodePaths(std::string_view sid, std::string_view log_dir,
                               std::string_view session_db) {
    json_mini::Value ev = detail::obj();
    ev.obj[kFT]        = detail::str(kEvPaths);
    ev.obj[kFSid]      = detail::str(sid);
    ev.obj[kFLogDir]   = detail::str(log_dir);
    ev.obj[kFSessionDb]= detail::str(session_db);
    return detail::line(std::move(ev));
}

inline std::string encodeError(std::string_view sid, std::string_view text) {
    json_mini::Value ev = detail::obj();
    ev.obj[kFT]    = detail::str(kEvError);
    ev.obj[kFSid]  = detail::str(sid);
    ev.obj[kFText] = detail::str(text);
    return detail::line(std::move(ev));
}

// tasksteps 事件：本轮 LLM 输出的最新一份 `<section tp=tasksteps>` 原文。
inline std::string encodeTaskSteps(std::string_view sid, std::string_view raw) {
    json_mini::Value ev = detail::obj();
    ev.obj[kFT]         = detail::str(kEvTaskSteps);
    ev.obj[kFSid]       = detail::str(sid);
    ev.obj[kFTaskSteps] = detail::str(raw);
    return detail::line(std::move(ev));
}

// perm_req：工具执行前请求授权，子进程发完本条后阻塞等父进程的 perm_resp（走 ui_cmd.h 的命令通道）。
// perm_id 为请求 id（单会话内自增，应答按它配对）；step_id 为步骤序号；tool 为待授权工具名；
// preview 为「将要发生什么」的单行摘要（已截断）；default_allow 为无人应答时默认选择，当前恒传 false。
inline std::string encodePermReq(std::string_view sid, std::string_view perm_id, int step_id,
                                 std::string_view tool, std::string_view preview,
                                 bool default_allow) {
    json_mini::Value ev = detail::obj();
    ev.obj[kFT]       = detail::str(kEvPermReq);
    ev.obj[kFSid]     = detail::str(sid);
    ev.obj[kFPermId]  = detail::str(perm_id);
    ev.obj[kFIndex]   = detail::num(step_id);
    ev.obj[kFTool]    = detail::str(tool);
    ev.obj[kFPreview] = detail::str(preview);
    ev.obj[kFDef]     = json_mini::Value::makeBool(default_allow);
    return detail::line(std::move(ev));
}

// diff：一次工具调用产生的逐行变更，与 tool 事件并行发（tool 负责哪一步、成败、± 增量，本条负责逐行内容）。
// 只有真算出逐行内容才发；没算出来就不发，不发空 hunks。
inline std::string encodeDiff(std::string_view sid, int round, int step_id, std::string_view file,
                              bool truncated, const std::vector<DiffHunkWire>& hunks) {
    json_mini::Value ev = detail::obj();
    ev.obj[kFT]     = detail::str(kEvDiff);
    ev.obj[kFSid]   = detail::str(sid);
    ev.obj[kFRound] = detail::num(round);
    ev.obj[kFIndex] = detail::num(step_id);
    ev.obj[kFFile]  = detail::str(file);
    ev.obj[kFTrunc] = json_mini::Value::makeBool(truncated);
    json_mini::Value hs = json_mini::Value::makeArray();
    for (const auto& h : hunks) {
        json_mini::Value hv = detail::obj();
        hv.obj[kFHunkOs] = detail::num(h.os);
        hv.obj[kFHunkNs] = detail::num(h.ns);
        json_mini::Value ls = json_mini::Value::makeArray();
        for (const auto& d : h.l) {
            json_mini::Value dv = detail::obj();
            dv.obj[kFDlKind] = detail::str(std::string(1, d.k));
            dv.obj[kFDlOld]  = detail::num(d.o);
            dv.obj[kFDlNew]  = detail::num(d.n);
            dv.obj[kFDlText] = detail::str(d.t);
            ls.arr.push_back(std::move(dv));
        }
        hv.obj[kFHunkL] = std::move(ls);
        hs.arr.push_back(std::move(hv));
    }
    ev.obj[kFHunks] = std::move(hs);
    return detail::line(std::move(ev));
}

// ---------- progress / mode / session_meta / attention / schema ----------

// progress：长任务进度（编译 / 下载 / 批处理）。total = 0 表示不确定进度（不知道分母，
// 消费方按「不确定」渲染，不许拿 cur/total 除）。cur 为已完成量；label 为正在做什么。
inline std::string encodeProgress(std::string_view sid, std::string_view label, int cur, int total) {
    json_mini::Value ev = detail::obj();
    ev.obj[kFT]     = detail::str(kEvProgress);
    ev.obj[kFSid]   = detail::str(sid);
    ev.obj[kFLabel] = detail::str(label);
    ev.obj[kFCur]   = detail::num(cur);
    ev.obj[kFTotal] = detail::num(total);
    return detail::line(std::move(ev));
}

// mode：当前模式变更（Build / Plan / Debug / Refactor / Test）。
// 空串 = 回到「无模式」（普通对话），消费方按缺省渲染，不要显示成 "unknown"。
inline std::string encodeMode(std::string_view sid, std::string_view mode_name) {
    json_mini::Value ev = detail::obj();
    ev.obj[kFT]       = detail::str(kEvMode);
    ev.obj[kFSid]     = detail::str(sid);
    ev.obj[kFModeName]= detail::str(mode_name);
    return detail::line(std::move(ev));
}

// session_meta：会话元信息（/sessions 与面板要显示的列）。
// 只在**元信息真的变了**时发（标题落库后 / 消息数变化），不要每轮无条件发。
inline std::string encodeSessionMeta(std::string_view sid, std::string_view title,
                                     int msgs, long long updated_epoch_sec) {
    json_mini::Value ev = detail::obj();
    ev.obj[kFT]     = detail::str(kEvSessionMeta);
    ev.obj[kFSid]   = detail::str(sid);
    ev.obj[kFTitle] = detail::str(title);
    ev.obj[kFMsgs]  = detail::num(msgs);
    ev.obj[kFUpd]   = detail::num((double)updated_epoch_sec);
    return detail::line(std::move(ev));
}

// attention：需要提醒用户（kind = done | question | error）。sound = 是否响铃 / 发系统通知。
// 与 error 事件的区别：error 是**子进程级故障**（异常退出前最后一条）；attention 是**正常流程**
// 里的「该看我了」（一轮跑完、LLM 在问用户、某步失败）—— 它不改变会话状态，只驱动提示。
inline std::string encodeAttention(std::string_view sid, std::string_view kind, bool sound) {
    json_mini::Value ev = detail::obj();
    ev.obj[kFT]    = detail::str(kEvAttention);
    ev.obj[kFSid]  = detail::str(sid);
    ev.obj[kFKind] = detail::str(kind);
    ev.obj[kFSound]= json_mini::Value::makeBool(sound);
    return detail::line(std::move(ev));
}

// compress：内部机制（上下文压缩）的进行中状态。state = start | end；label = 界面文案。
// 与 progress 的区别：progress 是「长任务进度百分比」，compress 是「某个内部机制正在跑」的一对开关，
//   前端拿它显示「正在压缩上下文..」的居中提示。
inline std::string encodeCompress(std::string_view sid, std::string_view state, std::string_view label) {
    json_mini::Value ev = detail::obj();
    ev.obj[kFT]     = detail::str(kEvCompress);
    ev.obj[kFSid]   = detail::str(sid);
    ev.obj[kFState] = detail::str(state);
    ev.obj[kFLabel] = detail::str(label);
    return detail::line(std::move(ev));
}

// schema：协议版本。子进程**启动后第一件事**就发一条，父进程据此决定是否降级渲染。
// 不带 sid（版本是进程级的，不属于任何一个会话）。
inline std::string encodeSchema(int proto = kProtoVersion) {
    json_mini::Value ev = detail::obj();
    ev.obj[kFT]     = detail::str(kEvSchema);
    ev.obj[kFProto] = detail::num(proto);
    return detail::line(std::move(ev));
}

}  // namespace agent::uipc
