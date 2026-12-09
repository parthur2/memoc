// internal/compress/compress_run.h —— 压缩流程（选材 → 调内部 LLM → 应用回 messages）
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "infra/entity/chunk.h"
#include "infra/entity/context.h"
#include "infra/entity/message.h"
#include "infra/entity/request.h"

namespace agent::internal::compress {

// 一次压缩的结果。
struct Result {
    bool        compressed = false;        // 是否真的压了（false = 原文照发）
    std::string summary;                   // 压缩摘要（内部 LLM 返回的原文）
    std::string compressed_ctx;            // 压缩后的完整上下文文本（落 roundlist.compressed_ctx）
    std::vector<infra::Message> messages;  // 压缩后的 messages（未压时为空）
    long long   est_context = 0;           // 判定用的预计上下文占用 token（真实基线 + 增量）

    // ---- 内部那次 LLM 调用的收发原文（落 roundlist 的压缩标签行 rtype=1）----
    // 🔴 这几项是「压缩确实生效了，但看不到发给 LLM / 收到 LLM 的内容」的答案：
    //    发出去的原文在 llm_system/llm_user，收回来的原文在 summary/llm_think。
    std::string llm_system;               // 渲染后的 system（发给 LLM 的原文）
    std::string llm_user;                 // 渲染后的 user（发给 LLM 的原文：需求 + 被压素材）
    std::string llm_think;                // 内部 LLM 的思考
    std::string llm_finish_reason;        // 内部调用的结束原因（stop / length / …）
    infra::LlmUsage llm_usage;            // 内部调用的 token 用量（valid=false = 服务端没报）
    long long   llm_latency_ms = 0;       // 内部调用耗时
    long long   llm_ttft_ms = 0;          // 内部调用首字延迟
    long long   llm_decode_ms = 0;        // 内部调用解码时长（performtk 的分母口径）

    // ---- 压缩统计（字节口径；显示用的百分比由 product 层算）----
    long long   ctx_bytes = 0;            // 压缩前的完整输入上下文字节数
    long long   material_bytes = 0;       // 被压素材（被摘要替代掉的那些轮的消息正文）字节数
    long long   summary_bytes = 0;        // 摘要字节数
    int         targets = 0;              // 本次压掉的轮数（已有的压缩块不算轮）

    // 压缩失败原因（空 = 没失败）。
    // 🔴 internal 层不能写 oplogs（分层边界）⇒ 由 product 层读到后统一落库，
    //    免得内部 LLM 的 4xx/5xx 只留在 compress.log 文件里、oplogs 里查不到。
    std::string error;
};

// 压缩过程的回调（可选）：true = 开始压缩 / false = 压缩结束。
// 内部机制层不认识 product 的事件总线 ⇒ 由调用方（product）注入，自己决定怎么通知界面。
using Notify = std::function<void(bool compressing)>;

// 压缩的全局策略：真源 = registry.db 的 base_config「compress」段（本机全局配置）。
struct CompressPolicy {
    bool   enabled = true;
    double threshold_ratio = 0.5;   // 0~1（相对模型 context_window）
};

// 读压缩的全局策略（开关 + 触发比例）。
// 🔴 threshold_ratio **只有一个用途**：判断「要不要压缩」；别处一律不许拿它当别的比例用。
CompressPolicy readCompressPolicy();

// 压缩流程：预计上下文占用超阈值才压；失败或空摘要 ⇒ 不压（compressed=false）。
// 定义与参数来自注册表里的 "compress" 机制（agent/*.yaml 里的 compress.yaml）。
// est_context = 本轮**预计上下文占用 token**（由调用方算：上一轮真实占用 + 本轮增量估算；
// 没有真实基线时用完整请求体估算）⇒ **与日志页的上下文占用率同源**。
// notify 非空时：真正进入压缩前回调(true)，压缩结束（含失败）回调(false)。
// 🔴 压过一次就会在 <llmlog_dir>/<project_id>_<round_id>_compress.log 留一份收发原文
//    （失败也留痕）；llmlog_dir 为空 ⇒ 不写文件（不编路径）。
Result run(const infra::AgentContext& ctx, const infra::Request& req, long long est_context,
           const Notify& notify = nullptr);

}  // namespace agent::internal::compress
