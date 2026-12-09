// product/round/round_store.h —— 轮次业务流程封装
#pragma once

#include <string>
#include <vector>

#include "storage/model/entity/round.h"
#include "storage/model/manager/model_manager.h"
#include "storage/model/project/round/round_model.h"

namespace agent::storage { class Storage; }
namespace agent::storage::product {

// 透传 model 层。轮次行的业务键 = (convId, subid, round_no, rtype)；id 只作返回值，不参与寻址。
// 🔴 rtype：0 = 普通轮（一次 LLM 调用）；1 = 压缩标签行（内部机制压缩过一次）。
//    压缩行与所属轮**同号** ⇒ 所有按业务键寻址的语句都必须带 rtype，否则两行一起改。
class RoundStore {
public:
    friend class ::agent::storage::Storage;
    explicit RoundStore(model::RoundModel& m) : model_(m) {}

    long long ensure(long long pid, long long conv_id, int round_no,
                     int subid, long long messageId,
                     std::string_view model_id, std::string_view systemmsg,
                     std::string_view usermsg, std::string* err);
    // 建/覆盖**压缩标签行**（rtype=1）：同 (convId, subid, round_no) 下最多一行；
    // 命中已有压缩行 ⇒ 覆盖载荷（幂等）；未命中 ⇒ 新建。返回行 id（<=0 = 失败）。
    long long insertCompressRound(long long pid, long long conv_id, int round_no,
                                   int subid, long long messageId,
                                   const model::entity::CompressRoundSpec& spec,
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
    // 整轮 token 用量明细(JSON)→ roundlist.usage
    bool setUsage(long long pid, long long conv_id, int subid, int round_no,
                  std::string_view usage_json, std::string* err);
    // 压缩后实际发给模型的上下文 → roundlist.compressed_ctx（没压 = 空串）
    bool setCompressedCtx(long long pid, long long conv_id, int subid, int round_no,
                          std::string_view compressed_ctx, std::string* err);
    // 本轮错误信息 → roundlist.error（空串 = 本轮正常）
    bool setError(long long pid, long long conv_id, int subid, int round_no,
                  std::string_view error, std::string* err);
    // 用户「插入」的补充信息 → roundlist.insert_msg（按 messageId 定位本轮第一行）
    bool setInsertMsgByMessage(long long pid, long long conv_id, long long message_id,
                               std::string_view insert_msg, std::string* err);
    // 该会话的**全部**轮次行（**含**压缩标签行 rtype=1）；主会话视角只取 subid=0。
    std::vector<model::entity::RoundRow> listBy(long long pid, long long conv_id,
                                                  std::string* err);
    // 该会话某 subid 的**普通轮**行（rtype=0），按 round_no 升序。
    // 参数：pid = 项目 id；conv_id = 会话；subid = 子 Agent 序号（0 = 主会话）；err = 出错原因（可空）。
    std::vector<model::entity::RoundRow> listBySub(long long pid, long long conv_id,
                                                    long long subid, std::string* err);
    // 按 messagelist.id 批量取轮次行（历史回放还原「逐轮正文」用）；按 id 升序。
    std::vector<model::entity::RoundRow> listByMessageIds(long long pid,
                                                           const std::vector<long long>& message_ids,
                                                           std::string* err);
    // 该会话已有多少轮(新轮次号接排用)
    long long countByConv(long long pid, long long conv_id, std::string* err);
    // 该会话落库的**全部**执行轮数（**不限 subid**）—— 与 countByConv 的「只数主会话」口径不同。
    long long countAllByConv(long long pid, long long conv_id, std::string* err);
    // 只数主会话(subid=0)的普通轮 —— 口径同 countByConv，出错时返回 -1。
    // 参数：pid = 项目 id；conv_id = 会话；err = 出错原因（可空）。
    long long countMainByConv(long long pid, long long conv_id, std::string* err);
    // 数该 (会话, 子 Agent) 下的普通轮数（rtype=0）；出错返回 -1。
    // 参数：pid = 项目 id；conv_id = 会话；subid = 子 Agent 序号（0 = 主会话）；err = 出错原因（可空）。
    long long countByConvSub(long long pid, long long conv_id, long long subid,
                             std::string* err);
    // 该**消息**（messagelist.id，自增 id）下的执行轮数；message_id<=0 ⇒ 0。
    long long countByMessageId(long long pid, long long message_id, std::string* err);
    bool get(long long pid, long long conv_id, int subid, int round_no,
             model::entity::RoundRow* out, std::string* err);
    // 按**全局行号**（roundlist.round_id）取行；会话/子 Agent 不匹配时返回 false。
    // 参数：pid = 项目 id；conv_id = 会话；subid = 子 Agent 序号；round_id = 全局行号；
    //       out = 出参行；err = 出错原因（可空）。
    bool getByRowId(long long pid, long long conv_id, long long subid, long long round_id,
                    model::entity::RoundRow* out, std::string* err);
    bool deleteByConv(long long pid, long long conv_id, std::string* err);
    bool markEnd(long long pid, long long conv_id, int subid, int round_no,
                 long long lastupdate_ms, std::string* err);
    std::vector<model::entity::RoundRow> listByRound(long long pid, long long conv_id,
                                                       int sub_id,
                                                       long long since_round_no,
                                                       std::string* err);

private:
    model::RoundModel& model_;
    model::RoundModel& roundModel_(long long pid) {
        (void)pid;
        return model::ModelManager::instance().rounds();
    }
};

}  // namespace agent::storage::product
