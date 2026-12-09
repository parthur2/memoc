// infra/entity/chunk.h —— infra LLM 流式 chunk(纯数据类型,product 可用)
// 放 entity 层让 product 直接 include 而不必带 manager；仍由 infra 层发布，
// Round 收到后翻译为 AgentEvent 再上业务总线。
#pragma once

#include <string>

#include "infra/entity/tool_call.h"

namespace agent::infra {

// 🔴 **服务端在流里报错**时 err 的文案前缀（见 LlmManager::streamChat）。
//    用途：区分两类失败 ——
//      ① 服务端**明确拒绝**（上下文超限 / 鉴权失败 / 模型名不存在）
//         ⇒ 重发**同一个请求**必然同样失败 ⇒ 不该重试；
//      ② 网络抖动 / 超时 ⇒ 重发有意义。
//    判断靠这个前缀 ⇒ 文案改动时必须同步改这里。
inline constexpr const char* kLlmServerErrorPrefix = "LLM 服务端返回错误";

// 🔴 **瞬时故障**的文案前缀（见 llm_error_classify.h 的 isTransientServerError）。
//    与 kLlmServerErrorPrefix 的区别 = **该不该重试**：
//      kLlmServerErrorPrefix = 「服务端说了话」⇒ 还要再判语义；
//      kLlmTransientPrefix   = 「服务端明确说了这是临时故障」⇒ 直接重试。
inline constexpr const char* kLlmTransientPrefix = "LLM 服务端临时故障";

// 🔴 **本地配置缺失**的文案前缀（见 LlmManager::streamChat 的「没有可用模型」）。
//    含义 = 「我们自己这边就没配好」⇒ 原样重发必然同样失败 ⇒ **不重试**。
//    🔴 不重试很重要：默认会按 5s/10s/15s 退避连发 4 次（≈30s），
//    加上连接超时就是好几分钟 ⇒ 「配置缺失」看起来像「卡死」。
inline constexpr const char* kLlmLocalConfigErrorPrefix = "LLM 本地配置错误";

// 一次 LLM 交换的 token 消耗(服务端 usage 段;valid=false = 服务端没报)。
struct LlmUsage {
    long long prompt_tokens     = 0;
    long long completion_tokens = 0;
    long long total_tokens      = 0;
    // 缓存命中的输入 token(OpenAI 兼容: usage.prompt_tokens_details.cached_tokens)。
    // 服务端没报 ⇒ 0(=「没有可知的缓存命中」,不是「一定没命中」)。
    long long cached_tokens     = 0;
    bool        valid           = false;
};

struct LlmChunk {
    enum class Kind {
        ReasoningDelta,     // 思考增量
        TextDelta,          // 内容增量
        ToolCallDelta,      // tool_call 增量(参数流式拼接)
        ToolCallComplete,   // tool_call 完整(可执行)
        Usage,              // token 消耗(流末尾的 usage 段)
        Done,               // 流结束
        Error,              // 流错误
    };
    Kind        kind      = Kind::TextDelta;
    std::string text;                 // delta 文本(reasoning/content)
    ToolCall    tool_call;            // 工具调用(delta/complete 时填)
    std::string error_msg;            // 错误信息
    LlmUsage    usage;                // token 消耗(Kind::Usage 时填)
    // 服务端的结束原因(stop / length / content_filter …)——挂在 Kind::Done 的 chunk 上。
    // 🔴 服务端在**最后一段 choices** 里给这个值，那段的 delta 是空的 ⇒ 不补这个 chunk
    //    的话这个信息在回调里**整个丢失** ⇒ 上层分不清「输出被 max_tokens 截断」
    //    与「模型正常结束但没给正文」（内部压缩的「摘要为空」就查不出原因）。
    std::string finish_reason;
};

}  // namespace agent::infra