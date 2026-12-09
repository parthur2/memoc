// internal/internal_task.h —— 通用内部 LLM 对话（写特定 prompt → 取 LLM 返回）
#pragma once

#include <map>
#include <string>

#include "infra/entity/context.h"
#include "infra/entity/chunk.h"
#include "internal/internal_def.h"

namespace agent::internal {

// 内部机制一次 LLM 对话的**完整回包**：请求原文 + 响应原文 + token 用量。
// 🔴 为什么要有它：只返回正文的封装等于把「发给 LLM 的 / 收到的 LLM 的」全丢掉，
//    出了事没法复盘（压缩机制就是这样：压缩确实生效了，但看不见发出去与收回来的内容）。
struct InternalTaskResult {
    std::string system;       // 渲染后的 system（发给 LLM 的原文；def.system 为空则空串）
    std::string user;         // 渲染后的 user（发给 LLM 的原文）
    std::string think;        // 模型的思考
    std::string text;         // 模型的正文（= 内部机制的产出）
    infra::LlmUsage usage;    // token 用量（valid=false = 服务端没报）
    long long   latency_ms = 0;   // 墙钟耗时
    long long   ttft_ms = 0;      // 首字延迟（发起请求 → 第一个正文 delta）
    long long   decode_ms = 0;    // 解码时长（首字 → 末字；口径同 roundlist.performtk）
    // 服务端的结束原因（stop / length / content_filter …）；空 = 服务端没报。
    std::string finish_reason;
    // 🔴 「正文为空」的原因（正文非空则空串）——**给人看的**诊断文案：
    //    以前「模型只吐思考、没吐正文」是静默的（调用方只看到空串），
    //    用户既不知道发生了什么，也不知道该不该改配置。
    std::string empty_reason;
};

// 内部机制的一次 LLM 对话：把 vars 填进 def 的模板 → 用会话的 LLM 配置调用一次 → 返回文本。
// ctx: 会话上下文（只取 llm 配置；内部调用不写会话日志、不发 UI 事件）。
// vars: 模板里的 {var} 变量表。
// 失败（LLM 报错）⇒ 返回空串并写 err；模型没回内容也返回空串（调用方按「不压」处理）。
std::string runInternalTask(const infra::AgentContext& ctx,
                            const InternalDef& def,
                            const std::map<std::string, std::string>& vars,
                            std::string* err);

// 同上，但把**请求原文 / 思考 / token 用量 / 耗时**一并带回（见 InternalTaskResult）。
// 返回 false = 调用失败（err 非空）；true = 调用成功（正文可能为空 —— 为空时
// res.empty_reason 里有「为什么空」的人话诊断，调用方应当把它透给用户，别静默）。
bool runInternalTaskEx(const infra::AgentContext& ctx,
                       const InternalDef& def,
                       const std::map<std::string, std::string>& vars,
                       InternalTaskResult* out,
                       std::string* err);

}  // namespace agent::internal
