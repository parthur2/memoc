// infra/entity/round.h —— Round 数据结构(一次完整 LLM 调用 + 工具回填)
#pragma once

#include <string>
#include <vector>

#include "infra/entity/message.h"
#include "infra/entity/tool_call.h"

namespace agent::infra {

// 一轮里的**压缩标签行**载荷（内部机制压缩过一次 = 一行；落 roundlist 且 rtype=1）。
// 🔴 与普通轮同 convId/subid/round_no ⇒ 靠 rtype 区分；content 是**内部压缩的摘要**，
//    不是助手正文（历史回放/日志流都按 rtype=0 过滤掉了这一行）。
struct CompressSnapshot {
    bool        valid = false;   // 本轮压过（false = 本轮没有压缩行）
    std::string model_id;        // 内部压缩用的模型
    std::string systemmsg;       // 发给内部 LLM 的 system 全文
    std::string usermsg;         // 发给内部 LLM 的 user 全文（含被压素材原文）
    std::string think;           // 内部 LLM 的思考
    std::string content;         // 内部 LLM 返回的摘要原文
    std::string usage_json;      // 内部调用的用量 JSON（含 compress 统计段）
    long long   usage_tokens = 0;
    double      performtk = 0.0;
};

// Round = 一次 LLM 调用产生的完整结果(assistant 文本 + 思考 + 工具调用列表)
struct Round {
    long long              round_id = 0;          // 绝对 round 序号(对齐 storage roundlist.round)
    long long              message_id = 0;        // 本 round 对应的 assistant message id(落库后)
    Message                assistant;             // assistant 输出(content + thinking)
    std::vector<ToolCall>  tool_calls;            // 本 round 的工具调用列表
    long long              usage_tokens = 0;      // 本轮 token 消耗(服务端 usage 段)
    long long              completion_tokens = 0;  // 本轮输出 token(performtk 的分子)
    long long              latency_ms = 0;         // 本轮 LLM 耗时(ms)
    double                 performtk     = 0.0;   // 输出速度(token/秒,2 位小数)
    std::string            model_id;              // 使用的模型
    std::string            system_msg;            // 实际发出的 system prompt
    std::string            user_msg;              // 本轮送进模型的完整输入上下文(不含 system;落 roundlist.usermsg)
    std::string            compressed_ctx;        // 压缩后实际发给模型的上下文(落 roundlist.compressed_ctx;没压=空)
    std::string            toolcalls_json;        // 本轮工具调用(JSON 数组,落 roundlist.toolcalls)
    std::string            section_xml;           // 本轮 section 协议块(归一 XML,落 roundlist.section)
    std::string            usage_json;            // 本轮 token 用量明细(JSON,落 roundlist.usage)
    CompressSnapshot       compress;              // 压缩标签行载荷(压过才有,落 roundlist rtype=1)
    // 本轮是否异常收尾（LLM 调用失败 / 连续无完成信号 / guard 中断等）。
    // 🔴 异常轮与「模型自然收尾」的落库形态一样(都是无工具调用)⇒ 必须显式区分，
    //    否则一次失败会被 runRounds 当成「任务做完了」⇒ 收口并消费排队消息。
    bool                   failed = false;
    std::string            error;               // 本轮错误信息(原始错误文本 / 诊断说明;落 roundlist.error)
    // 本轮实际重试次数（口径=重试次数，不含首次请求）：LLM 调用失败后原样重发的次数。
    int                    llm_retries = 0;
    // 本轮是否给出了**显式完成信号**（正文里的 <resultsummary>）⇒ 任务完成。
    // 🔴 「零工具调用」不足以说明任务做完（模型可能只是提前收尾 / 复读上下文摘要），
    //    上层靠这个标记区分「完成」与「还没做完 ⇒ 该续轮」。
    bool                   completed = false;
    // 本轮判定为**异常收尾** ⇒ 下一轮起「收尾轮」（只交总结 + 摘要，不执行工具）。
    bool                   needs_closing = false;
};

}  // namespace agent::infra