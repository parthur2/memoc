// guard/agent_guard.h —— 循环检测守卫（防 Agent 陷入死循环）
#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace agent::infra::detail {

// 循环检测配置（registry.db agent_config 表的 agent.guard.*，可全默认）
struct GuardConfig {
    std::size_t min_section_chars = 30;          // 兼容通道：循环段最小字符数（< 此值不参与判段）
    int max_number_of_cycles = 6;                // 兼容通道：某段文字出现 >= 此值 → 文本循环
    std::size_t guard_min_text_chars = 10 * 1024; // 文本字符数 < 10k 不参与循环判断

    int tool_cycle_max = 5;                      // 连续相同工具指纹循环阈值
    int tool_group_cycle_max = 5;                // 3 工具组（近3轮）循环阈值
    int tool_max_consecutive_errors = 5;         // tool 连续错误最大次数
    int guard_warn_threshold = 5;                // 循环警告次数，达此值强制 LLM 停止总结
    int loop_exit_threshold = 5;                 // 真实文本循环（streamSelfLoop）连续超过此值 → 总结退出
};

// 一次工具调用记录（指纹 = md5(工具名+参数)）
struct ToolCallInfo {
    std::string name;
    std::string fingerprint;   // md5(工具名|参数...)
    int round = 0;
    bool ok = false;
};

class AgentGuard {
public:
    explicit AgentGuard(GuardConfig cfg = {});

    void setLogPath(const std::string& p) { log_path_ = p; }
    void setLogger(std::function<void(const std::string&)> f) { log_ = std::move(f); }

    // 检测文本循环（kind="think"/"content"）。返回 true=触发循环（warn_count 已 +1）
    bool checkTextLoop(const std::string& kind, const std::string& newText);
    // 记录一次"流式实时"文本循环命中（实时检测在 planner 的流式回调中触发，此处落 guard 日志）
    void logTextLoopHit(const std::string& kind, const std::string& reason,
                        const std::string& matchText, const std::string& fullText);
    // 记录一次外部判定源的循环警告（不计入具体检测器历史；用于 llm_error 连续重试升级等）。
    // warn_count +1 并按各检测器同一口径落 guard 日志，返回当前 warnCount。
    int noteWarn(const std::string& category, const std::string& reason);
    // 记录一次工具调用并检测工具循环/连续错误。返回 true=触发循环
    bool checkToolLoop(const std::string& name, const std::vector<std::string>& params,
                       bool ok, int round);

    int warnCount() const { return warn_count_; }
    std::string lastReason() const { return last_reason_; }
    std::string lastCategory() const { return last_category_; }

    // 工具参数指纹：md5(工具名 + '\n' + 每个参数)（UTF-8 字节）
    static std::string fingerprintOf(const std::string& name,
                                     const std::vector<std::string>& params);

private:
    bool isTextLoop(const std::string& kind);
    bool isConsecutiveToolLoop();
    bool isGroupToolLoop();
    void logLoop(const std::string& category, const std::string& reason, int count,
                 const std::string& matchText = {}, const std::string& fullText = {});

    GuardConfig cfg_;
    std::string log_path_ = "llm.loop.log";
    std::function<void(const std::string&)> log_;   // 可选：镜像到 warn/日志
    int warn_count_ = 0;
    std::string last_reason_, last_category_;
    std::vector<std::string> think_history_;    // 每轮 think 完整文本
    std::vector<std::string> content_history_;  // 每轮 content 完整文本
    std::vector<ToolCallInfo> tool_history_;    // 工具调用历史（含指纹/结果）
};

} // namespace agent::infra::detail
