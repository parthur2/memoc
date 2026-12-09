// infra/llm/llm_error_cause.h —— 错误文本 → **原因分类**（超时 / 4xx / 5xx / 网络 / 配置 / 错误）。
// 用户 2026-11-01 要求：每条错误都要能一眼看出「什么原因」，且要标明「是否导致 agent 中断」。
#pragma once

#include <string>
#include <string_view>

namespace agent::infra {

// 按错误文本判定原因分类。
// 参数：err_text = 错误原文。返回：分类标签（判不出 ⇒ "错误"）。
std::string classifyErrorCause(std::string_view err_text);

}  // namespace agent::infra
