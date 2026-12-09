// product/round/round_guard.cpp —— 轮末 guard 循环检测实现
#include "product/round/round_guard.h"

#include "infra/infra.h"
#include "product/event/agent_event.h"
#include "product/round/round_exec.h"

#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>

namespace agent::product {
namespace roundguard {

namespace {

// 命中 ⇒ 发 GuardAbort 事件（CLI 的 ##error## / 前端错误提示都靠它）。
void publishAbort(const agent::infra::AgentContext& ctx, const char* category) {
    AgentEvent e;
    e.kind = AgentEventKind::GuardAbort;
    e.ctx = ctx;
    e.guard_category = category;
    rounddetail::busOf(ctx).publish(e);
}

// guard 命中 ⇒ 组装错误文案（带判据说明，便于排查）。
std::string errorText(const char* what, const agent::infra::GuardManager::Verdict& v) {
    return std::string("检测到循环（") + what + "，警告 " + std::to_string(v.warn_count) +
           " 次）⇒ 已中断本次任务";
}

// 去掉首尾空白（行级比较用）。
std::string trimLine(const std::string& s) {
    std::size_t b = 0;
    std::size_t t = s.size();
    while (b < t && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r')) ++b;
    while (t > b && (s[t - 1] == ' ' || s[t - 1] == '\t' || s[t - 1] == '\r')) --t;
    return s.substr(b, t - b);
}

}  // namespace

bool checkTextLoop(const agent::infra::AgentContext& ctx, const std::string& round_text,
                   std::string* err) {
    // 空正文不参与判段（异常轮/纯工具轮）。
    if (round_text.empty()) return false;
    agent::infra::GuardInput in;
    in.category = agent::infra::GuardCategory::TextLoop;
    in.text = round_text;
    const auto v = agent::infra::GuardManager::instance().check(ctx, in);
    if (!v.should_abort) return false;
    if (err) *err = errorText("正文重复", v);
    publishAbort(ctx, "text_loop");
    return true;
}

bool checkToolLoop(const agent::infra::AgentContext& ctx,
                   const std::vector<agent::infra::ToolCall>& tool_calls,
                   std::string* err) {
    if (tool_calls.empty()) return false;
    auto& guard = agent::infra::GuardManager::instance();
    for (const auto& tc : tool_calls) {
        agent::infra::GuardInput in;
        in.category = agent::infra::GuardCategory::ToolLoop;
        in.tool_name = tc.name;
        in.tool_args_json = tc.arguments_json;
        in.tool_ok = tc.ok;
        in.round_no = static_cast<int>(ctx.round_id);
        const auto v = guard.check(ctx, in);
        if (!v.should_abort) continue;
        if (err) *err = errorText("工具重复调用", v);
        publishAbort(ctx, "tool_loop");
        return true;
    }
    return false;
}

int repeatRatioPercent(const std::string& text) {
    if (text.empty()) return 0;
    std::vector<std::string> lines;
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t nl = text.find('\n', start);
        const std::string raw = text.substr(start, nl == std::string::npos ? std::string::npos
                                                                              : nl - start);
        const std::string t = trimLine(raw);
        if (!t.empty()) lines.push_back(t);
        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    if (lines.empty()) return 0;
    std::unordered_map<std::string, int> cnt;
    for (const auto& l : lines) ++cnt[l];
    int dup = 0;
    for (const auto& kv : cnt) dup += kv.second - 1;
    return static_cast<int>(static_cast<long long>(dup) * 100 / static_cast<long long>(lines.size()));
}

bool checkRepeatRatio(const agent::infra::AgentContext& ctx, const std::string& think,
                      const std::string& text, std::string* err) {
    const int limit = ctx.guard.repeat_ratio;
    if (limit <= 0) return false;
    // 🔴 优先看思考：空转发生在思考里（正文为空时退看正文）。
    const std::string& src = !think.empty() ? think : text;
    if (src.empty()) return false;
    const int ratio = repeatRatioPercent(src);
    if (ratio < limit) return false;
    if (err) {
        *err = "模型陷入重复输出（" + std::string(think.empty() ? "正文" : "思考") +
               "行重复率 " + std::to_string(ratio) + "%，超过阈值 " + std::to_string(limit) +
               "%）";
    }
    return true;
}

}  // namespace roundguard
}  // namespace agent::product
