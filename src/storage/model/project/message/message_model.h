// model/message/message_model.h —— MessageModel（针对 messagelist 表）
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "storage/db/db_manager.h"
#include "storage/model/entity/message.h"

namespace agent::storage::model {

class MessageModel {
private:
    friend class ProjectModels;
    explicit MessageModel(db::DbManager& mgr) : mgr_(mgr) {}

public:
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
    // 写**错误明细**（用户 2026-11-01 要求）：errordata 列存 JSON（原因 + 模块 + 定位 ID）。
    // 参数：pid = 项目 id；cid = 会话（未用，留给将来按会话定位）；msg_id = messagelist.msg_id；
    //       errordata = JSON 原文；err = 出错原因（可空）。
    bool setErrorData(long long pid, std::string_view cid, long long msg_id,
                      std::string_view errordata, std::string* err);
    // 该会话**最近**一份非空 tasksteps 原文；无 → 空串。
    std::string latestTaskSteps(long long pid, std::string_view cid, std::string* err);
    bool setUsage(long long pid, std::string_view cid, long long msg_id,
                  long long usage_tokens, double performtk, std::string* err);
    // 消息的总消耗（口径：主会话各轮 + 该消息派生的所有子 Agent）。
    // 参数：pid = 项目 id；conv_id = 会话行号（conversationlist.conv_id）；msg_id = messagelist.msg_id；
    //       out = 出参；err = 出错原因（可空）。
    bool computeUsage(long long pid, long long conv_id, long long msg_id,
                      entity::MessageUsage* out, std::string* err);
    // 算完直接写回 messagelist.usage_tokens / performtk（落 total_tokens 与平均速度）。
    bool recalcUsage(long long pid, long long conv_id, long long msg_id,
                     entity::MessageUsage* out, std::string* err);
    std::vector<entity::MessageRow> listBy(long long pid, long long sid,
                                            int limit, bool ascending,
                                            std::string* err);
    // 翻页读（before_id = messagelist.id 游标；limit 单位=行=轮）。
    // 返回的行已按「一行拆 user+assistant 两条」展开，has_more=更早还有没有。
    // 升序口径 = 轮序升序且**轮内 user 在前**（与实时追加顺序一致）。
    std::vector<entity::MessageRow> listPage(long long pid, long long sid, long long before_id,
                                              int limit, bool ascending, bool* has_more,
                                              std::string* err);
    // 宽视图翻页读：比 listPage 多查 4 列（result_summary / tasksteps / usage_tokens / runstatus）。
    // 参数与 listPage 相同；err = 出错原因（可空）。只给「需要这些列」的调用方用（子 Agent 的 conv_messages）。
    std::vector<entity::MessageRow> listPageWide(long long pid, long long sid, long long before_id,
                                                   int limit, bool ascending, bool* has_more,
                                                   std::string* err);
    // 🔴 本类**不提供**「数 roundlist 行」的方法 —— 轮次计数归 RoundModel：
    //    父级不同 ⇒ 口径不同（会话 conversationlist.id / 消息 messagelist.id），
    //    计数方法统一在 RoundModel::countByConv / countAllByConv / countByMessageId，
    //    口径表见 round_model.h 顶部注释。
    //    （历史教训：本类曾有 countRounds(pid, cid)，收了 cid 却完全不拼进 WHERE
    //      ⇒ 返回的是**全库** roundlist 行数；已删除。）
    // 该会话（**会话行号** = conversationlist.id）下的消息行数。
    long long countMessages(long long pid, long long conv_id);
    bool get(long long pid, long long msg_id, entity::MessageRow* out, std::string* err);
    bool markStatus(long long pid, long long msg_id, int runstatus, std::string* err);
    bool deleteByConv(long long pid, long long cid, std::string* err);
    std::vector<entity::MessageRow> listSince(long long pid, long long cid,
                                                long long since_ms, std::string* err);
    std::vector<entity::MessageRow> listByRunStatus(long long pid, int runstatus,
                                                     std::string* err);

private:
    db::DbManager& mgr_;
    db::Db& projectDb_(long long pid) { return mgr_.project(pid); }
    // listPage 与 listPageWide 共用的实现（wide 决定查窄视图还是宽视图）。
    std::vector<entity::MessageRow> listPageFields(long long pid, long long sid, long long before_id,
                                                    int limit, bool ascending, bool* has_more,
                                                    bool wide, std::string* err);
};

}  // namespace agent::storage::model