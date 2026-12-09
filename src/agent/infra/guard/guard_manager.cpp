// infra/guard/guard_manager.cpp —— GuardManager 实现
// 🔴 循环检测（文本逐轮一致 / 文本段重复 / 工具连续循环 / 工具组循环 / 工具连续失败）
//    由 detail::AgentGuard 实现；本文件负责**按会话分槽** + 阈值判定 + 状态重置。
#include "infra/guard/guard_manager.h"

#include "infra/guard/agent_guard_impl.h"

#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace agent::infra {

namespace {

// ctx.guard（registry 的 agent.guard.*）→ 检测器配置。
// 🔴 检测器只认 detail::GuardConfig ⇒ 阈值改这里就够，不改检测逻辑。
detail::GuardConfig toGuardConfig(const GuardSettings& s) {
    detail::GuardConfig cfg;
    cfg.min_section_chars = s.min_section_chars;
    cfg.max_number_of_cycles = s.max_number_of_cycles;
    cfg.guard_min_text_chars = s.min_text_chars;
    cfg.tool_cycle_max = s.tool_cycle_max;
    cfg.tool_group_cycle_max = s.tool_group_cycle_max;
    cfg.tool_max_consecutive_errors = s.tool_max_consecutive_errors;
    cfg.guard_warn_threshold = s.warn_threshold;
    return cfg;
}

// 一个会话的检测状态（文本/工具循环历史）。
// 🔴 per-session：循环历史属于一个会话，串台会误报 ⇒ 按 session_id 分槽。
struct GuardState {
    explicit GuardState(const detail::GuardConfig& cfg) : guard(cfg) {}
    detail::AgentGuard guard;
};

std::mutex g_mu;
std::map<std::string, std::unique_ptr<GuardState>> g_states;

// 取（没有就建）该会话的检测状态。
std::unique_ptr<GuardState>& stateFor(const std::string& sid, const GuardSettings& gs) {
    auto it = g_states.find(sid);
    if (it != g_states.end()) return it->second;
    auto st = std::make_unique<GuardState>(toGuardConfig(gs));
    return g_states.emplace(sid, std::move(st)).first->second;
}

}  // namespace

GuardManager& GuardManager::instance() {
    static GuardManager s;
    return s;
}

GuardManager::Verdict GuardManager::check(const AgentContext& ctx, const GuardInput& in) {
    Verdict v;
    if (!ctx.guard.enabled) return v;
    std::lock_guard<std::mutex> lk(g_mu);
    auto& st = stateFor(ctx.session_id, ctx.guard);
    bool hit = false;
    if (in.category == GuardCategory::TextLoop) {
        // kind="content"：正文分「思考 / 正文」两路，这里只看正文。
        hit = st->guard.checkTextLoop("content", in.text);
    } else if (in.category == GuardCategory::ToolLoop) {
        // 🔴 参数用**整段参数 JSON 原文**当一个参数：指纹 = md5(工具名 + 参数原文)
        //    ⇒ 同工具同参数 ⇒ 同指纹（判「连续调用相同参数」够用）。
        hit = st->guard.checkToolLoop(in.tool_name, {in.tool_args_json}, in.tool_ok, in.round_no);
    }
    v.warn_count = st->guard.warnCount();
    v.last_category = hit ? in.category : GuardCategory::None;
    // 🔴 达阈值才中断：单次命中只记警告（工具组循环这类判据有误报可能）。
    //    阈值为 0 ⇒ 命中即中断。
    const int threshold = ctx.guard.warn_threshold > 0 ? ctx.guard.warn_threshold : 1;
    v.should_abort = hit && v.warn_count >= threshold;
    return v;
}

void GuardManager::resetSession(const AgentContext& ctx) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_states.erase(ctx.session_id);
}

}  // namespace agent::infra
