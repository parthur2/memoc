// infra/llm/llm_error_policy.cpp —— LLM 失败处置策略的实现（分类 / 预算 / 退避 / 文案）
#include "infra/llm/llm_error_policy.h"

#include "infra/entity/chunk.h"
#include "infra/llm/llm_error_classify.h"

namespace agent::infra {

long long llmRetryBackoffMs(int retry_index, long long base_ms) {
    if (retry_index <= 0 || base_ms <= 0) return 0;
    return base_ms * (long long)retry_index;
}

bool llmMsgBudgetExceeded(const LlmRetryPolicy& policy, int retries_in_round) {
    if (policy.msg_max_retries <= 0) return false;
    return policy.msg_retries_used + retries_in_round >= policy.msg_max_retries;
}

bool shouldRetryLlm(const LlmRetryPolicy& policy, std::string_view err, int retries_in_round) {
    if (retries_in_round >= policy.round_max_retries) return false;
    if (policy.msg_max_retries > 0 &&
        policy.msg_retries_used + retries_in_round + 1 > policy.msg_max_retries) {
        return false;
    }
    // 🔴 **格式类错误（400 Invalid request parameters 等）也允许重试**（2026-10-30 新增）。
    //     原因在**我们自己拼的请求体**（实测：服务端截断了原生 tool_calls 的 arguments，
    //     本地不校验就回喂 ⇒ 下一轮被拒）⇒ 原样重发必然同样失败，
    //     但上层会先「剥掉参数非法的 tool_call」再重发 ⇒ 重发有意义。
    //     🔴 必须在下面的「服务端错误前缀 ⇒ 不重试」判断**之前**判：
    //     否则格式类 400 会被前缀直接判死（这正是本次要修的 bug）。
    if (isRequestFormatError(err)) return true;
    // 🔴 本地配置类错误（没有可用模型等）⇒ 原样重发必然同样失败 ⇒ **不重试**。
    //    不挡的话默认会按 5s/10s/15s 退避连发 4 次（≈30s）+ 连接超时 ⇒ 「配置缺失」看起来像卡死。
    if (err.rfind(kLlmLocalConfigErrorPrefix, 0) == 0) return false;
    if (err.rfind(kLlmServerErrorPrefix, 0) == 0) return false;
    return true;
}

std::string llmErrorText(const std::string& model, const std::string& server_msg) {
    const bool transient = isTransientServerError(server_msg);
    const char* prefix = transient ? kLlmTransientPrefix : kLlmServerErrorPrefix;
    std::string out = std::string(prefix) + "（model=" + model + "）：" + server_msg;
    if (transient) {
        out += "（判定为瞬时故障 ⇒ 稍候原样重发）";
    }
    return out;
}

std::string llmRetryBudgetExceededText(int limit, int used) {
    return "中断：LLM 重试次数超限（同一消息最多 " + std::to_string(limit) +
           " 次，已用 " + std::to_string(used) + " 次）";
}

}  // namespace agent::infra
