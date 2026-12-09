// uipc_emit.cpp —— midware 端 uipc 事件 emit 工具层实现
// 真源 agent/uipc/ui_event_encode.h 已提供全部 encode* 函数,这里只做 stripEOL + FrameEmitFn 调用。
#include "uipc_emit.h"
#include "../../uipc/ui_event_encode.h"
#include "../../uipc/ui_event_wire.h"

#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>

namespace midware {
namespace {

std::mutex g_emitter_mu;
FrameEmitFn g_emitter;
// per-sid 发射器表：sid -> fn。多个会话并发跑时各自占一个槽位，互不抢通道。
std::unordered_map<std::string, FrameEmitFn> g_emitters;

// 走一次 FrameEmitFn (WS 通道 + CEF PostTask)。fn 未设置则本轮事件无处可发。
void emitJson(const std::string& sid, const std::string& ev_json_line) {
    FrameEmitFn fn;
    {
        std::lock_guard<std::mutex> lk(g_emitter_mu);
        auto it = g_emitters.find(sid);
        if (it != g_emitters.end()) fn = it->second;
        else fn = g_emitter;
    }
    if (fn) fn(sid, ev_json_line);
    else {
        // 降级路径:fn 未注入 ⇒ 本轮事件发不出去。
        // 上层调用方应保证 SetFrameEmitterFor 已在本轮开头调过。
    }
}

// 把 encode* 产出的"紧凑 JSON + '\n'"剥掉末尾换行,作为 ev_json 传给 FrameEmitFn。
std::string stripEolLocal(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    return s;
}

}  // namespace

void SetFrameEmitter(FrameEmitFn fn) {
    std::lock_guard<std::mutex> lk(g_emitter_mu);
    g_emitter = std::move(fn);
}

void SetFrameEmitterFor(const std::string& sid, FrameEmitFn fn) {
    std::lock_guard<std::mutex> lk(g_emitter_mu);
    if (fn) g_emitters[sid] = std::move(fn);
    else g_emitters.erase(sid);
}

void ClearFrameEmitterFor(const std::string& sid) {
    std::lock_guard<std::mutex> lk(g_emitter_mu);
    g_emitters.erase(sid);
}

void EmitContent(const std::string& sid, const std::string& text, int round_no, int idx,
                 double tps, bool last) {
    const std::string enc = agent::uipc::encodeContent(sid, round_no, idx, text,
                                                       /*reasoning=*/false, tps);
    const std::string ev_json = stripEolLocal(enc);
    // last 标记由前端按 e.last 字段自取;此处不额外加换行 (协议层语义)。
    (void)last;
    emitJson(sid, ev_json);
}

void EmitReasoning(const std::string& sid, const std::string& text, int round_no, int idx,
                   double tps, bool last) {
    const std::string enc = agent::uipc::encodeContent(sid, round_no, idx, text,
                                                       /*reasoning=*/true, tps);
    const std::string ev_json = stripEolLocal(enc);
    (void)last;
    emitJson(sid, ev_json);
}

void EmitRound(const std::string& sid, int round_no, int max_rounds,
               const std::string& phase, const std::string& usage) {
    const std::string enc = agent::uipc::encodeRound(sid, round_no, max_rounds, phase, usage);
    const std::string ev_json = stripEolLocal(enc);
    emitJson(sid, ev_json);
}

void EmitLog(const std::string& sid, const std::string& level, const std::string& text) {
    const std::string enc = agent::uipc::encodeLog(sid, level, text);
    const std::string ev_json = stripEolLocal(enc);
    emitJson(sid, ev_json);
}

// 工具事件发射：desc = 工具名（协议现状；摘要真源是 target，见 ui_event_wire.h 的 kFDesc）；
// err = 失败原因独立字段（成功时为空串）；其余字段按 ToolWire 一一对应。
// sid/action/target/params_json/output/ok/ms/round_no/step_id/delta/running/err：协议字段。
void EmitTool(const std::string& sid, const std::string& action, const std::string& target,
              const std::string& params_json, const std::string& output, bool ok,
              long long ms, int round_no, int step_id, const ToolDelta& delta, bool running,
              const std::string& err, const std::string& note, int sub_rounds,
              bool is_scheduler, const std::string& tag) {
    agent::uipc::ToolWire w;
    w.sid    = sid;
    w.round  = round_no;
    w.step_id = step_id;
    w.action = action;
    w.desc   = action;
    w.target = target;
    w.output = output;
    w.err    = err;
    w.note   = note;
    w.tag    = tag;
    w.sub_rounds = sub_rounds;
    w.is_scheduler = is_scheduler;
    w.ok     = ok;
    w.running = running;
    w.ms     = ms;
    w.dl     = delta.dl;
    w.db     = delta.db;
    w.al     = delta.al;
    w.rm     = delta.rm;
    if (!params_json.empty()) w.params.push_back(params_json);
    const std::string enc = agent::uipc::encodeTool(w);
    const std::string ev_json = stripEolLocal(enc);
    emitJson(sid, ev_json);
}

void EmitReq(const std::string& sid, const std::string& model) {
    const std::string enc = agent::uipc::encodeReq(sid, /*round=*/0, /*url=*/"", model);
    const std::string ev_json = stripEolLocal(enc);
    emitJson(sid, ev_json);
}

void EmitFinish(const std::string& sid, bool ok, const std::string& summary,
                const std::string& err, int exit_code) {
    const std::string enc = agent::uipc::encodeFinish(sid, ok, summary, err, exit_code);
    const std::string ev_json = stripEolLocal(enc);
    emitJson(sid, ev_json);
}

void EmitIdle(const std::string& sid) {
    const std::string enc = agent::uipc::encodeIdle(sid);
    const std::string ev_json = stripEolLocal(enc);
    emitJson(sid, ev_json);
}

void EmitError(const std::string& sid, const std::string& msg) {
    const std::string enc = agent::uipc::encodeError(sid, msg);
    const std::string ev_json = stripEolLocal(enc);
    emitJson(sid, ev_json);
}

void EmitProgress(const std::string& sid, const std::string& label, int cur, int total) {
    const std::string enc = agent::uipc::encodeProgress(sid, label, cur, total);
    const std::string ev_json = stripEolLocal(enc);
    emitJson(sid, ev_json);
}

void EmitMode(const std::string& sid, const std::string& mode_name) {
    const std::string enc = agent::uipc::encodeMode(sid, mode_name);
    const std::string ev_json = stripEolLocal(enc);
    emitJson(sid, ev_json);
}

void EmitAttention(const std::string& sid, const std::string& kind, bool sound) {
    const std::string enc = agent::uipc::encodeAttention(sid, kind, sound);
    const std::string ev_json = stripEolLocal(enc);
    emitJson(sid, ev_json);
}

void EmitCompress(const std::string& sid, const std::string& state, const std::string& label) {
    const std::string enc = agent::uipc::encodeCompress(sid, state, label);
    const std::string ev_json = stripEolLocal(enc);
    emitJson(sid, ev_json);
}

void EmitSessionMeta(const std::string& sid, const std::string& title, int msgs, long long upd) {
    const std::string enc = agent::uipc::encodeSessionMeta(sid, title, msgs, upd);
    const std::string ev_json = stripEolLocal(enc);
    emitJson(sid, ev_json);
}

void EmitTaskSteps(const std::string& sid, const std::string& raw) {
    const std::string enc = agent::uipc::encodeTaskSteps(sid, raw);
    const std::string ev_json = stripEolLocal(enc);
    emitJson(sid, ev_json);
}

void EmitDiff(const std::string& sid, int round_no, int step_id, const std::string& file,
              bool truncated, const std::vector<agent::uipc::DiffHunkWire>& hunks) {
    // 没算出逐行内容就不发（协议约定：不发空 hunks）—— 前端据此退回「只报增删行数」。
    if (file.empty() || hunks.empty()) return;
    const std::string enc = agent::uipc::encodeDiff(sid, round_no, step_id, file, truncated, hunks);
    const std::string ev_json = stripEolLocal(enc);
    emitJson(sid, ev_json);
}

void EmitSubAgent(const agent::uipc::SubAgentWire& w) {
    const std::string enc = agent::uipc::encodeSubAgent(w);
    const std::string ev_json = stripEolLocal(enc);
    emitJson(w.sid, ev_json);
}

}  // namespace midware