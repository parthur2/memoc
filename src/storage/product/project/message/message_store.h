// product/message/message_store.h —— 消息业务流程封装
#pragma once

#include <string>
#include <vector>

#include "storage/model/entity/message.h"
#include "storage/model/manager/model_manager.h"
#include "storage/model/project/message/message_model.h"

namespace agent::storage { class Storage; }
namespace agent::storage::product {

class MessageStore {
public:
    friend class ::agent::storage::Storage;
    explicit MessageStore(model::MessageModel& m) : model_(m) {}

    long long append(long long pid, long long sid, std::string_view cid,
                     int round_id, std::string_view role, std::string_view content,
                     std::string_view result_summary, std::string_view model_id,
                     std::string* err);
    bool setResult(long long pid, std::string_view cid, long long msg_id,
                   std::string_view result, std::string_view result_summary,
                   std::string* err);
    bool setFileChanges(long long pid, std::string_view cid, long long msg_id,
                        std::string_view xml, std::string* err);
    bool setTaskSteps(long long pid, std::string_view cid, long long msg_id,
                      std::string_view xml, std::string* err);
    // 写**错误明细**（errordata 列；JSON 原文 = 原因 + 模块 + 定位 ID）。
    // 参数：pid = 项目 id；cid = 会话；msg_id = messagelist.msg_id；errordata = JSON 原文；err = 出错原因（可空）。
    bool setErrorData(long long pid, std::string_view cid, long long msg_id,
                      std::string_view errordata, std::string* err);
    bool setUsage(long long pid, std::string_view cid, long long msg_id,
                  long long usage_tokens, double performtk, std::string* err);
    // 消息的总消耗（口径：主会话各轮 + 该消息派生的所有子 Agent）。
    // 参数：pid = 项目 id；conv_id = 会话行号；msg_id = messagelist.msg_id；out = 出参；err = 出错原因（可空）。
    bool computeUsage(long long pid, long long conv_id, long long msg_id,
                      model::entity::MessageUsage* out, std::string* err);
    // 算完直接写回 messagelist.usage_tokens / performtk（落 total_tokens 与平均速度）。
    bool recalcUsage(long long pid, long long conv_id, long long msg_id,
                     model::entity::MessageUsage* out, std::string* err);
    std::vector<model::entity::MessageRow> listBy(long long pid, long long sid,
                                                   int limit, bool ascending,
                                                   std::string* err);
    std::vector<model::entity::MessageRow> listPage(long long pid, long long sid,
                                                     long long before_id, int limit,
                                                     bool ascending, bool* has_more,
                                                     std::string* err);
    // 宽视图翻页读：比 listPage 多查 4 列（result_summary / tasksteps / usage_tokens / runstatus）。
    // 参数与 listPage 相同；err = 出错原因（可空）。只给「需要这些列」的调用方用（子 Agent 的 conv_messages）。
    std::vector<model::entity::MessageRow> listPageWide(long long pid, long long sid,
                                                         long long before_id, int limit,
                                                         bool ascending, bool* has_more,
                                                         std::string* err);
    // 🔴 轮次计数**不在**本 store —— 父级不同口径不同，统一走 RoundStore
    //    （countByConv / countAllByConv / countByMessageId），口径表见 round_store.h。
    //    （历史教训：本 store 曾有 countRounds(pid, cid)，转发的 model 方法收了 cid 却
    //      完全不拼进 WHERE ⇒ 返回全库 roundlist 行数；已删除。）
    // 该会话**最近**一份非空 tasksteps 原文；无 → 空串。
    std::string latestTaskSteps(long long pid, std::string_view cid, std::string* err);
    // 该会话（**会话行号** = conversationlist.id）下的消息行数。
    long long countMessages(long long pid, long long conv_id);
    bool get(long long pid, long long msg_id, model::entity::MessageRow* out,
             std::string* err);
    bool markStatus(long long pid, long long msg_id, int runstatus, std::string* err);
    bool deleteByConv(long long pid, long long cid, std::string* err);
    std::vector<model::entity::MessageRow> listSince(long long pid, long long cid,
                                                       long long since_ms,
                                                       std::string* err);
    std::vector<model::entity::MessageRow> listByRunStatus(long long pid, int runstatus,
                                                            std::string* err);

private:
    model::MessageModel& model_;
    model::MessageModel& messageModel_(long long pid) {
        (void)pid;
        return model::ModelManager::instance().messages();
    }
};

}  // namespace agent::storage::product