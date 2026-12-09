// internal/compress/compress_policy.cpp —— 压缩选材与阈值判定实现
#include "internal/compress/compress_policy.h"

#include "support/text_util.h"

#include <string>

namespace agent::internal::compress {

std::vector<infra::ContextBlock> selectCompressBlocks(const std::vector<infra::Message>& msgs) {
    const std::vector<infra::ContextBlock> blocks = infra::splitContextBlocks(msgs);
    // 最后一轮（KindRound）**保留原文** —— 它是「模型刚做过什么」的锚点。
    // 🔴 连它一起压 ⇒ 压缩后上下文最后一条变成 assistant 角色的压缩块
    //    ⇒ 模型读成「把这条接着写下去」⇒ 不出工具调用 ⇒ finish_reason=stop
    //    ⇒ 一轮就收口 ⇒ 看起来「压缩完就不继续了」（2026-10-25 实测：
    //    conv54 round39 / conv57 round85 两次都在压缩后一轮即停，签名一模一样）。
    //    口径与 .memoc/agent/compress.yaml 的「除最后 1 轮外」一致。
    size_t last_round = blocks.size();
    size_t round_count = 0;
    for (size_t i = 0; i < blocks.size(); ++i) {
        if (blocks[i].kind != infra::ContextBlock::KindRound) continue;
        last_round = i;
        ++round_count;
    }
    // 只剩最后 1 轮 ⇒ 没有更早的轮可压（上下文已是「一段摘要 + 最后 1 轮」）⇒ 不压。
    // （单轮太大时压不掉：宁可不压，也不能把上下文最后一条变成 assistant 消息。）
    if (round_count <= 1) return {};
    std::vector<infra::ContextBlock> out;
    for (size_t i = 0; i < blocks.size(); ++i) {
        if (blocks[i].kind == infra::ContextBlock::KindUser) continue;
        if (i == last_round) continue;
        out.push_back(blocks[i]);
    }
    return out;
}

long long estimateMessagesTokens(const std::vector<infra::Message>& msgs) {
    double total = 0;
    for (const auto& m : msgs) {
        total += memoc::util::estimateTokensFromChars(m.content);
        // tool_calls 的参数也发给了模型 ⇒ 必须计入（arguments 可能上万字符）。
        for (const auto& tc : m.tool_calls) {
            total += memoc::util::estimateTokensFromChars(tc.name);
            total += memoc::util::estimateTokensFromChars(tc.arguments_json);
        }
    }
    return static_cast<long long>(total);
}

long long estimateToolsTokens(const std::vector<infra::ToolDef>& tools) {
    double total = 0;
    for (const auto& t : tools) {
        total += memoc::util::estimateTokensFromChars(t.name);
        total += memoc::util::estimateTokensFromChars(t.description);
        total += memoc::util::estimateTokensFromChars(t.parameters_json);
    }
    return static_cast<long long>(total);
}

long long estimateRequestTokens(const std::vector<infra::Message>& msgs,
                                const std::vector<infra::ToolDef>& tools) {
    // 消息流里已经含 system（req.messages[0]）⇒ 不再单独加，否则重复计数。
    return estimateMessagesTokens(msgs) + estimateToolsTokens(tools);
}

long long predictedContextTokens(const infra::Request& req,
                                 long long last_prompt_tokens,
                                 long long last_completion_tokens,
                                 long long last_msg_tokens) {
    const long long msg_tokens = estimateMessagesTokens(req.messages);
    if (last_prompt_tokens > 0) {
        // 上一轮真实占用（prompt + completion，与日志页 actual.context 同源）+ 本轮新增的消息估算。
        const long long base = last_prompt_tokens + (last_completion_tokens > 0 ? last_completion_tokens : 0);
        const long long delta = msg_tokens - last_msg_tokens;
        return base + (delta > 0 ? delta : 0);
    }
    // 没有真实基线（首轮 / 服务商没报 usage）⇒ 用完整请求体估算兜底。
    return estimateRequestTokens(req.messages, req.tools);
}

std::string buildRoundMaterial(const std::vector<infra::Message>& msgs,
                               const std::vector<infra::ContextBlock>& blocks) {
    // 子消息流 = 被压块的消息（按顺序）⇒ 用**同一套上下文渲染口径**出素材。
    // 🔴 压缩块在子流里仍带 "<compressed id=A-B>" ⇒ 后续轮的编号接着排 ⇒
    //    素材里的轮号与真实上下文里的轮号一致（模型看到的结构与真源同形）。
    std::vector<infra::Message> sub;
    for (const auto& b : blocks) {
        for (size_t i = b.begin; i < b.end && i < msgs.size(); ++i) sub.push_back(msgs[i]);
    }
    // 🔴 **不截断**：素材原样送进内部 LLM（截掉的部分永远进不了摘要 ⇒ 信息硬丢）。
    return infra::renderContextText(sub);
}

std::vector<infra::Message> applyRoundSummary(const std::vector<infra::Message>& msgs,
                                               const std::vector<infra::ContextBlock>& blocks,
                                               const std::string& summary) {
    // 覆盖的轮号区间：第一个被压块覆盖的起始轮 → 最后一个被压块的末轮。
    size_t first_id = 0;
    size_t last_id = 0;
    for (const auto& b : blocks) {
        if (first_id == 0) {
            if (b.kind == infra::ContextBlock::KindCompressed) {
                const infra::CompressedRange r = infra::parseCompressedRange(msgs[b.begin].content);
                first_id = r.valid ? r.first : b.id;
            } else {
                first_id = b.id;
            }
        }
        last_id = b.id;
    }
    std::vector<infra::Message> out;
    out.reserve(msgs.size());
    size_t bi = 0;
    bool inserted = false;
    for (size_t i = 0; i < msgs.size(); ) {
        if (bi < blocks.size() && blocks[bi].begin == i) {
            if (!inserted) {
                infra::Message blk;
                // 🔴 用 **user** 角色：压缩块是**系统给出的历史背景摘要**，不是助手的产出。
                //    用 assistant 角色 ⇒ 模型读作「我之前说过这些」⇒ 高发把压缩块当最终回答复读
                //    （2026-10-26 现场：message 46 / round 206，HTTP 200、finish_reason=stop、
                //      零工具调用 ⇒ 上层判「任务做完了」，实际还有 15 章没写）。
                //    用 user 角色 ⇒ 模型读作「给我的背景资料」⇒ 不会当成自己的输出复述。
                //    切轮逻辑不受影响：压缩块在 splitContextBlocks 里**先于 role 判断**判定
                //    （KindCompressed）⇒ 轮号编号与上下文渲染都与角色无关。
                blk.role = infra::MessageRole::User;
                blk.content = infra::makeCompressedBlock(first_id, last_id, summary);
                out.push_back(std::move(blk));
                inserted = true;
            }
            i = blocks[bi].end;
            ++bi;
            continue;
        }
        out.push_back(msgs[i]);
        ++i;
    }
    return out;
}

std::string lastUserDemand(const std::vector<infra::Message>& msgs) {
    for (auto it = msgs.rbegin(); it != msgs.rend(); ++it) {
        if (it->role != infra::MessageRole::User) continue;
        if (infra::isCompressedBlock(*it)) continue;
        return it->content;
    }
    return "";
}

bool verifyCompressedStream(const std::vector<infra::Message>& before,
                            const std::vector<infra::Message>& after) {
    if (after.empty() || after.size() >= before.size()) return false;
    const auto blocks = infra::splitContextBlocks(after);
    if (blocks.empty()) return false;
    bool has_compressed = false;
    for (const auto& b : blocks) {
        if (b.kind == infra::ContextBlock::KindCompressed) has_compressed = true;
    }
    if (!has_compressed) return false;
    // 最后一个块必须是**轮**（不是摘要块）⇒ 最新一轮的原文没被压掉。
    return blocks.back().kind == infra::ContextBlock::KindRound;
}

Plan planCompression(const std::vector<infra::Message>& msgs,
                     long long est_context,
                     long long context_window,
                     double threshold_ratio) {
    Plan plan;
    // 不知道模型上限 ⇒ 不压（不编数）
    if (context_window <= 0) return plan;
    plan.est_context = est_context;
    plan.threshold = static_cast<long long>(context_window * threshold_ratio);
    for (const auto& b : infra::splitContextBlocks(msgs)) {
        if (b.kind == infra::ContextBlock::KindCompressed) { plan.has_compressed = true; continue; }
        if (b.kind != infra::ContextBlock::KindRound) continue;
        ++plan.total_rounds;
    }
    // 最后一轮保留原文 ⇒ 可压的是「除最后 1 轮外」的轮（用户消息永远不压）。
    plan.compress_rounds = plan.total_rounds > 0 ? plan.total_rounds - 1 : 0;
    // 没有可压的轮
    if (plan.compress_rounds == 0) return plan;
    plan.need_compress = plan.est_context > plan.threshold;
    return plan;
}

}  // namespace agent::internal::compress
