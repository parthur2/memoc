// ui_event_parse.h —— 一行 JSON 事件 → ParsedEvent
// 任何层级形状不符都只取默认值，绝不 throw（未知事件 / 未知字段必须容忍）。
#pragma once

#include "ui_event_wire.h"

namespace agent::uipc {

namespace detail {

// 字符串字段：会话 / 正文 / 工具 / 路径 / 权限闸 / diff。
inline void fillStrings(ParsedEvent& e, const json_mini::Value& v) {
    e.sid           = sOf(v, kFSid);
    e.text          = sOf(v, kFText);
    e.action        = sOf(v, kFAction);
    e.output        = sOf(v, kFOut);
    e.tool_err      = sOf(v, kFToolErr);
    e.model         = sOf(v, kFModel);
    e.url           = sOf(v, kFUrl);
    e.summary       = sOf(v, kFSummary);
    e.resultsummary = sOf(v, kFResultSummary);
    e.desc          = sOf(v, kFDesc);
    e.tasksteps     = sOf(v, kFTaskSteps);
    e.target        = sOf(v, kFTarget);
    e.log_dir       = sOf(v, kFLogDir);
    e.session_db    = sOf(v, kFSessionDb);
    e.phase         = sOf(v, kFPhase);
    e.level         = sOf(v, kFLevel);
    e.perm_id       = sOf(v, kFPermId);
    e.perm_tool     = sOf(v, kFTool);
    e.perm_preview  = sOf(v, kFPreview);
    e.perm_choice   = sOf(v, kFChoice);
    e.file          = sOf(v, kFFile);
    e.progress_label = sOf(v, kFLabel);
    e.mode           = sOf(v, kFModeName);
    e.meta_title     = sOf(v, kFTitle);
    e.att_kind       = sOf(v, kFKind);
}

// 数值与布尔字段：轮次 / 序号 / 速率 / 增量 / 各项开关。
inline void fillNumbers(ParsedEvent& e, const json_mini::Value& v) {
    e.perm_default = bOf(v, kFDef, false);
    e.truncated    = bOf(v, kFTrunc, false);
    e.running      = bOf(v, kFRun, false);
    e.att_sound    = bOf(v, kFSound, false);
    e.progress_cur   = (int)nOf(v, kFCur);
    e.progress_total = (int)nOf(v, kFTotal);
    e.meta_msgs      = (int)nOf(v, kFMsgs);
    e.meta_upd       = (long long)nOf(v, kFUpd);
    e.proto          = (int)nOf(v, kFProto);
    e.r              = (int)nOf(v, kFRound);
    e.i              = (int)nOf(v, kFIndex);
    e.max            = (int)nOf(v, kFMax);
    e.ms             = (long long)nOf(v, kFMs);
    e.db             = (long long)nOf(v, kFDb);
    e.dl             = (int)nOf(v, kFDl);
    e.al             = (int)nOf(v, kFAl);
    e.rm             = (int)nOf(v, kFRm);
    e.tps            = nOf(v, kFTps);
    e.ok             = bOf(v, kFOk, true);
    e.exit_code      = (int)nOf(v, kFExit);
}

// diff 事件的变更块：hunks[{os,ns,l:[{k,o,n,t}]}]，任何一层形状不符 ⇒ 该层跳过。
inline void fillHunks(ParsedEvent& e, const json_mini::Value& v) {
    const json_mini::Value* hs = v.get(kFHunks);
    if (!hs || !hs->isArray()) return;
    for (const auto& hv : hs->arr) {
        if (!hv.isObject()) continue;
        DiffHunkWire h;
        h.os = (int)nOf(hv, kFHunkOs);
        h.ns = (int)nOf(hv, kFHunkNs);
        const json_mini::Value* lv = hv.get(kFHunkL);
        if (lv && lv->isArray()) {
            for (const auto& dv : lv->arr) {
                if (!dv.isObject()) continue;
                DiffLineWire d;
                const std::string k = sOf(dv, kFDlKind);
                d.k = k.empty() ? ' ' : k[0];
                d.o = (int)nOf(dv, kFDlOld);
                d.n = (int)nOf(dv, kFDlNew);
                d.t = sOf(dv, kFDlText);
                h.l.push_back(std::move(d));
            }
        }
        e.hunks.push_back(std::move(h));
    }
}

// 两个数组字段：工具参数 / diff 变更块。
inline void fillArrays(ParsedEvent& e, const json_mini::Value& v) {
    if (const json_mini::Value* p = v.get(kFParams)) {
        if (p->isArray())
            for (size_t k = 0; k < p->arr.size(); ++k) e.params.push_back(p->arr[k].asString());
    }
    fillHunks(e, v);
}

}  // namespace detail

// 解析一行事件；返回 e.t 为空 = 解析失败 / 不是对象 / 没有事件名，调用方直接跳过。
inline ParsedEvent parseEvent(std::string_view line_sv) {
    ParsedEvent e;
    std::string s(line_sv);
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n')) s.pop_back();
    if (s.empty()) return e;
    json_mini::Value v;
    try {
        v = json_mini::parse(s);
    } catch (...) {
        return e;
    }
    if (!v.isObject()) return e;
    e.t = detail::sOf(v, kFT);
    if (e.t.empty()) return e;
    for (const auto& kv : v.obj) e.keys.push_back(kv.first);
    detail::fillStrings(e, v);
    detail::fillNumbers(e, v);
    detail::fillArrays(e, v);
    return e;
}

}  // namespace agent::uipc
