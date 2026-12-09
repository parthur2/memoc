// internal/compress/compress_policy.h —— 压缩选材与阈值判定（纯函数，可单测）
#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "infra/entity/message.h"
#include "infra/entity/request.h"
#include "infra/entity/tool_def.h"
#include "infra/prompt/message_text.h"

namespace agent::internal::compress {

// 一次压缩的判定结果（谁压、谁留、为什么压）。
struct Plan {
    bool        need_compress = false;  // 是否要压
    long long   est_context = 0;        // 本轮**预计上下文占用** token（真实基线 + 增量；无基线时为完整请求体估算）
    long long   threshold = 0;          // 触发阈值（context_window × ratio）
    size_t      total_rounds = 0;       // 上下文里的轮数（一次执行轮 = 一条 assistant + 其后工具）
    size_t      compress_rounds = 0;    // 本次要压的轮数（**除最后 1 轮外**；用户消息不压）
    bool        has_compressed = false; // 上下文里已有压缩块（要连同新轮一起重压）
};

// 挑出**本次要压的上下文块**：已有的压缩块（连同新轮一起重压）+ 除最后 1 轮外的所有轮。
// 🔴 **最后 1 轮保留原文**：它是「模型刚做过什么」的锚点；压掉它 ⇒ 压缩块成了上下文最后一条
//    （assistant 角色）⇒ 模型读成「把这条接着写」⇒ 不出工具调用 ⇒ 一轮就收口
//    ⇒ 表现为「压缩完就不继续对话」（2026-10-25 实测两次压缩后都这样停了）。
// 🔴 **用户消息不压**：用户消息独立成段，压缩时原样保留 ⇒ 模型永远看得见用户当前的需求。
// 🔴 已有压缩块**一起重压**：新摘要要覆盖全部历史（旧的摘要 + 新增的轮）⇒
//    上下文里永远只有一段摘要，不会越滚越多。
std::vector<infra::ContextBlock> selectCompressBlocks(const std::vector<infra::Message>& msgs);

// 消息流的估算 token：**content + tool_calls 的名字与参数**（真实请求里两者都发 ⇒ 都要算）。
// 🔴 漏算 tool_calls 参数是旧口径最大的坑：几十次工具调用的 arguments 累积起来能到几万 token，
//    而落库的 usermsg 只记 content ⇒ 估算远小于真实占用。
long long estimateMessagesTokens(const std::vector<infra::Message>& msgs);

// 工具定义（tools schema）的估算 token —— 每轮请求都带，是**固定开销**。
long long estimateToolsTokens(const std::vector<infra::ToolDef>& tools);

// 完整请求体的估算 token（消息流 + 工具定义）—— 没有真实基线时的兜底口径。
// 🔴 消息流里**已经含 system**（req.messages[0] 就是它）⇒ 这里不能再单独加一遍 system。
long long estimateRequestTokens(const std::vector<infra::Message>& msgs,
                                const std::vector<infra::ToolDef>& tools);

// 本轮**预计上下文占用** token（压缩判定的依据）：
//   有真实基线（上一轮服务商报的 token）⇒ 上一轮真实占用 + 本轮新增估算；
//   没有 ⇒ 完整请求体估算（消息流，已含 system + 工具定义）。
// 🔴 为什么必须用真实基线：日志页的上下文占用率用的是**服务商真实 token**
//    （actual.context = prompt + completion），而消息流估算会漏掉工具定义与
//    tool_calls 参数（实测能差 6~7 倍）⇒ 只用估算判定 ⇒ 用户看到占用 55%
//    而机制以为才 8% ⇒ 永远不触发。
// 🔴 基线用 prompt + completion（不是只用 prompt）⇒ 分子与日志页 actual.context 完全一致，
//    不会出现「日志页显示 51% 但机制不压」这种边界打架。
long long predictedContextTokens(const infra::Request& req,
                                 long long last_prompt_tokens,
                                 long long last_completion_tokens,
                                 long long last_msg_tokens);

// 压缩素材：被压块的上下文文本（带 "<round id=N>" 标签 + 已有压缩块）。
// 🔴 与真实上下文**同一套渲染口径**（renderContextText）⇒ 压缩模型看到的就是它要压的那段原文。
// 🔴 **不做任何截断**：截掉的素材永远进不了摘要 ⇒ 信息硬丢（2026-10-26 口径：压缩结果如何都不截）。
std::string buildRoundMaterial(const std::vector<infra::Message>& msgs,
                               const std::vector<infra::ContextBlock>& blocks);

// 用摘要**替代**被压的块：删掉这些块的消息，在原位置插一条压缩块消息
// （"<compressed id=A-B>…</compressed>"，role=assistant）。
// 🔴 删的是**整轮**（assistant + 其后 tool 一起）⇒ tool_call 与它的返回仍成对
//    （工具调用必然与其返回同轮）⇒ provider 不会报「tool_call 没有对应返回」。
// 🔴 已有压缩块也一起被替换 ⇒ 上下文里永远只有一段摘要（新的摘要覆盖全部历史）。
std::vector<infra::Message> applyRoundSummary(const std::vector<infra::Message>& msgs,
                                               const std::vector<infra::ContextBlock>& blocks,
                                               const std::string& summary);

// 最后一条 user 消息（用户当前需求）；**压缩块不是用户需求** ⇒ 跳过。没有 ⇒ 空串。
std::string lastUserDemand(const std::vector<infra::Message>& msgs);

// 压缩结果的**落地校验**：压缩后的消息流必须真的变成「一段摘要块 + 最后一轮原文」，
// 否则不许发给 LLM（压了却没生效 = 白跑一次内部调用，还把上下文改坏了）。
// 🔴 2026-10-26 用户口径：最新一轮保持原样不压缩；压缩后的上下文必须真的被发到 LLM。
bool verifyCompressedStream(const std::vector<infra::Message>& before,
                            const std::vector<infra::Message>& after);

// 阈值判定：预计上下文占用超 context_window 的 ratio 倍才压；没有可压的历史轮 ⇒ 不压。
// est_context = 本轮预计上下文占用 token（由调用方给：真实基线 + 增量，**与日志页占用率同源**）。
// 🔴 ratio 的真源 = base_config 的 compress.threshold_ratio；它**只用于本判定**，别处不许拿来当别的比例用。
Plan planCompression(const std::vector<infra::Message>& msgs,
                     long long est_context,
                     long long context_window,
                     double threshold_ratio);

}  // namespace agent::internal::compress
