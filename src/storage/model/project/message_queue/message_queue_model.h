// model/message_queue/message_queue_model.h —— MessageQueueModel（针对 messagequeuelist 表）
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "storage/db/db_manager.h"
#include "storage/model/entity/message_queue.h"

namespace agent::storage::model {

class MessageQueueModel {
private:
    friend class ProjectModels;
    explicit MessageQueueModel(db::DbManager& mgr) : mgr_(mgr) {}

public:
    // 入队：sort = 该会话当前 max(sort)+1（不插队）；createts=lastupdate=nowMs()。
    long long add(long long pid, long long conv_id, long long mid, int msgtype,
                  std::string_view message, std::string* err);
    // 待发列表（该项目 + 该会话，按 sort ASC, id ASC）。
    std::vector<entity::QueueRow> list(long long pid, long long conv_id, std::string* err);
    // 改内容（编辑）。lastupdate 刷新。
    bool updateMessage(long long pid, long long conv_id, long long id,
                       std::string_view message, std::string* err);
    // 改标记位（0 普通 / 1 插入）。
    bool setFlag(long long pid, long long conv_id, long long id, int msgflag, std::string* err);
    // 删一行。
    bool remove(long long pid, long long conv_id, long long id, std::string* err);
    // 批量删（消费后清理已发项；ids 为空 ⇒ 直接 true）。
    bool removeByIds(long long pid, long long conv_id, const std::vector<long long>& ids,
                     std::string* err);

private:
    db::DbManager& mgr_;
    db::Db& projectDb_(long long pid) { return mgr_.project(pid); }
};

}  // namespace agent::storage::model
