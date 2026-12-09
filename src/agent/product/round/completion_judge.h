// product/round/completion_judge.h —— 「任务完成」的判定（完成 / 续轮 / 起收尾轮 / 失败）
#pragma once

#include <string>

#include "infra/entity/context.h"

namespace agent::product {
namespace roundjudge {

// 判定结果（四态）。
enum class Verdict {
    Completed,    // 完成了（有显式完成信号）
    Unfinished,   // 还没完成（可以续轮）
    NeedsClosing, // 判定为异常收尾 ⇒ 下一轮起「收尾轮」（只交总结 + 摘要，不执行工具）
    Failed,       // 失败（收尾轮也没给完成信号 / 收尾轮被关闭）
};

// 「任务完成」的**唯一**完成信号：正文（assistant content）里出现 <resultsummary>…</resultsummary>。
// 🔴 2026-10-26 用户口径：**只看正文**。
//    - 思考(think)里的 <resultsummary> **不算**完成信号（思考不是给用户看的产出）。
//    - tasksteps 段全部 done/ignored **不算**完成信号（步骤清单可能被模型敷衍填写，
//      且真实库里 tasksteps 覆盖率极低 ⇒ 不能当完成判据）。
bool hasCompletionSignal(const std::string& assistant_text);

// 四态判定（**只在零工具调用时**调用）。
// ctx.closing ⇒ 本轮是**收尾轮**（不执行工具，只交最终总结）：有完成信号⇒Completed；
//                没有⇒Failed（**不重试、不再续轮** ⇒ 不会自激成无限收尾轮）。
// ctx.completion_signal <= 0 ⇒ 不判信号（零工具调用即完成 = 旧行为，兼容开关）。
// ctx.completion_max_silent ⇒ 连续几轮「零工具调用且无完成信号」后起收尾轮（0 = 关闭收尾轮 ⇒ 直接判失败）。
// silent_rounds：连续「零工具调用且无完成信号」的轮数（进出参）。
// err：失败文案 / 诊断文案；hint：下一轮的续轮提示（渲染进 system 段；**只催工具，不要求完成标记**）。
Verdict judge(const agent::infra::AgentContext& ctx, const std::string& assistant_text,
              int* silent_rounds, std::string* err, std::string* hint);

}  // namespace roundjudge
}  // namespace agent::product
