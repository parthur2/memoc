// model/round/round_model.h —— RoundModel（针对 roundlist 表）
#pragma once

#include <string>
#include <vector>

#include "storage/db/db_manager.h"
#include "storage/model/entity/round.h"

namespace agent::storage::model {

// 🔴 轮次行的**业务键** = (convId, subid, round_no, rtype)，本类所有读写一律按它寻址。
//   · convId   —— 会话行号
//   · subid    —— 子 agent 序号（主会话恒 0；同一会话同一轮可有多个子 agent ⇒ 必须带）
//   · round_no —— 会话累计轮号（= ctx.round_id = toolcalls.roundid = uipc 事件 r）
//   · rtype    —— **行类型**：0 = 普通轮（一次 LLM 调用）；1 = 压缩标签行（内部机制压缩过一次）
//   id 是**项目内全局自增 PK**，只作为 ensure 的返回值出现，**永不参与寻址**：
//   第 2 个会话起 id 与轮号就错位（真实库实测：第 15 个会话轮号 6..9 对应 id 85..89）。
//   混用两套键 = 把正文/思考写到别的会话的行上（本类历史 bug 的根因）。
//
// 🔴 **rtype 进业务键的后果（必须记住）**：压缩行与它所属的普通轮**同 convId/subid/round_no**，
//    两行只靠 rtype 区分 ⇒ 任何按 (convId, subid, round_no) 定位的语句都会**同时命中两行**。
//    ⇒ 普通轮的每一条寻址语句都必须带 `rtype=0`；压缩行走独立的 rtype=1 通道。
//    漏带 rtype 的后果：普通轮的正文/思考被追加进压缩行（压缩行内容被毁），反之亦然。
class RoundModel {
private:
    friend class ProjectModels;
    explicit RoundModel(db::DbManager& mgr) : mgr_(mgr) {}

public:
    // 建行：业务键命中已有行 ⇒ 幂等覆盖信封列（不新建行），返回该行 id；
    // 未命中 ⇒ 插入新行并返回新行 id（<=0 = 失败，err 非空）。
    // 🔴 只管**普通轮**（rtype=0）；压缩行走 insertCompressRound。
    long long ensure(long long pid, long long conv_id, int round_no,
                     int subid, long long messageId,
                     std::string_view model_id, std::string_view systemmsg,
                     std::string_view usermsg, std::string* err);
    // 建/覆盖**压缩标签行**（rtype=1）：同一 (convId, subid, round_no) 下最多一行；
    // 命中已有压缩行 ⇒ 覆盖其载荷（幂等）；未命中 ⇒ 插入新行。返回该行 id（<=0 = 失败）。
    // 🔴 普通轮的 ensure/update* 一律带 rtype=0 ⇒ 与压缩行互不干扰。
    long long insertCompressRound(long long pid, long long conv_id, int round_no,
                                   int subid, long long messageId,
                                   const entity::CompressRoundSpec& spec,
                                   std::string* err);
    bool updateLLM(long long pid, long long conv_id, int subid, int round_no,
                   std::string_view systemmsg, std::string_view usermsg,
                   long long usage_tokens, double performtk, std::string* err);
    bool appendThink(long long pid, long long conv_id, int subid, int round_no,
                     std::string_view text, std::string* err);
    bool appendContent(long long pid, long long conv_id, int subid, int round_no,
                       std::string_view text, std::string* err);
    // 整轮工具调用(JSON 数组)→ roundlist.toolcalls
    bool setToolCalls(long long pid, long long conv_id, int subid, int round_no,
                      std::string_view toolcalls, std::string* err);
    // 整轮 section 协议块(归一 XML)→ roundlist.section
    bool setSection(long long pid, long long conv_id, int subid, int round_no,
                    std::string_view section, std::string* err);
    // 本轮 token 用量明细(JSON)→ roundlist.usage
    // （模型上下文限制 / 本轮实际占用 / 工具占用 / 缓存信息；口径见 doc/product/official/app/round_usage.md）
    bool setUsage(long long pid, long long conv_id, int subid, int round_no,
                  std::string_view usage_json, std::string* err);
    // 本轮送进模型的完整输入上下文(不含 system)→ roundlist.compressed_ctx
    // （压缩后实际发给模型的那份；没压 = 空串）
    bool setCompressedCtx(long long pid, long long conv_id, int subid, int round_no,
                          std::string_view compressed_ctx, std::string* err);
    // 本轮错误信息 → roundlist.error（空串 = 本轮正常）。
    // 🔴 只写普通轮（rtype=0）：压缩标签行没有「本轮执行」语义，不带错误。
    bool setError(long long pid, long long conv_id, int subid, int round_no,
                  std::string_view error, std::string* err);
    // 用户「插入」的补充信息 → roundlist.insert_msg。
    // 按 messageId 定位本轮所属的**第一行**轮次（一个提问可能拆成多个执行轮，
    // 插入信息只属于这一提问 ⇒ 只写第一行，不在每个执行轮重复写）。
    bool setInsertMsgByMessage(long long pid, long long conv_id, long long message_id,
                               std::string_view insert_msg, std::string* err);
    // 该会话的**全部**轮次行（**含**压缩标签行 rtype=1）；按 id 升序。
    // 🔴 主会话视角：只取 subid=0 的行（子 Agent 的轮次不进主会话视图）；要子 Agent 的行用 listBySub。
    //    压缩标签行（rtype=1）照旧带出（日志页树要画压缩标签），与 subid 维度无关。
    std::vector<entity::RoundRow> listBy(long long pid, long long conv_id,
                                          std::string* err);
    // 该会话某 subid 的**普通轮**行（rtype=0），按 round_no 升序。
    // 参数：pid = 项目 id；conv_id = 会话；subid = 子 Agent 序号（0 = 主会话）；err = 出错原因（可空）。
    std::vector<entity::RoundRow> listBySub(long long pid, long long conv_id, long long subid,
                                            std::string* err);
    // 按 messagelist.id 批量取轮次行（历史回放还原「逐轮正文」用）；按 id 升序。
    // 结果的 conv_round = 有效轮号（round_no>0 取 round_no，老行取会话内行序）⇒ 与 toolcalls.roundid 同源。
    std::vector<entity::RoundRow> listByMessageIds(long long pid,
                                                   const std::vector<long long>& message_ids,
                                                   std::string* err);
    // ---- 计数口径表（父级不同 ⇒ 口径不同，三个方法不可互相替代）----
    //   ① countByConv      父级 = **会话**(conversationlist.id)，**只数主会话 subid=0**
    //                      用途：新轮次号接排基线（子 agent 的轮不占主会话轮号）。
    //   ② countAllByConv   父级 = **会话**(conversationlist.id)，**不限 subid**（含子 agent 的轮）
    //                      用途：会话落库的总执行轮数。
    //   ③ countByMessageId 父级 = **消息**(messagelist.id，自增 id)
    //                      用途：数这条消息下有几个执行轮（会话树「消息 → 轮次」归位后核对）。
    // 🔴 三个计数**一律只数普通轮（rtype=0）**：压缩标签行不是一次执行轮，
    //    算进去会让轮号基线跳号（下一轮 round_no 凭空 +1 ⇒ 与 toolcalls.roundid 对不上）。
    // 🔴 绝不允许出现「忽略入参、返回全库行数」的计数方法。
    //    （历史教训：MessageModel::countRounds 收了 cid 却完全不拼进 WHERE ⇒ 返回的是
    //      **全库** roundlist 行数；已删除，计数能力统一归到 RoundModel 这三个方法。）
    //    写新计数方法前先在这张表里登记，别再让调用方靠名字猜口径。
    // 该会话已有多少轮(新轮次号接排用,不与历史行撞号)；只数主会话(subid=0)的行。
    long long countByConv(long long pid, long long conv_id, std::string* err);
    // 该会话落库的**全部**执行轮数（**不限 subid**，含子 agent 的轮）。
    // 与 countByConv 的口径差异见实现处注释 —— 两个口径各有用途，不可互相替代。
    long long countAllByConv(long long pid, long long conv_id, std::string* err);
    // 只数主会话(subid=0)的普通轮 —— countByConv 的显式别名（口径同 countByConv）。
    // 参数：pid = 项目 id；conv_id = 会话；err = 出错原因（可空）。
    long long countMainByConv(long long pid, long long conv_id, std::string* err);
    // 数该 (会话, 子 Agent) 下的普通轮数（rtype=0）。
    // 参数：pid = 项目 id；conv_id = 会话；subid = 子 Agent 序号（0 = 主会话）；err = 出错原因（可空）。
    long long countByConvSub(long long pid, long long conv_id, long long subid,
                             std::string* err);
    // 该**消息**（messagelist.id，自增 id）下的执行轮数。
    // message_id<=0 ⇒ 返回 0：roundlist.messageId=0 表示「该轮没有关联消息」，
    // 不是任何一条真实消息的轮次，不能算到某条消息头上。
    long long countByMessageId(long long pid, long long message_id, std::string* err);
    // 按业务键取行（rtype=0 普通轮）；找不到返回 false。
    bool get(long long pid, long long conv_id, int subid, int round_no,
             entity::RoundRow* out, std::string* err);
    // 按**全局行号**（roundlist.round_id，项目内自增 PK）取行；会话/子 Agent 不匹配时返回 false。
    // 参数：pid = 项目 id；conv_id = 会话；subid = 子 Agent 序号；round_id = 全局行号；
    //       out = 出参行；err = 出错原因（可空）。
    bool getByRowId(long long pid, long long conv_id, long long subid, long long round_id,
                    entity::RoundRow* out, std::string* err);
    bool deleteByConv(long long pid, long long conv_id, std::string* err);
    // 按业务键回写 lastupdate（轮次收口）
    bool markEnd(long long pid, long long conv_id, int subid, int round_no,
                 long long lastupdate_ms, std::string* err);
    // 该会话某 subid 的**普通轮**行（rtype=0），round_no >= since_round_no（0 = 不限）；按 id 升序。
    std::vector<entity::RoundRow> listByRound(long long pid, long long conv_id, int sub_id,
                                                 long long since_round_no, std::string* err);

private:
    db::DbManager& mgr_;
    db::Db& projectDb_(long long pid) { return mgr_.project(pid); }
};

}  // namespace agent::storage::model
