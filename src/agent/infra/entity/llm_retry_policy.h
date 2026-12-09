// infra/entity/llm_retry_policy.h —— LLM 重试预算（纯数据 POD）
// 放 entity 层的原因：product 层要**构造**这个结构体，而它属于 infra/llm 内部头
//   （product 只准 include infra/infra.h + infra/entity/*）⇒ 走 entity 层是合法路径。
#pragma once

namespace agent::infra {

// 一次 LLM 调用的重试预算与退避参数。
struct LlmRetryPolicy {
    int round_max_retries = 0;         // 同一轮内最多重试几次（0 = 不重试）
    int msg_max_retries = 0;           // 同一消息跨轮累计上限（0 = 不限）
    int msg_retries_used = 0;          // 本条消息已用的重试次数
    long long backoff_base_ms = 5000;   // 退避基数（第 n 次重试等 base*n 毫秒）
};

}  // namespace agent::infra
