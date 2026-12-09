// infra/prompt/message_text.h —— 上下文文本拼装
#pragma once

#include "infra/entity/message.h"

#include <cstddef>
#include <string>
#include <vector>

namespace agent::infra {

// 压缩块标记：消息正文以它开头 ⇒ 这条消息是「已压缩的上下文」，不是一轮对话。
// 🔴 末尾的空格是**分隔符**（不是格式的一部分）⇒ 块头长这样：<compressed id=1-3>
inline constexpr char kCompressedTag[] = "<compressed ";

// 上下文里的一个块。
// 🔴 轮的切法：**一条 assistant 消息开启一轮**，其后跟随的 tool 消息都归这一轮
//    （工具调用与其返回必然同轮 ⇒ 按轮整体替代不会拆散 tool_call 配对）。
// 🔴 **用户消息不归任何轮** —— 它是「用户问了什么」，独立成段；
//    这样压缩轮次时**当前用户需求永远不会被压掉**。
struct ContextBlock {
    enum Kind {
        KindRound = 0,      // 一次执行轮：一条 assistant + 其后跟随的 tool 消息
        KindUser = 1,       // 一条用户消息（历史提问 / 当前提问）
        KindCompressed = 2, // 一段已压缩的上下文（之前压过的历史）
    };
    Kind   kind = KindRound;
    size_t begin = 0;      // 起始消息下标
    size_t end = 0;        // 结束消息下标（不含）
    size_t id = 0;         // 轮号（只有 KindRound 有；从 1 开始）
};

// 压缩块覆盖的轮号区间。
struct CompressedRange {
    bool   valid = false;
    size_t first = 0;
    size_t last = 0;
};

// 消息流 → 上下文块（system 跳过）。
std::vector<ContextBlock> splitContextBlocks(const std::vector<Message>& msgs);

// 是否压缩块消息（正文以 kCompressedTag 开头）。
bool isCompressedBlock(const Message& m);

// 生成压缩块正文：<compressed id=A-B>\n{摘要}\n</compressed>。
std::string makeCompressedBlock(size_t first_id, size_t last_id, const std::string& summary);

// 解析压缩块覆盖的轮号区间（解析不出 ⇒ valid=false）。
CompressedRange parseCompressedRange(const std::string& content);

// 最后一条**非压缩块**的 user 消息下标（= 用户当前需求）；没有 ⇒ npos。
size_t currentUserIndex(const std::vector<Message>& msgs);

// 消息流 → 上下文文本（**不截断**）。结构（用户 2026-10-25 定）：
//   <history comment=用户的历史对话信息>  历史用户消息，每条 <msg id=N>…</msg>
//   <msg id=N comment=用户消息>…</msg>      当前这条用户消息（独立在 history 之外）
//   <roundlist comment=历史轮次记录>        历史轮次
//     <round id=N>                          一轮（轮号从 1 起；压缩块占掉的轮号也计入）
//       <assistant comment=正文>…</assistant>
//       <tool comment=工具调用 >  <tool_result …>…</tool_result>  </tool>
std::string renderContextText(const std::vector<Message>& msgs);

// messages → 上下文文本（**不截断**）：即 renderContextText。**跳过 system**（system 单独落 systemmsg）。
// 落 roundlist.usermsg（未压缩）与 roundlist.compressed_ctx（压缩后）共用这一份口径。
std::string buildContextText(const std::vector<Message>& msgs);

}  // namespace agent::infra
