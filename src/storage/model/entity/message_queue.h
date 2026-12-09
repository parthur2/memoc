// model/entity/message_queue.h —— 队列行结构（QueueRow）
// 对应 project.db.messagequeuelist 表（会话级用户消息队列）。
#pragma once

#include <string>
#include <vector>

#include "storage/db/db_types.h"

namespace agent::storage::model::entity {

// 队列行 = 一条待发/已编辑的用户消息。
struct QueueRow {
    long long   msgqueue_id = 0;  // messagequeuelist.msgqueue_id（自增主键）
    long long   project_id = 0;
    long long   conv_id = 0;      // 所属会话（= conversationlist.conv_id）
    long long   mid = 0;          // registry.db models.mid（模型行自增主键）
    int         msgtype = 1;      // 1=用户对话级专用
    int         msgflag = 0;      // 0=普通排队待发 / 1=插入模式
    std::string message;
    long long   created_at = 0;   // createts
    long long   last_update = 0;  // lastupdate
    long long   sort = 0;         // 会话内入队顺序

    static QueueRow fromRawRow(const db::RawRow& r);
    static std::vector<QueueRow> fromRawRows(const std::vector<db::RawRow>& rs);
};

}  // namespace agent::storage::model::entity
