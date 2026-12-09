// product/round/round_guard.h —— 轮末的 guard 循环检测（文本重复 / 工具重复 / 思考重复率）
#pragma once

#include <string>
#include <vector>

#include "infra/entity/context.h"
#include "infra/entity/tool_call.h"

namespace agent::product {
namespace roundguard {

// 文本循环检测（拿**整轮正文**判，不是分片）：本轮正文与上一轮完全一致 / 同一段文字反复出现。
// 命中 ⇒ 写错误文案并发 GuardAbort 事件，返回 true。
bool checkTextLoop(const agent::infra::AgentContext& ctx, const std::string& round_text,
                   std::string* err);

// 工具循环检测（本轮全部工具调用）：连续相同工具(同参数) / 3 工具组循环 / 工具连续失败。
// 命中 ⇒ 写错误文案并发 GuardAbort 事件，返回 true。
bool checkToolLoop(const agent::infra::AgentContext& ctx,
                   const std::vector<agent::infra::ToolCall>& tool_calls,
                   std::string* err);

// 本轮文本的**行重复率**（百分比，0~100）：重复行数 / 非空行数。
// 🔴 抓「模型空转」：正文与工具调用都正常，但思考/正文在原地打转
//    （2026-10-26 现场 round 263：245939 字符 / 3011 行 / 唯一行仅 46 ⇒ 98.5%）。
// text 为空 ⇒ 返回 0（不判）。
int repeatRatioPercent(const std::string& text);

// 思考重复率检测：只看**思考**（正文为空时看正文）。
// 超过 ctx.guard.repeat_ratio（>0 时）⇒ 命中，返回 true 并写错误文案。
// 🔴 本函数**不判失败**：只报告「疑似空转」，由调用方决定重试还是收口。
bool checkRepeatRatio(const agent::infra::AgentContext& ctx, const std::string& think,
                      const std::string& text, std::string* err);

}  // namespace roundguard
}  // namespace agent::product
