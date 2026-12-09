// product/round/round_usage.h —— 轮次 token 用量统计与明细 JSON（落 roundlist.usage / .toolcalls）。
// 为什么独立成文件：usage 口径（服务端优先 + 本地估算兜底 + 工具占用拆分）是**独立业务**，
//   与「单轮执行流式」互不相干；合在一起两个文件都顶 30KB 红线，拆开各自都短。
#pragma once

#include <string>
#include <vector>

#include "infra/entity/chunk.h"    // LlmUsage
#include "infra/entity/context.h"
#include "infra/entity/message.h"
#include "infra/entity/tool_call.h"

namespace agent::product::roundusage {

// 本轮 token 消耗累加器：服务端 usage 段为准；服务端没报时按正文长度粗估兜底
// (不编造精确值,只保证 usage_tokens 列不为空)。
struct UsageAcc {
    long long prompt     = 0;
    long long completion = 0;
    long long total      = 0;
    long long cached     = 0;   // 缓存命中的输入 token(服务端没报 = 0)
    bool     reported    = false;   // 服务端是否报过 usage

    void onUsage(const agent::infra::LlmUsage& u);
    void fallbackByText(const std::string& text);
};

// 本轮工具调用 → JSON 数组(落 roundlist.toolcalls 列:整轮工具调用的完整内容)。
// input 原样保留模型给的参数(JSON 对象;解析不了就按字符串存,不丢内容)。
std::string dumpToolCallsJson(const std::vector<agent::infra::ToolCall>& calls);

// 本轮 usage 明细 JSON（落 roundlist.usage）。口径见 doc/product/official/app/round_usage.md：
//   actual.context = 本轮实际占用的总上下文（输入 + 输出）
//   actual.input   = 本轮实际输入 token（服务端 usage.prompt_tokens；未报则 0）
//   actual.output  = 本轮实际输出 token（服务端 usage.completion_tokens）
//   limits.*       = 模型上下文限制（models.context_window / max_output；0 = 模型库未填）
//   user_tokens / tool_* = 本地字符估算（服务端不提供该口径）⇒ 列进 est_fields 标明
std::string buildUsageJson(const agent::infra::AgentContext& ctx,
                            const UsageAcc& usage,
                            const std::string& user_msg,
                            const std::vector<agent::infra::ToolCall>& calls,
                            long long latency_ms, long long ttft_ms, long long decode_ms);

// **压缩标签行**的 usage JSON（落 roundlist.usage；只有 rtype=1 的行有这段）。
// 与普通轮的 usage JSON 同结构（口径见 doc/product/official/app/round_usage.md），
// 额外多一个 compress 段（**字节**口径；两个百分比都相对「压缩前的完整上下文」）：
//   compress.ctx_bytes      压缩前的完整输入上下文字节数
//   compress.material_bytes 被压素材（被替换掉的 tool 消息正文）字节数
//   compress.summary_bytes  摘要字节数
//   compress.material_pct   被压素材占压缩前上下文的百分比
//   compress.summary_pct    摘要占压缩前上下文的百分比
//   compress.targets        被压的 tool 消息条数
// 🔴 存原始字节数而不是只存百分比 ⇒ 显示口径以后能改，不必迁数据。
std::string buildCompressUsageJson(const agent::infra::AgentContext& ctx,
                                   const UsageAcc& usage,
                                   long long latency_ms,
                                   long long ctx_bytes,
                                   long long material_bytes,
                                   long long summary_bytes,
                                   int targets);

// 本轮送进模型的**最后一条** user 消息（用户当前提问）。
// 🔴 口径：user_tokens = **本轮新增**用户消息的 token（见 round_usage.md）⇒ 只取最后一条，
//    不是整段输入上下文（那部分另有 roundlist.usermsg 落库）。
std::string lastUserMsg(const std::vector<agent::infra::Message>& messages);

}  // namespace agent::product::roundusage
