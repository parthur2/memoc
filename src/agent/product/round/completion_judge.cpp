// product/round/completion_judge.cpp —— 「任务完成」判定实现
#include "product/round/completion_judge.h"

#include <string>

namespace agent::product {
namespace roundjudge {

namespace {

// 完成信号标签（与 agent yaml 的 resultsummary 指令、midware 的摘要抽取同源）。
constexpr char kSummaryTag[] = "<resultsummary>";

// 「本轮没有完成信号」的判定文案（统一在这里拼）。
// 🔴 文案里**必须**保留「未调用任何工具」——midware 的 classifyRoundFailure
//    靠这个关键词把失败分类成 round_no_signal。
std::string noSignalText(const std::string& who) {
    return who + "未调用任何工具、正文里也没有完成标记（<resultsummary>）";
}

// 续轮提示：**只催工具**，不提完成标记（提了模型会在续轮里就交差 ⇒ 任务提前收工）。
//    摘要的要求由 system 段的 {resultsummary_block} 承担（做完时正文末尾另给一份摘要）。
std::string continueHint() {
    return "上一轮你没有调用工具，任务**还没完成**。\n"
           "请对照步骤清单，**直接调用工具**继续执行剩余步骤（不要只做思考、"
           "不要复述计划、不要重复上一轮的内容）。\n";
}

}  // namespace

bool hasCompletionSignal(const std::string& assistant_text) {
    // 🔴 只认**正文**里的标签。思考里的不算、tasksteps 全 done 也不算
    //    （2026-10-26 用户口径：只有正文里明确的完成标记才算完成）。
    return assistant_text.find(kSummaryTag) != std::string::npos;
}

Verdict judge(const agent::infra::AgentContext& ctx, const std::string& assistant_text,
              int* silent_rounds, std::string* err, std::string* hint) {
    // 🔴 **收尾轮**（closing）：本轮不执行工具，只交最终总结（正文）+ 摘要（<resultsummary> 标签）。
    //    有完成信号 ⇒ 收口；没有 ⇒ 直接失败（**不重试、不再续轮** ⇒ 不会自激成无限收尾轮）。
    if (ctx.closing) {
        if (hasCompletionSignal(assistant_text)) {
            if (silent_rounds) *silent_rounds = 0;
            return Verdict::Completed;
        }
        if (err) *err = noSignalText("收尾轮") + " ⇒ 判定为未完成（任务未完成）";
        return Verdict::Failed;
    }
    // 🔴 没开 resultsummary ⇒ 模型根本不会被要求给完成标记 ⇒ 只能用「零工具调用即完成」
    //    的旧口径；否则会把正常完成全判成「没做完」⇒ 续轮 ⇒ 判失败（误伤）。
    if (ctx.completion_signal <= 0 || !ctx.resultsummary_required) {
        if (silent_rounds) *silent_rounds = 0;
        return Verdict::Completed;
    }
    if (hasCompletionSignal(assistant_text)) {
        if (silent_rounds) *silent_rounds = 0;
        return Verdict::Completed;
    }
    // 🔴 completion_max_silent = 0 ⇒ **关闭收尾轮** ⇒ 零工具无标记直接判失败（老行为）。
    if (ctx.completion_max_silent <= 0) {
        if (err) *err = noSignalText("模型") + "⇒ 判定为提前收尾，任务未完成";
        return Verdict::Failed;
    }
    const int n = (silent_rounds ? *silent_rounds : 0) + 1;
    if (silent_rounds) *silent_rounds = n;
    if (n >= ctx.completion_max_silent) {
        // 连续静默到上限 ⇒ 异常收尾 ⇒ 下一轮起**收尾轮**（交总结 + 摘要），不再续轮催工具。
        if (err) *err = noSignalText("模型连续 " + std::to_string(n) + " 轮")
                        + "⇒ 判定为异常收尾，起收尾轮交最终总结";
        if (hint) hint->clear();
        return Verdict::NeedsClosing;
    }
    if (err) *err = noSignalText("本轮") + " ⇒ 无法确认任务已完成（已续轮）";
    if (hint) *hint = continueHint();
    return Verdict::Unfinished;
}

}  // namespace roundjudge
}  // namespace agent::product
