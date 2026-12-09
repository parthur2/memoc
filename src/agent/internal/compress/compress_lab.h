// internal/compress/compress_lab.h —— 压缩测试台（把任意上下文丢给压缩 agent，看压缩效果）
#pragma once

#include <string>

#include "infra/entity/chunk.h"
#include "infra/entity/llm_config.h"

namespace agent::internal::compress {

// 一次压缩测试的结果（设置页「上下文」页的测试台用）。
struct LabResult {
    std::string system;            // 渲染后发给 LLM 的 system 原文
    std::string user;              // 渲染后发给 LLM 的 user 原文（含被压素材）
    std::string summary;           // 内部 LLM 返回的摘要原文
    std::string think;             // 内部 LLM 返回的思考
    long long   input_bytes = 0;   // 被压素材（进 prompt 的那段）字节数
    long long   summary_bytes = 0; // 摘要字节数
    double      summary_pct = 0.0; // 摘要占被压素材的百分比（字节口径）
    infra::LlmUsage usage;         // 内部调用的 token 用量（valid=false = 服务端没报）
    long long   latency_ms = 0;    // 内部调用耗时
    long long   ttft_ms = 0;       // 首字延迟
    long long   decode_ms = 0;     // 解码时长
    std::string finish_reason;     // 服务端的结束原因（stop / length / …）
};

// 用注册表里**当前**的 compress 机制跑一次压缩测试。
// ctx_content: 要被压缩的上下文内容（round 块形态；普通文本会整体包成 1 轮）。
// demand:      用户当前需求（对应真实流程里的最后一条 user 消息；可空）。
// 🔴 **不落库、不写会话日志、不发界面事件** —— 只是把同样的模板 + 同样的内部 LLM 调一次，
//    用来在改完 compress.yaml 后立刻看到「这份 prompt 压出来是什么效果」。
// 模板与素材的构造口径**与真实压缩同源**（buildRoundMaterial：带 <round id=N> 标签，不截断）。
//
// 返回值口径（🔴 两种「不成功」必须分得开，界面才能说清到底怎么了）：
//   false = 测试**没跑起来**（没有模型配置 / yaml 没加载 / LLM 调用失败）⇒ err 是原因；
//   true  = 测试跑完了。**摘要可能为空**（模型只吐了思考、或输出被截断）⇒
//           此时 err 是「为什么空」的人话诊断，out 里仍带着 think / system / user 供排查。
bool runLabTest(const infra::LLMConfig& llm, const std::string& ctx_content,
                const std::string& demand, LabResult* out, std::string* err);

}  // namespace agent::internal::compress
